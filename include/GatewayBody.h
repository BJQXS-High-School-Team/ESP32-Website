#pragma once
#include <stddef.h>
#include <stdint.h>

namespace GatewayBody {
struct Gzip {
  size_t offset = 0, bytes = 0;
  uint32_t crc = 0, size = 0;
};

// Single RFC 1952 member. The device decoder also checks the consumed byte
// count and trailer CRC, so concatenated or truncated members cannot pass.
inline bool gzipHeader(const uint8_t* data, size_t length, Gzip& meta) {
  if (length < 20 || data[0] != 31 || data[1] != 139 || data[2] != 8 || (data[3] & 0xe0)) return false;
  size_t i = 10;
  const size_t end = length - 8;
  if (data[3] & 4) {
    if (i+2 > end) return false;
    const size_t extra = data[i] | (size_t(data[i+1]) << 8);
    i += 2 + extra;
    if (i > end) return false;
  }
  for (unsigned flag = 8; flag <= 16; flag <<= 1) {
    if (!(data[3] & flag)) continue;
    while (i < end && data[i]) ++i;
    if (i >= end) return false;
    ++i;
  }
  if (data[3] & 2) i += 2;
  if (i >= end) return false;
  auto word = [](const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
  };
  meta = {i, end-i, word(data+end), word(data+end+4)};
  return true;
}

inline bool number(const char* p, unsigned base, size_t& out) {
  const char* start = p;
  out = 0;
  for (; *p && !(base == 16 && *p == ';'); ++p) {
    unsigned digit = *p >= '0' && *p <= '9' ? *p - '0' :
                     *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 :
                     *p >= 'A' && *p <= 'F' ? *p - 'A' + 10 : 16;
    if (digit >= base || out > (SIZE_MAX - digit) / base) return false;
    out = out * base + digit;
  }
  return p != start;
}

// read returns zero for EOF and a negative value for timeout/error.
// Only a complete response may receive a downstream terminating chunk.
template<size_t BufferSize = 3072, class Read, class Sink>
bool copy(Read read, Sink& sink, bool chunked, bool hasLength, size_t length) {
  static_assert(BufferSize >= 512);
  uint8_t buf[BufferSize];
  auto payload = [&](size_t left, bool untilClose) {
    while (untilClose || left) {
      size_t want = untilClose || left > sizeof buf ? sizeof buf : left;
      int n = read(buf, want);
      if (n <= 0) return untilClose && n == 0;
      if (!sink.write(buf, size_t(n))) return false;
      if (!untilClose) left -= size_t(n);
    }
    return true;
  };
  if (!chunked) return payload(length, !hasLength);

  auto line = [&]() {
    size_t n = 0;
    while (n < 512) {
      uint8_t c = 0;
      if (read(&c, 1) != 1 || !c || c == '\n') return false;
      if (c == '\r') {
        buf[n] = 0;
        return read(&c, 1) == 1 && c == '\n';
      }
      buf[n++] = c;
    }
    return false;
  };
  for (;;) {
    size_t count;
    if (!line() || !number(reinterpret_cast<char*>(buf), 16, count)) return false;
    if (!count) {
      // Consume trailers and require the empty line terminating the message.
      for (unsigned i = 0; i <= 64; ++i) {
        if (!line()) return false;
        if (!buf[0]) return true;
      }
      return false;
    }
    if (!payload(count, false) || !line() || buf[0]) return false;
  }
}
}
