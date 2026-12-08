// Host tests for protocol/url_core.c.
//
// The behaviour being pinned is small but load-bearing: the egress rule table
// matches host suffixes, so a URL that is not reduced to its host means rules
// never apply. Includes the shapes that actually appear in the field — an
// IPv4 literal with a port, a bare domain with a path, and a scheme with no
// path at all.

#include "url_core.h"

#include <cstdio>
#include <cstring>

static int gChecks = 0;
static int gFailed = 0;

static void check(const char* url, const char* want) {
  char got[64];
  const size_t n = url_host(url, got, sizeof(got));
  ++gChecks;
  if (std::strcmp(got, want) != 0 || n != std::strlen(want)) {
    std::printf("FAIL url_host(%s) -> \"%s\" (%u), want \"%s\" (%u)\n",
                url == nullptr ? "(null)" : url, got, (unsigned)n, want,
                (unsigned)std::strlen(want));
    ++gFailed;
  }
}

static void test_shapes() {
  check("http://192.168.1.50:8099/via-rule", "192.168.1.50");
  check("http://192.168.1.50:8099", "192.168.1.50");
  check("http://192.168.1.50", "192.168.1.50");
  check("http://1.1.1.1/", "1.1.1.1");
  check("https://api.deepseek.com/v1/chat", "api.deepseek.com");
  check("https://api.deepseek.com", "api.deepseek.com");
  check("deepseek.com", "deepseek.com");
  check("deepseek.com/api?x=1", "deepseek.com");
  check("http://host?q=1", "host");
  check("http://host#frag", "host");
  check("", "");
  check("http://", "");
}

static void test_truncation() {
  char small[6];
  const size_t n = url_host("http://api.deepseek.com/x", small, sizeof(small));
  ++gChecks;
  if (n != 5 || std::strcmp(small, "api.d") != 0) {
    std::printf("FAIL truncation -> \"%s\" (%u)\n", small, (unsigned)n);
    ++gFailed;
  }

  char one[1];
  ++gChecks;
  if (url_host("http://x/", one, sizeof(one)) != 0 || one[0] != '\0') {
    std::printf("FAIL one-byte buffer wrote past the end\n");
    ++gFailed;
  }
}

static void test_edges() {
  char buf[16];
  ++gChecks;
  if (url_host(nullptr, buf, sizeof(buf)) != 0 || buf[0] != '\0') {
    std::printf("FAIL null url\n");
    ++gFailed;
  }
  ++gChecks;
  if (url_host("http://x/", nullptr, 0) != 0) {
    std::printf("FAIL null out\n");
    ++gFailed;
  }
  ++gChecks;
  if (url_host("http://x/", buf, 0) != 0) {
    std::printf("FAIL zero cap\n");
    ++gFailed;
  }
}

int main() {
  test_shapes();
  test_truncation();
  test_edges();
  if (gFailed == 0) {
    std::printf("PASS url_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAILED url_core (%d of %d checks)\n", gFailed, gChecks);
  return 1;
}
