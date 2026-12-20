// Host test: the data path's fragmentation and reassembly.
//
// The interesting failures here are not "did the bytes arrive" - that is the
// easy part - but the ones a bench would hide for weeks: a fragment that
// arrives twice, a packet whose id wraps while it is half assembled, and a
// sender that gives up halfway and leaves the receiver holding a slot until the
// link drops. Each of those is a slot leak or a mis-assembled frame, and each is
// trivial to drive here and miserable to catch over SDIO.
//
//   g++ -std=c++17 -O2 -I protocol tests/host/proto_data_test.cpp
//       protocol/proto_data.c -o tests/host/proto_data_test
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "proto_data.h"

static int gFailures = 0;

#define CHECK(cond, what)                                    \
  do {                                                       \
    if (!(cond)) {                                           \
      printf("FAIL %s (%s:%d)\n", what, __FILE__, __LINE__); \
      ++gFailures;                                           \
    }                                                        \
  } while (0)

namespace {

struct Fragment {
  proto_data_hdr_t hdr;
  std::vector<uint8_t> bytes;
};

struct Emitter {
  std::vector<Fragment> sent;
  // Index of the emit call that should fail, -1 for none. The abort frame the
  // fragmenter sends afterwards still goes through, which is the point of the
  // test: a sender that failed must still be able to report the failure.
  int failAt = -1;

  bool call(const proto_data_hdr_t* hdr, const uint8_t* bytes, size_t len) {
    const int index = (int)sent.size();
    if (index == failAt) {
      Fragment f;
      f.hdr = *hdr;
      sent.push_back(f);  // record the attempt, deliver nothing
      return false;
    }
    Fragment f;
    f.hdr = *hdr;
    if (bytes != nullptr && len > 0) f.bytes.assign(bytes, bytes + len);
    sent.push_back(f);
    return true;
  }
};

bool emitThunk(void* ctx, const proto_data_hdr_t* hdr, const uint8_t* bytes, size_t len) {
  return static_cast<Emitter*>(ctx)->call(hdr, bytes, len);
}

// A frame that looks like ethernet: 14-byte header then a run of bytes that
// encode their own offset, so a mis-placed fragment is visible in a diff rather
// than looking plausible.
std::vector<uint8_t> makeFrame(size_t len, uint8_t seed) {
  std::vector<uint8_t> f(len);
  // Clamped: the refuse-too-short test asks for a 13-byte frame, and the header
  // loop must not write past it.
  for (size_t i = 0; i < 14 && i < len; ++i) f[i] = (uint8_t)(0x40 + i);
  for (size_t i = 14; i < len; ++i) f[i] = (uint8_t)((i * 7 + seed) & 0xFF);
  return f;
}

// --- tests -----------------------------------------------------------------

void testSmallFrameIsOneFragment() {
  Emitter e;
  auto frame = makeFrame(60, 1);
  const size_t n = proto_data_fragment(1, frame.data(), frame.size(), emitThunk, &e);
  CHECK(n == 1, "a 60 byte frame is a single fragment");
  CHECK(e.sent.size() == 1, "one emit for a single fragment");
  CHECK(e.sent[0].hdr.flags & PROTO_DATA_F_LAST, "single fragment carries LAST");
  CHECK(e.sent[0].hdr.offset == 0, "single fragment starts at 0");
  CHECK(e.sent[0].hdr.total_len == frame.size(), "total_len is the whole frame");
  CHECK(e.sent[0].bytes == frame, "single fragment carries the frame verbatim");
}

void testLargeFrameSplitsAtPayloadCeiling() {
  Emitter e;
  auto frame = makeFrame(1518, 2);
  const size_t n = proto_data_fragment(7, frame.data(), frame.size(), emitThunk, &e);
  const size_t first = 1024 - PROTO_HEADER_LEN - PROTO_DATA_HDR_LEN - PROTO_CRC_LEN;
  CHECK(n == 2, "a 1518 byte frame is two fragments");
  CHECK(e.sent.size() == 2, "two emits");
  CHECK(e.sent[0].hdr.frag_len == first, "first fragment fills exactly two SDIO blocks");
  CHECK(e.sent[0].hdr.offset == 0, "first fragment starts at zero");
  CHECK(!(e.sent[0].hdr.flags & PROTO_DATA_F_LAST), "first fragment is not LAST");
  CHECK(e.sent[1].hdr.offset == first, "second fragment offset follows the first");
  CHECK(e.sent[1].hdr.flags & PROTO_DATA_F_LAST, "second fragment is LAST");
  CHECK(e.sent[1].hdr.frag_len == 1518 - first, "second fragment is the remainder");
  CHECK(e.sent[1].hdr.total_len == 1518, "both fragments agree on total_len");
  CHECK(e.sent[1].hdr.packet_id == 7, "both fragments share the packet id");
}

void testExactlyOneFragmentFits() {
  Emitter e;
  auto frame = makeFrame(PROTO_DATA_MAX_FRAG, 3);
  const size_t n = proto_data_fragment(2, frame.data(), frame.size(), emitThunk, &e);
  CHECK(n == 1, "a frame exactly at the payload ceiling is one fragment");
  CHECK(e.sent[0].hdr.flags & PROTO_DATA_F_LAST, "and it carries LAST");
  CHECK(e.sent[0].hdr.frag_len == PROTO_DATA_MAX_FRAG, "with the full payload");
}

void testRejectsImpossibleLengths() {
  Emitter e;
  auto tiny = makeFrame(13, 4);
  CHECK(proto_data_fragment(1, tiny.data(), tiny.size(), emitThunk, &e) == 0,
        "a frame shorter than an ethernet header is refused");
  std::vector<uint8_t> huge(PROTO_DATA_MAX_ETH + 1, 0);
  CHECK(proto_data_fragment(1, huge.data(), huge.size(), emitThunk, &e) == 0,
        "a frame larger than the MTU is refused");
  CHECK(e.sent.empty(), "nothing was emitted for either refusal");
}

void testSendFailureAbortsTheRest() {
  Emitter e;
  e.failAt = 0;  // the very first emit fails
  auto frame = makeFrame(1518, 5);
  const size_t n = proto_data_fragment(9, frame.data(), frame.size(), emitThunk, &e);
  CHECK(n == 0, "a failed fragment reports zero completed fragments");
  // One failed attempt plus one abort. A sender that just stopped would leave
  // the receiver holding a slot; the abort is what frees it.
  CHECK(e.sent.size() == 2, "one attempt and one abort");
  CHECK(e.sent[0].bytes.empty(), "the failed attempt delivered nothing");
  CHECK(e.sent[1].hdr.flags & PROTO_DATA_F_ABORT, "the second emit is the abort");
  CHECK(e.sent[1].hdr.frag_len == 0, "the abort carries no bytes");
  CHECK(e.sent[1].hdr.packet_id == 9, "the abort names the packet it kills");
}

void testRoundTripReassemblesExactly() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);

  constexpr size_t lengths[] = {14u, 31u, 32u, 33u, 60u, 500u, 1005u, 1015u, 1016u, 1017u, 1024u, 1518u};
  for (size_t len : lengths) {
    Emitter e;
    auto frame = makeFrame(len, (uint8_t)len);
    proto_data_fragment(3, frame.data(), frame.size(), emitThunk, &e);

    const uint8_t* out = nullptr;
    size_t outLen = 0;
    bool complete = false;
    for (const auto& f : e.sent) {
      if (proto_data_reasm_feed(&r, &f.hdr, f.bytes.data(), f.bytes.size(), 1000, &out, &outLen)) {
        complete = true;
        break;
      }
    }
    CHECK(complete, "the packet completed");
    CHECK(outLen == len, "reassembled length matches");
    CHECK(out != nullptr && memcmp(out, frame.data(), len) == 0, "reassembled bytes match");
  }
  CHECK(r.packets_ok == sizeof(lengths)/sizeof(lengths[0]), "all test lengths reassembled");
  CHECK(r.dropped_bad == 0, "nothing was rejected");
}

void testOutOfOrderFragmentsStillComplete() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);

  Emitter e;
  auto frame = makeFrame(1518, 6);
  proto_data_fragment(11, frame.data(), frame.size(), emitThunk, &e);
  CHECK(e.sent.size() == 2, "two fragments");

  const uint8_t* out = nullptr;
  size_t outLen = 0;
  // Tail first. The receiver must not hand a truncated frame upward just
  // because the fragment carrying LAST arrived early.
  CHECK(!proto_data_reasm_feed(&r, &e.sent[1].hdr, e.sent[1].bytes.data(), e.sent[1].bytes.size(),
                               1000, &out, &outLen),
        "the tail alone does not complete the packet");
  CHECK(proto_data_reasm_feed(&r, &e.sent[0].hdr, e.sent[0].bytes.data(), e.sent[0].bytes.size(),
                              1001, &out, &outLen),
        "the head completes it");
  CHECK(outLen == 1518, "full length");
  CHECK(memcmp(out, frame.data(), 1518) == 0, "bytes are in the right order");
}

void testDuplicateFragmentIsNotDoubleCounted() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);

  Emitter e;
  auto frame = makeFrame(1518, 7);
  proto_data_fragment(12, frame.data(), frame.size(), emitThunk, &e);

  const uint8_t* out = nullptr;
  size_t outLen = 0;
  // Head twice, then tail: a duplicate must not be added to the byte count,
  // otherwise the packet would look complete with the tail still missing.
  proto_data_reasm_feed(&r, &e.sent[0].hdr, e.sent[0].bytes.data(), e.sent[0].bytes.size(), 1000,
                        &out, &outLen);
  CHECK(!proto_data_reasm_feed(&r, &e.sent[0].hdr, e.sent[0].bytes.data(), e.sent[0].bytes.size(),
                               1001, &out, &outLen),
        "the duplicate does not complete the packet");
  CHECK(proto_data_reasm_feed(&r, &e.sent[1].hdr, e.sent[1].bytes.data(), e.sent[1].bytes.size(),
                              1002, &out, &outLen),
        "the tail completes it");
  CHECK(outLen == 1518, "length is still the frame length, not the sum of fragments");
}

void testOverlappingFragmentIsAcceptedOnce() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);

  uint8_t frame[200];
  for (size_t i = 0; i < sizeof(frame); ++i) frame[i] = (uint8_t)i;

  // Two overlapping ranges covering all 200 bytes.
  proto_data_hdr_t a = {.packet_id = 4, .total_len = 200, .offset = 0, .frag_len = 120, .flags = 0};
  proto_data_hdr_t b = {.packet_id = 4, .total_len = 200, .offset = 100, .frag_len = 100, .flags = PROTO_DATA_F_LAST};

  const uint8_t* out = nullptr;
  size_t outLen = 0;
  CHECK(!proto_data_reasm_feed(&r, &a, frame, 120, 10, &out, &outLen), "first range is partial");
  CHECK(proto_data_reasm_feed(&r, &b, frame + 100, 100, 11, &out, &outLen),
        "second range completes it");
  CHECK(outLen == 200, "length from total_len");
  CHECK(memcmp(out, frame, 200) == 0, "the overlap converged on the same bytes");
}

void testLegacySplit() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);
  const auto bytes = makeFrame(1514, 29);
  // A C5 with the previous firmware continues to fill the whole 1024-byte payload.
  proto_data_hdr_t head = {19, 1514, 0, 1015, 0};
  proto_data_hdr_t tail = {19, 1514, 1015, 499, PROTO_DATA_F_LAST};
  const uint8_t* out = nullptr;
  size_t len = 0;
  CHECK(!proto_data_reasm_feed(&r, &tail, bytes.data()+1015, 499, 1, &out, &len), "tail first");
  CHECK(!proto_data_reasm_feed(&r, &tail, bytes.data()+1015, 499, 2, &out, &len), "duplicate tail");
  CHECK(proto_data_reasm_feed(&r, &head, bytes.data(), 1015, 3, &out, &len), "legacy split");
  CHECK(len == bytes.size() && out && !memcmp(bytes.data(), out, len), "legacy bytes match");
}

void testMalformedFragmentsAreRejected() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);
  uint8_t bytes[32] = {0};
  const uint8_t* out = nullptr;
  size_t outLen = 0;

  proto_data_hdr_t zeroId = {.packet_id = 0, .total_len = 60, .offset = 0, .frag_len = 32, .flags = 0};
  CHECK(!proto_data_reasm_feed(&r, &zeroId, bytes, 32, 10, &out, &outLen), "packet id 0 is refused");

  proto_data_hdr_t tinyTotal = {.packet_id = 1, .total_len = 13, .offset = 0, .frag_len = 13, .flags = 0};
  CHECK(!proto_data_reasm_feed(&r, &tinyTotal, bytes, 13, 10, &out, &outLen),
        "a total_len below the ethernet header is refused");

  proto_data_hdr_t tooBig = {.packet_id = 2, .total_len = PROTO_DATA_MAX_ETH + 1, .offset = 0, .frag_len = 32, .flags = 0};
  CHECK(!proto_data_reasm_feed(&r, &tooBig, bytes, 32, 10, &out, &outLen),
        "a total_len above the MTU is refused");

  proto_data_hdr_t pastEnd = {.packet_id = 3, .total_len = 60, .offset = 50, .frag_len = 32, .flags = 0};
  CHECK(!proto_data_reasm_feed(&r, &pastEnd, bytes, 32, 10, &out, &outLen),
        "a fragment that runs past total_len is refused");

  proto_data_hdr_t mismatched = {.packet_id = 5, .total_len = 60, .offset = 0, .frag_len = 32, .flags = 0};
  CHECK(!proto_data_reasm_feed(&r, &mismatched, bytes, 16, 10, &out, &outLen),
        "a declared frag_len that disagrees with the bytes supplied is refused");

  proto_data_hdr_t zeroLen = {.packet_id = 6, .total_len = 60, .offset = 0, .frag_len = 0, .flags = 0};
  CHECK(!proto_data_reasm_feed(&r, &zeroLen, bytes, 0, 10, &out, &outLen),
        "a zero length fragment is refused");

  CHECK(r.packets_ok == 0, "no packet was assembled from malformed fragments");
  CHECK(r.dropped_bad == 6, "each malformed fragment is counted once");
}

void testIdWrapMidPacketDiscardsTheOldHalf() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);
  uint8_t bytes[PROTO_DATA_MAX_FRAG] = {0};

  // Half a packet with id 65535...
  proto_data_hdr_t first = {.packet_id = 65535, .total_len = 1518, .offset = 0, .frag_len = PROTO_DATA_MAX_FRAG, .flags = 0};
  const uint8_t* out = nullptr;
  size_t outLen = 0;
  CHECK(!proto_data_reasm_feed(&r, &first, bytes, first.frag_len, 10, &out, &outLen),
        "the first half is partial");

  // ...and then a different, smaller packet reuses the same id. The two must not
  // be stitched together: that would hand lwIP a frame with a header from one
  // packet and a body from another.
  proto_data_hdr_t second = {.packet_id = 65535, .total_len = 100, .offset = 0, .frag_len = 100, .flags = PROTO_DATA_F_LAST};
  CHECK(proto_data_reasm_feed(&r, &second, bytes, second.frag_len, 11, &out, &outLen),
        "the reused id assembles its own packet");
  CHECK(outLen == 100, "the new packet keeps its own length");
  CHECK(r.dropped_bad == 1, "the stale half is counted as dropped");
}

void testAbortFreesTheSlot() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);
  uint8_t bytes[PROTO_DATA_MAX_FRAG] = {0};
  const uint8_t* out = nullptr;
  size_t outLen = 0;

  proto_data_hdr_t first = {.packet_id = 21, .total_len = 1518, .offset = 0, .frag_len = PROTO_DATA_MAX_FRAG, .flags = 0};
  proto_data_reasm_feed(&r, &first, bytes, first.frag_len, 10, &out, &outLen);
  CHECK(r.slots[0].used || r.slots[1].used, "a slot is held by the half packet");

  proto_data_hdr_t abortHdr = {.packet_id = 21, .total_len = 1518, .offset = 0, .frag_len = 0, .flags = PROTO_DATA_F_ABORT};
  CHECK(!proto_data_reasm_feed(&r, &abortHdr, nullptr, 0, 11, &out, &outLen),
        "an abort never completes a packet");
  CHECK(r.dropped_abort == 1, "the abort is counted");
  for (int i = 0; i < PROTO_DATA_SLOTS; ++i) {
    CHECK(!r.slots[i].used, "the slot was released");
  }
}

void testExpiryDropsSilentSlots() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);
  uint8_t bytes[PROTO_DATA_MAX_FRAG] = {0};
  const uint8_t* out = nullptr;
  size_t outLen = 0;

  proto_data_hdr_t first = {.packet_id = 31, .total_len = 1518, .offset = 0, .frag_len = PROTO_DATA_MAX_FRAG, .flags = 0};
  proto_data_reasm_feed(&r, &first, bytes, first.frag_len, 1000, &out, &outLen);

  CHECK(proto_data_reasm_expire(&r, 1000 + PROTO_DATA_TIMEOUT_MS - 1) == 0,
        "a slot inside the timeout survives");
  CHECK(proto_data_reasm_expire(&r, 1000 + PROTO_DATA_TIMEOUT_MS) == 1,
        "a slot at the timeout is dropped");
  CHECK(r.dropped_timeout == 1, "and counted");
  CHECK(proto_data_reasm_expire(&r, 999999) == 0, "the second sweep finds nothing");
}

void testSlotExhaustionTakesTheOldest() {
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);
  uint8_t bytes[16] = {0};
  const uint8_t* out = nullptr;
  size_t outLen = 0;

  // Fill every slot with a different half packet.
  for (int i = 1; i <= PROTO_DATA_SLOTS; ++i) {
    proto_data_hdr_t h = {.packet_id = (uint16_t)i, .total_len = 60, .offset = 0, .frag_len = 16, .flags = 0};
    proto_data_reasm_feed(&r, &h, bytes, 16, 100 + (uint32_t)i, &out, &outLen);
  }

  // One more, with a fresh id. Something has to give, and it must be the oldest
  // (packet 1, timestamp 101), not an arbitrary slot.
  proto_data_hdr_t extra = {.packet_id = 100, .total_len = 60, .offset = 0, .frag_len = 16, .flags = 0};
  proto_data_reasm_feed(&r, &extra, bytes, 16, 999, &out, &outLen);

  bool sawOne = false;
  bool sawHundred = false;
  for (int i = 0; i < PROTO_DATA_SLOTS; ++i) {
    if (!r.slots[i].used) continue;
    if (r.slots[i].packet_id == 1) sawOne = true;
    if (r.slots[i].packet_id == 100) sawHundred = true;
  }
  CHECK(!sawOne, "the oldest half packet was evicted");
  CHECK(sawHundred, "the new one is present");
  CHECK(r.dropped_timeout == 1, "the eviction is counted as a timeout drop");
}

void testFragmentedAndReassembledSurvivesFullRange() {
  // The property the layer exists for: whatever the fragmenter emits, the
  // reassembler returns, byte for byte, across the whole legal size range.
  proto_data_reasm_t r;
  proto_data_reasm_init(&r);
  uint16_t id = 1;

  for (size_t len = 14; len <= PROTO_DATA_MAX_ETH; ++len) {
    Emitter e;
    auto frame = makeFrame(len, (uint8_t)(len * 13));
    CHECK(proto_data_fragment(id, frame.data(), frame.size(), emitThunk, &e) > 0, "fragmented");

    const uint8_t* out = nullptr;
    size_t outLen = 0;
    bool complete = false;
    for (const auto& f : e.sent) {
      if (proto_data_reasm_feed(&r, &f.hdr, f.bytes.data(), f.bytes.size(), 5000, &out, &outLen)) {
        complete = true;
        break;
      }
    }
    if (!complete || outLen != len || memcmp(out, frame.data(), len) != 0) {
      // %u, not %zu: this builds with MinGW, whose printf has no size_t length
      // modifier - it prints "zu" and then eats the argument.
      printf("FAIL round trip at length %u\n", (unsigned)len);
      ++gFailures;
      break;
    }
    ++id;
    if (id == 0) id = 1;
  }
  CHECK(r.dropped_bad == 0, "the whole sweep produced no rejects");
}

}  // namespace

int main() {
  testSmallFrameIsOneFragment();
  testLargeFrameSplitsAtPayloadCeiling();
  testExactlyOneFragmentFits();
  testRejectsImpossibleLengths();
  testSendFailureAbortsTheRest();
  testRoundTripReassemblesExactly();
  testOutOfOrderFragmentsStillComplete();
  testDuplicateFragmentIsNotDoubleCounted();
  testOverlappingFragmentIsAcceptedOnce();
  testLegacySplit();
  testMalformedFragmentsAreRejected();
  testIdWrapMidPacketDiscardsTheOldHalf();
  testAbortFreesTheSlot();
  testExpiryDropsSilentSlots();
  testSlotExhaustionTakesTheOldest();
  testFragmentedAndReassembledSurvivesFullRange();

  if (gFailures == 0) {
    printf("PASS proto_data\n");
    return 0;
  }
  printf("FAILURES: %d\n", gFailures);
  return 1;
}
