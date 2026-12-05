// Host test: does the *whole frame layer* survive a lossy, fragmenting, byte
// oriented link? proto_codec_test checks the codec in isolation; this one checks
// the rule the S3 and C5 transports have to obey, because a SDIO slave packet
// arrives in one piece but the same frames also travel over UART/JTAG during
// bring-up and over the ESP-IDF log channel's byte stream.
//
// It also pins the two properties the higher layers depend on:
//   * a resync after garbage drops exactly the garbage and keeps the next frame,
//   * the seq counter is per-direction and 16-bit, so it may wrap.
//
//   g++ -std=c++17 -O2 -I coprocessor/protocol tests/host/proto_stream_test.cpp
//       coprocessor/protocol/proto_codec.c -o tests/host/proto_stream_test
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "proto_codec.h"

static int gFailures = 0;

#define CHECK(cond, what)                                    \
  do {                                                       \
    if (!(cond)) {                                           \
      printf("FAIL %s (%s:%d)\n", what, __FILE__, __LINE__); \
      ++gFailures;                                           \
    }                                                        \
  } while (0)

// Length of the frame at `p` if it starts with a valid header, else 0. This is
// the "how much do I still need" answer a streaming decoder must give.
static uint32_t s3_find_frame(const uint8_t* p, size_t n) {
  if (n < PROTO_HEADER_LEN) return 0;
  if (proto_read_u16(p) != PROTO_MAGIC) return 0;
  if (p[2] != PROTO_VERSION) return 0;
  const uint32_t plen = proto_read_u16(p + 6);
  if (plen > PROTO_MAX_PAYLOAD) return 0;
  return PROTO_HEADER_LEN + plen + PROTO_CRC_LEN;
}

int main(void) {
  // 1. Feed a concatenation of frames one byte at a time, as a UART would.
  const uint8_t a_payload[3] = {0x11, 0x22, 0x33};
  const uint8_t b_payload[0] = {};
  uint8_t a[PROTO_MAX_FRAME];
  uint8_t b[PROTO_MAX_FRAME];
  const size_t a_len = proto_encode(a, sizeof(a), PROTO_MSG_EVT_LOG, 1, a_payload, 3);
  const size_t b_len = proto_encode(b, sizeof(b), PROTO_MSG_HEARTBEAT, 2, b_payload, 0);
  CHECK(a_len == PROTO_HEADER_LEN + 3 + PROTO_CRC_LEN, "frame A encodes");
  CHECK(b_len == PROTO_HEADER_LEN + PROTO_CRC_LEN, "frame B encodes");

  std::vector<uint8_t> stream;
  stream.insert(stream.end(), a, a + a_len);
  stream.insert(stream.end(), b, b + b_len);

  size_t consumed = 0;
  int decoded = 0;
  uint8_t last_type = 0;
  uint16_t last_seq = 0;
  for (size_t i = 0; i < stream.size(); ++i) {
    const size_t avail = i + 1 - consumed;
    const uint32_t need = s3_find_frame(stream.data() + consumed, avail);
    if (need != 0 && avail >= need) {
      uint8_t type = 0;
      uint16_t seq = 0;
      const uint8_t* payload = nullptr;
      size_t plen = 0;
      if (proto_decode(stream.data() + consumed, need, &type, &seq, &payload, &plen)) {
        ++decoded;
        last_type = type;
        last_seq = seq;
      } else {
        printf("FAIL frame at offset %lu failed to decode\n", (unsigned long)consumed);
        ++gFailures;
      }
      consumed += need;
    }
  }
  CHECK(decoded == 2, "both frames decode out of a byte stream");
  CHECK(consumed == stream.size(), "the stream is consumed exactly");
  CHECK(last_type == PROTO_MSG_HEARTBEAT && last_seq == 2, "the second frame is the heartbeat");

  // 2. Garbage in front of a good frame must be skipped, and the good frame kept.
  std::vector<uint8_t> noisy;
  noisy.push_back(0x00);
  noisy.push_back(0xE5);  // half a magic
  noisy.push_back(0x13);  // not the version
  noisy.insert(noisy.end(), a, a + a_len);

  size_t p = 0;
  int found = 0;
  while (p < noisy.size()) {
    const uint32_t need = s3_find_frame(noisy.data() + p, noisy.size() - p);
    if (need != 0 && noisy.size() - p >= need) {
      uint8_t type = 0;
      uint16_t seq = 0;
      const uint8_t* payload = nullptr;
      size_t plen = 0;
      if (proto_decode(noisy.data() + p, need, &type, &seq, &payload, &plen)) {
        ++found;
        CHECK(type == PROTO_MSG_EVT_LOG && seq == 1, "the surviving frame is frame A");
        p += need;
        continue;
      }
    }
    ++p;  // resync one byte at a time
  }
  CHECK(found == 1, "exactly one frame is recovered from a noisy stream");

  // 3. seq is a 16-bit per-direction counter: it has to be allowed to wrap.
  uint8_t wrap[PROTO_MAX_FRAME];
  const size_t w1 = proto_encode(wrap, sizeof(wrap), PROTO_MSG_HEARTBEAT, 0xFFFF, nullptr, 0);
  uint8_t type = 0;
  uint16_t seq = 0;
  const uint8_t* payload = nullptr;
  size_t plen = 0;
  CHECK(proto_decode(wrap, w1, &type, &seq, &payload, &plen) && seq == 0xFFFF, "seq 0xFFFF rides");
  const size_t w2 = proto_encode(wrap, sizeof(wrap), PROTO_MSG_HEARTBEAT, 0x0000, nullptr, 0);
  CHECK(proto_decode(wrap, w2, &type, &seq, &payload, &plen) && seq == 0x0000, "seq wraps to 0");

  // 4. The struct payloads the dispatcher will read must survive a frame: an
  //    EVT_STATE carries proto_sta_state_t verbatim, and the receiver only ever
  //    sees the bytes.
  proto_sta_state_t in = {};
  in.state = 2;  // PROTO_STA_CONNECTED
  in.rssi = -57;
  in.channel = 44;
  in.band = 1;
  in.ssid_len = 11;
  memcpy(in.bssid, "\x02\x00\x00\x00\x00\x01", 6);
  memcpy(in.ssid, "iflytek-lab", 11);

  uint8_t frame[PROTO_MAX_FRAME] = {0};
  const size_t n = proto_encode(frame, sizeof(frame), PROTO_MSG_EVT_STATE, 9, &in, sizeof(in));
  proto_sta_state_t out = {};
  CHECK(proto_decode(frame, n, &type, &seq, &payload, &plen) && plen == sizeof(in),
        "an EVT_STATE payload is exactly sizeof(proto_sta_state_t)");
  memcpy(&out, payload, sizeof(out));
  CHECK(out.state == in.state && out.rssi == in.rssi && out.channel == in.channel &&
            out.band == in.band && out.ssid_len == in.ssid_len,
        "scalars survive the struct round trip");
  CHECK(memcmp(out.bssid, in.bssid, 6) == 0, "bssid survives");
  CHECK(memcmp(out.ssid, in.ssid, in.ssid_len) == 0, "ssid survives");

  // 5. A frame whose length field would overrun the buffer must be refused even
  //    when the header itself is legal: this is the classic streaming bug.
  uint8_t liar[PROTO_HEADER_LEN] = {0};
  proto_write_u16(liar, PROTO_MAGIC);
  liar[2] = PROTO_VERSION;
  liar[3] = PROTO_MSG_DATA;
  proto_write_u16(liar + 6, PROTO_MAX_PAYLOAD);
  CHECK(s3_find_frame(liar, sizeof(liar)) == PROTO_MAX_FRAME,
        "the parser asks for the whole frame before touching payload bytes");

  if (gFailures == 0) {
    printf("PASS proto_stream\n");
    return 0;
  }
  printf("FAILED: %d check(s)\n", gFailures);
  return 1;
}


