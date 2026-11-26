// Host test for the ClientHello parser. Build with:
//   g++ -std=c++17 -I tests/host -I include tests/host/test_parse.cpp src/TlsHello.cpp -o test_parse
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "TlsHello.h"

int main(int argc, char** argv) {
  const char* path = argc > 1 ? argv[1] : "tests/host/hello.bin";
  FILE* f = fopen(path, "rb");
  if (f == nullptr) {
    printf("cannot open %s\n", path);
    return 1;
  }
  static unsigned char data[8192];
  const size_t n = fread(data, 1, sizeof(data), f);
  fclose(f);

  TlsHello hello;
  const bool ok = parseClientHello(data, n, hello);
  printf("valid=%d sni=%s alpn=%s curves=%s version=%u ciphers=%u first=0x%04X exts=%u ja3=%s\n",
         ok ? 1 : 0, hello.sni, hello.alpn, hello.curves, hello.version, hello.cipherCount,
         hello.firstCipher, hello.extensionCount, hello.ja3);

  int failures = 0;
  auto expect = [&failures](bool cond, const char* what) {
    if (!cond) {
      printf("FAIL %s\n", what);
      failures++;
    }
  };
  expect(ok, "parse returned true");
  expect(strcmp(hello.sni, "www.iflytek.com") == 0, "sni");
  expect(strcmp(hello.alpn, "h2") == 0, "alpn");
  expect(strcmp(hello.curves, "29") == 0, "curves");
  expect(hello.version == 0x0303, "version");
  expect(hello.cipherCount == 3, "cipher count ignores GREASE");
  expect(hello.firstCipher == 0x1301, "first cipher");
  expect(hello.extensionCount == 5, "extension count ignores GREASE");
  printf(failures == 0 ? "PASS\n" : "FAILURES: %d\n", failures);
  return failures == 0 ? 0 : 2;
}
