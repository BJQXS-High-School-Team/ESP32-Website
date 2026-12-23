#include "GatewayBody.h"
#include <cassert>
#include <cstring>
#include <string>

struct Sink {
  std::string result;
  bool write(const uint8_t* p, size_t n) {
    result.append(reinterpret_cast<const char*>(p), n);
    return true;
  }
};

int main() {
  auto check = [](std::string data, bool chunks, int length, int eof, bool success, std::string expected) {
    Sink sink;
    size_t pos = 0;
    auto read = [&](uint8_t* p, size_t n) -> int {
      if (pos == data.size()) return eof;
      n = std::min(n, std::min(size_t(2), data.size() - pos));
      memcpy(p, data.data() + pos, n);
      pos += n;
      return int(n);
    };
    assert(GatewayBody::copy(read, sink, chunks, length >= 0, length) == success);
    assert(sink.result == expected);
  };
  check("abc", false, 3, -1, true, "abc");
  check("abc", false, 4, 0, false, "abc");
  check("abc", false, 4, -1, false, "abc");
  check("", false, 0, -1, true, "");
  check("abc", false, -1, 0, true, "abc");
  check("abc", false, -1, -1, false, "abc");
  check("2;x=1\r\nab\r\n1\r\nc\r\n0\r\nTrailer: value\r\n\r\n", true, -1, 0, true, "abc");
  check("3\r\nab", true, -1, 0, false, "ab");
  check("2\r\nab\r\n", true, -1, 0, false, "ab");
  check("2\r\nab\r\n0\r\n", true, -1, -1, false, "ab");
  check("2\r\nabX\r\n0\r\n\r\n", true, -1, 0, false, "ab");
  check("xyz\r\n", true, -1, 0, false, "");
  check(std::string(513, 'x'), false, -1, 0, true, std::string(513, 'x'));
  check(std::string("a\0b", 3), false, 3, 0, true, std::string("a\0b", 3));
  GatewayBody::Gzip gzip;
  uint8_t member[] = {31,139,8,8,0,0,0,0,0,3,'x',0,3,0,0,0,0,0,0,0,0,0};
  assert(GatewayBody::gzipHeader(member, sizeof member, gzip));
  assert(gzip.bytes == 2 && gzip.offset == 12 && gzip.size == 0);
  member[3] = 4;
  assert(!GatewayBody::gzipHeader(member, sizeof member, gzip));
  assert(!GatewayBody::gzipHeader(member, 9, gzip));
  size_t value;
  assert(!GatewayBody::number("18446744073709551616", 10, value));
  assert(!GatewayBody::number("1a", 10, value));
}
