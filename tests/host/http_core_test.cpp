// Host tests for protocol/http_core.c.
//
// The rule this pins decides whether the board may send a second request down a
// connection it already has. Getting it wrong in the permissive direction is
// the expensive kind: the next request starts reading in the middle of the
// previous body, which looks like "the first sync worked and the second one
// returned nonsense". So most of these cases are the ones that must say *no*.
//
// The heads below are the shapes the relay in cloud/service.py actually sends
// (HTTP/1.1 plus Content-Length), the ones a proxy in between may add
// (Connection: close, chunked), and the broken ones a truncated read produces.

#include "http_core.h"

#include <cstdio>
#include <cstring>

static int gChecks = 0;
static int gFailed = 0;

static void check(const char* name, const char* head, bool want_keep, bool want_chunked,
                  size_t want_length) {
  bool chunked = !want_chunked;
  size_t length = want_length == 0 ? 99 : 0;
  const bool got = http_may_keep_alive(head, head == nullptr ? 0 : std::strlen(head), &chunked,
                                       &length);
  ++gChecks;
  if (got != want_keep || chunked != want_chunked || length != want_length) {
    std::printf("FAIL %s: keep=%d (want %d) chunked=%d (want %d) length=%u (want %u)\n", name,
                got ? 1 : 0, want_keep ? 1 : 0, chunked ? 1 : 0, want_chunked ? 1 : 0,
                (unsigned)length, (unsigned)want_length);
    ++gFailed;
  }
}

int main() {
  // The relay's own answer: reusable.
  check("relay 200", "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 27\r\n\r\n",
        true, false, 27);
  // Header names are case-insensitive; values arrive with padding.
  check("lowercase name", "HTTP/1.1 200 OK\r\ncontent-length:   64\r\n\r\n", true, false, 64);
  check("shouty name", "HTTP/1.1 200 OK\r\nCONTENT-LENGTH: 5\r\n\r\n", true, false, 5);
  check("empty body", "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\n\r\n", true, false, 0);
  // HTTP/1.0 closes unless it says otherwise.
  check("1.0 implicit close", "HTTP/1.0 200 OK\r\nContent-Length: 12\r\n\r\n", false, false, 12);
  check("1.0 keep-alive", "HTTP/1.0 200 OK\r\nContent-Length: 12\r\nConnection: keep-alive\r\n\r\n",
        true, false, 12);
  // An explicit close wins over everything.
  check("1.1 close", "HTTP/1.1 200 OK\r\nContent-Length: 12\r\nConnection: close\r\n\r\n", false,
        false, 12);
  check("1.0 close and keep-alive",
        "HTTP/1.0 200 OK\r\nConnection: keep-alive\r\nConnection: close\r\n\r\n", false, false, 0);
  // Chunked framing: the reader does not drain trailers, so never reuse.
  check("chunked", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n", false, true, 0);
  check("gzip then chunked", "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n", false,
        true, 0);
  check("chunked with length",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 8\r\n\r\n", false, true, 8);
  // No framing at all: we would have to read until the socket closes.
  check("no framing", "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n", false, false, 0);
  // A length we cannot trust counts as no framing.
  check("bad length", "HTTP/1.1 200 OK\r\nContent-Length: abc\r\n\r\n", false, false, 0);
  check("half length", "HTTP/1.1 200 OK\r\nContent-Length: 12x\r\n\r\n", false, false, 0);
  // A head that was cut off mid-flight must not be treated as complete. The
  // length is still reported (1): refusing to reuse does not mean hiding what
  // was parsed - the caller needs it to know where this body ends.
  check("truncated", "HTTP/1.1 200 OK\r\nContent-Length: 1", false, false, 1);
  // Header names are matched whole: this is not a Connection header.
  check("x-connection", "HTTP/1.1 200 OK\r\nX-Connection: close\r\nContent-Length: 3\r\n\r\n", true,
        false, 3);
  // Not an HTTP answer at all.
  check("garbage", "SSH-2.0-OpenSSH_9.6\r\n\r\n", false, false, 0);
  check("null head", nullptr, false, false, 0);

  if (gFailed == 0) {
    std::printf("PASS http_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAILED http_core: %d of %d checks\n", gFailed, gChecks);
  return 1;
}
