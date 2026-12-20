// Host-testable core for the S3-to-C5 diagnostic ICMP echo benchmark (B2).
//
// The firmware task owns sockets and timing only. Request construction,
// RFC 1071 checksums, byte-for-byte reply verification, per-sequence outcome
// accounting, and nearest-rank latency stats live here so the same code is
// exercised by host tests. No lwIP, Arduino, or OS dependency.
//
// Place BenchRun in static/global storage on the firmware (about 3.4 KiB); do
// not put it on the small diagnostic task stack. All sequences are fixed at
// kPlanned = 256, matching the historical L1 scenario. The caller supplies a
// monotonic microsecond clock. Packets are raw IPv4+ICMP buffers as returned
// by recvfrom() on the S3 raw ICMP socket.
#pragma once

#include <stdint.h>
#include <stddef.h>

namespace sdio_bench {

static const unsigned kPlanned = 256;
static const uint16_t kMaxPayloadBytes = 1460;
static const unsigned kHeaderBytes = 8;
static const uint64_t kSampleTimeoutUs = 200000;   // same per-sample bound as baseline
static const uint64_t kDeadlineUs = 6000000;       // 6 s scenario budget, checked before send/recv

static const uint8_t kPeerIp[4] = {10, 7, 0, 1};

enum ReplyKind : uint8_t {
  kReplyOther = 0,
  kReplyValid = 1,
  kReplyDuplicate = 2,
  kReplyLate = 3,
  kReplyCorrupt = 4,
  kReplyCorruptLate = 5
};

enum SampleState : uint8_t {
  kUnsent = 0,
  kPending = 1,
  kInFlight = 2,
  kOk = 3,
  kSendFail = 4,
  kTimeout = 5,
  kCorrupt = 6
};

inline uint16_t getBe16(const uint8_t* p) {
  return uint16_t((uint16_t(p[0]) << 8) | uint16_t(p[1]));
}

inline void putBe16(uint8_t* p, uint16_t value) {
  p[0] = uint8_t(value >> 8);
  p[1] = uint8_t(value);
}

// ---------------------------------------------------------------- checksum

// RFC 1071 one's-complement sum folded to 16 bits; len may be odd.
inline uint16_t internetChecksum(const uint8_t* data, unsigned len) {
  uint32_t sum = 0;
  unsigned i = 0;
  for (; i + 1u < len; i += 2u) {
    sum += (uint32_t(data[i]) << 8) | uint32_t(data[i + 1u]);
  }
  if (i < len) {
    sum += uint32_t(data[i]) << 8;
  }
  while (sum >> 16) {
    sum = (sum & 0xffffu) + (sum >> 16);
  }
  return uint16_t((~sum) & 0xffffu);
}

// ICMP checksum over the whole message, treating the checksum field as zero.
inline uint16_t echoChecksumZeroed(const uint8_t* icmp, unsigned len) {
  uint32_t sum = 0;
  unsigned i = 0;
  for (; i + 1u < len; i += 2u) {
    if (i != 2u) {
      sum += (uint32_t(icmp[i]) << 8) | uint32_t(icmp[i + 1u]);
    }
  }
  if (i < len) {
    sum += uint32_t(icmp[i]) << 8;
  }
  while (sum >> 16) {
    sum = (sum & 0xffffu) + (sum >> 16);
  }
  return uint16_t((~sum) & 0xffffu);
}

inline void writeEchoChecksum(uint8_t* frame, unsigned len) {
  const uint16_t checksum = echoChecksumZeroed(frame, len);
  frame[2] = uint8_t(checksum >> 8);
  frame[3] = uint8_t(checksum);
}

inline bool verifyEchoChecksum(const uint8_t* icmp, unsigned len) {
  const uint16_t expected = echoChecksumZeroed(icmp, len);
  return getBe16(icmp + 2) == expected;
}

// ----------------------------------------------------------- payload pattern

// Deterministic per-(tag, seq) bytes. The whole payload is compared on RX;
// a swapped sequence, stale tag, truncation, extension or bit flip fails.
inline uint32_t payloadSeed(uint16_t tag, uint16_t seq) {
  uint32_t x = (uint32_t(tag) << 16) | uint32_t(seq);
  x ^= 0x9e3779b9u;
  x *= 0x85ebca6bu;
  x ^= x >> 13;
  x *= 0xc2b2ae35u;
  x ^= x >> 16;
  return x;
}

inline uint8_t nextPayloadByte(uint32_t& state) {
  state = state * 1664525u + 1013904223u;  // Numerical Recipes LCG, high byte
  return uint8_t(state >> 24);
}

inline void fillPayload(uint8_t* out, unsigned len, uint16_t tag, uint16_t seq) {
  uint32_t state = payloadSeed(tag, seq);
  for (unsigned i = 0; i < len; ++i) {
    out[i] = nextPayloadByte(state);
  }
}

inline bool payloadMatches(const uint8_t* data, unsigned len,
                           uint16_t tag, uint16_t seq) {
  uint32_t state = payloadSeed(tag, seq);
  for (unsigned i = 0; i < len; ++i) {
    if (data[i] != nextPayloadByte(state)) return false;
  }
  return true;
}

// Builds type 8/code 0 echo request with big-endian ID/seq and deterministic
// payload. Checksum bytes are zeroed here; timing of writeEchoChecksum() is
// intentionally separable so firmware can report checksum overhead.
inline void prepareEchoRequestBody(uint8_t* frame, unsigned payloadBytes,
                                   uint16_t tag, unsigned seq) {
  frame[0] = 8;
  frame[1] = 0;
  frame[2] = 0;
  frame[3] = 0;
  putBe16(frame + 4, tag);
  putBe16(frame + 6, uint16_t(seq));
  fillPayload(frame + kHeaderBytes, payloadBytes, tag, uint16_t(seq));
}

// ----------------------------------------------------------------- summary

struct BenchSummary {
  uint32_t planned;
  uint32_t tag;
  uint32_t payload;
  uint32_t window;
  uint32_t attempts;
  uint32_t send_fail;
  uint32_t sent_ok;
  uint32_t unique;
  uint32_t corrupt;
  uint32_t timeout;
  uint32_t inflight;
  uint32_t unsent;
  uint32_t duplicate;
  uint32_t late;
  uint32_t corrupt_late;
  uint32_t other;
  uint32_t rtt_count;
  uint32_t rtt_min_us;
  uint32_t rtt_mean_us;
  uint32_t rtt_p50_us;
  uint32_t rtt_p95_us;
  uint32_t rtt_max_us;
  uint64_t rtt_total_us;

  bool accountingOk() const {
    return planned == attempts + unsent &&
           attempts == send_fail + sent_ok &&
           sent_ok == unique + corrupt + timeout + inflight &&
           unique == rtt_count;
  }
};

// ---------------------------------------------------------- run state machine

// One instance tracks one scenario (256 sequences). State transitions are
// driven synchronously by the caller:
//   beginAttempt(seq) -> attemptFailed(seq) | attemptSucceeded(seq, sentAt)
//   -> onPacket(...) and/or expire(now) -> finish(now).
// A sequence is terminal exactly once (Ok, SendFail, Timeout or Corrupt).
// Duplicate/late/corrupt-late packets are events and never alter terminal
// outcomes or the accounting equalities.
class BenchRun {
 public:
  BenchRun() { reset(0, 0, 0); }

  void reset(uint16_t tag, unsigned payloadBytes, unsigned window) {
    for (unsigned i = 0; i < kPlanned; ++i) {
      state_[i] = kUnsent;
      sentAt_[i] = 0;
    }
    attempts_ = 0;
    done_ = 0;
    duplicate_ = 0;
    late_ = 0;
    corruptLate_ = 0;
    other_ = 0;
    rttCount_ = 0;
    tag_ = tag;
    payload_ = payloadBytes;
    window_ = window;
  }

  unsigned attempts() const { return attempts_; }
  unsigned doneCount() const { return done_; }
  unsigned payloadBytes() const { return payload_; }
  unsigned window() const { return window_; }
  uint16_t tag() const { return tag_; }

  SampleState stateOf(unsigned seq) const {
    return seq < kPlanned ? state_[seq] : kUnsent;
  }
  bool canStart() const {
    return attempts_ < kPlanned && (attempts_ - done_) < window_;
  }

  // Reserve the next sequence number before calling sendto(). attempts counts
  // actual send attempts, including those that subsequently fail.
  bool beginAttempt(unsigned seq) {
    if (seq >= kPlanned || seq != attempts_ || !canStart()) return false;
    state_[seq] = kPending;
    sentAt_[seq] = 0;
    ++attempts_;
    return true;
  }

  bool attemptFailed(unsigned seq) {
    if (seq >= attempts_ || state_[seq] != kPending) return false;
    state_[seq] = kSendFail;
    sentAt_[seq] = 0;
    ++done_;
    return true;
  }

  bool attemptSucceeded(unsigned seq, uint64_t sentAtUs) {
    if (seq >= attempts_ || state_[seq] != kPending) return false;
    state_[seq] = kInFlight;
    sentAt_[seq] = sentAtUs;
    return true;
  }

  // Converts in-flight samples whose per-sample timeout elapsed into timeouts.
  // Valid, unique replies arriving afterwards are late events.
  unsigned expire(uint64_t nowUs) {
    unsigned expired = 0;
    for (unsigned i = 0; i < attempts_; ++i) {
      if (state_[i] == kInFlight && nowUs >= sentAt_[i] &&
          nowUs - sentAt_[i] >= kSampleTimeoutUs) {
        state_[i] = kTimeout;
        ++done_;
        ++expired;
      }
    }
    return expired;
  }

  // Consume one raw IPv4+ICMP packet. nowUs is the arrival timestamp captured
  // immediately after recvfrom() returns, before this verification runs.
  ReplyKind onPacket(const uint8_t* packet, int len, uint64_t nowUs) {
    if (packet == nullptr || len < 28) {
      ++other_;
      return kReplyOther;
    }
    const unsigned n = unsigned(len);
    if ((packet[0] >> 4) != 4) {
      ++other_;
      return kReplyOther;
    }
    const unsigned ihl = unsigned(packet[0] & 0x0f) * 4u;
    if (ihl < 20u || n < ihl + kHeaderBytes || packet[9] != 1) {
      ++other_;
      return kReplyOther;
    }
    for (unsigned i = 0; i < 4; ++i) {
      if (packet[12 + i] != kPeerIp[i]) {
        ++other_;
        return kReplyOther;
      }
    }
    const uint8_t* icmp = packet + ihl;
    const uint16_t pktTag = getBe16(icmp + 4);
    const uint16_t pktSeq = getBe16(icmp + 6);
    if (pktTag != tag_ || pktSeq >= kPlanned) {
      ++other_;
      return kReplyOther;
    }

    const unsigned icmpLen = payload_ + kHeaderBytes;
    if (icmp[0] != 0 || icmp[1] != 0) {
      // Only echo replies participate in this scenario. Coincidentally matching
      // id/seq in another ICMP type is unrelated traffic, not a corrupt reply.
      ++other_;
      return kReplyOther;
    }
    bool good = (n == ihl + icmpLen &&
                 verifyEchoChecksum(icmp, icmpLen) &&
                 payloadMatches(icmp + kHeaderBytes, payload_, tag_, pktSeq));
    const SampleState state = state_[pktSeq];
    if (!good) {
      if (state == kInFlight) {
        state_[pktSeq] = kCorrupt;
        ++done_;
        return kReplyCorrupt;
      }
      if (state == kOk || state == kTimeout || state == kCorrupt ||
          state == kSendFail) {
        ++corruptLate_;
        return kReplyCorruptLate;
      }
      ++other_;
      return kReplyOther;
    }

    if (state == kInFlight) {
      uint64_t delta = nowUs >= sentAt_[pktSeq] ? nowUs - sentAt_[pktSeq] : 0;
      const uint32_t rtt = delta > 0xffffffffULL ? 0xffffffffu : uint32_t(delta);
      state_[pktSeq] = kOk;
      ++done_;
      rttUs_[rttCount_++] = rtt;
      return kReplyValid;
    }
    if (state == kOk) {
      ++duplicate_;
      return kReplyDuplicate;
    }
    if (state == kTimeout || state == kCorrupt || state == kSendFail) {
      ++late_;
      return kReplyLate;
    }
    ++other_;
    return kReplyOther;
  }

  // Finalizes the scenario at the observed end time (expire first), tallies
  // terminal outcomes from sequence states, sorts recorded RTT samples in place
  // and computes nearest-rank P50/P95 plus max. Finish is idempotent for a
  // fixed nowUs.
  BenchSummary finish(uint64_t nowUs) {
    expire(nowUs);
    BenchSummary s = {};
    s.planned = kPlanned;
    s.tag = tag_;
    s.payload = payload_;
    s.window = window_;
    s.attempts = attempts_;
    s.duplicate = duplicate_;
    s.late = late_;
    s.corrupt_late = corruptLate_;
    s.other = other_;
    s.rtt_count = rttCount_;
    s.rtt_total_us = 0;

    unsigned ok = 0, fail = 0, corrupt = 0, timeout = 0, inflight = 0, unsent = 0;
    for (unsigned i = 0; i < kPlanned; ++i) {
      switch (state_[i]) {
        case kOk: ++ok; break;
        case kSendFail: ++fail; break;
        case kCorrupt: ++corrupt; break;
        case kTimeout: ++timeout; break;
        case kInFlight: ++inflight; break;
        case kUnsent:
        case kPending: ++unsent; break;
      }
    }
    s.unique = ok;
    s.send_fail = fail;
    s.corrupt = corrupt;
    s.timeout = timeout;
    s.inflight = inflight;
    s.unsent = unsent;
    s.sent_ok = ok + corrupt + timeout + inflight;

    sortRtts(rttUs_, rttCount_);
    uint64_t sum = 0;
    for (unsigned i = 0; i < rttCount_; ++i) {
      sum += rttUs_[i];
    }
    s.rtt_total_us = sum;
    if (rttCount_ != 0) {
      s.rtt_min_us = rttUs_[0];
      s.rtt_max_us = rttUs_[rttCount_ - 1];
      s.rtt_p50_us = nearestRank(rttUs_, rttCount_, 50);
      s.rtt_p95_us = nearestRank(rttUs_, rttCount_, 95);
      s.rtt_mean_us = uint32_t(sum / rttCount_);
    }
    return s;
  }

 private:
  static void sortRtts(uint32_t* values, unsigned count) {
    for (unsigned i = 1; i < count; ++i) {
      const uint32_t value = values[i];
      unsigned j = i;
      while (j > 0 && values[j - 1] > value) {
        values[j] = values[j - 1];
        --j;
      }
      values[j] = value;
    }
  }

  // Nearest-rank percentile: ceil(percent/100 * count), 1-based; rank 0 -> 0.
  static uint32_t nearestRank(const uint32_t* sorted, unsigned count, unsigned percent) {
    if (count == 0) return 0;
    unsigned rank = (percent * count + 99u) / 100u;
    if (rank == 0) rank = 1;
    if (rank > count) rank = count;
    return sorted[rank - 1];
  }

  SampleState state_[kPlanned];
  uint64_t sentAt_[kPlanned];
  uint32_t rttUs_[kPlanned];
  uint32_t rttCount_;
  unsigned attempts_;
  unsigned done_;
  unsigned duplicate_;
  unsigned late_;
  unsigned corruptLate_;
  unsigned other_;
  uint16_t tag_;
  unsigned payload_;
  unsigned window_;
};

}  // namespace sdio_bench
