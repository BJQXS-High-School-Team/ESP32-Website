#pragma once
#include <stddef.h>
#include <stdint.h>

namespace GatewayBody {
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
template<class Read, class Sink>
bool copy(Read read, Sink& sink, bool chunked, bool hasLength, size_t length) {
  uint8_t buf[3072];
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
