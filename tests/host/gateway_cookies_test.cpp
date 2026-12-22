// Host test for the gateway's server-side upstream cookie jar.
#include <stdio.h>
#include <string.h>

#include "GatewayCookies.h"

int64_t gFakeEspTimerUs = 1000000;
static int failures = 0;
static void expect(bool cond, const char* what) {
  if (!cond) { printf("FAIL %s\n", what); ++failures; }
}
static bool has(const String& header, const char* text) {
  return header.indexOf(text) >= 0;
}

int main() {
  GatewayCookies::clear();
  GatewayCookies::store("u1", "www.example.com", "/app/login", true,
                        "sid=abc123; Path=/app; HttpOnly; Secure; SameSite=Lax");
  String h = GatewayCookies::requestHeader("u1", "www.example.com", "/app/page?q=1", true);
  expect(h == "Cookie: sid=abc123\r\n", "secure session cookie sent on matching path with query");
  expect(GatewayCookies::requestHeader("u1", "www.example.com", "/app/page", false).isEmpty(),
         "Secure cookie withheld from http");
  expect(GatewayCookies::requestHeader("u2", "www.example.com", "/app/page", true).isEmpty(),
         "cookies isolated by portal session token");
  expect(GatewayCookies::requestHeader("u1", "api.example.com", "/app/page", true).isEmpty(),
         "host-only cookie not sent to sibling subdomain");
  expect(GatewayCookies::requestHeader("u1", "www.example.com", "/application", true).isEmpty(),
         "cookie path enforces segment boundary");

  GatewayCookies::store("u1", "example.com", "/", false, "pref=dark; Domain=.example.com; Path=/");
  expect(GatewayCookies::requestHeader("u1", "cdn.example.com", "/x", true) == "Cookie: pref=dark\r\n",
         "domain cookie matches another subdomain");
  expect(has(GatewayCookies::requestHeader("u1", "www.example.com", "/app/x", true), "pref=dark"),
         "sibling cookie coexists");
  expect(GatewayCookies::requestHeader("u1", "badexample.com", "/", true).isEmpty(),
         "domain cookie enforces label boundary");
  GatewayCookies::store("u1", "www.example.com", "/", true, "evil=x; Domain=evil.com");
  expect(!has(GatewayCookies::requestHeader("u1", "www.example.com", "/", true), "evil=x"),
         "foreign Domain attribute rejected");

  GatewayCookies::store("u1", "www.example.com", "/app/login", true, "sid=updated; Path=/app");
  expect(has(GatewayCookies::requestHeader("u1", "www.example.com", "/app/page", true), "sid=updated"),
         "same name/domain/path overwrites");
  GatewayCookies::store("u1", "www.example.com", "/app/login", true, "sid=gone; Path=/app; Max-Age=0");
  expect(!has(GatewayCookies::requestHeader("u1", "www.example.com", "/app/page", true), "sid="),
         "Max-Age=0 removes cookie");

  GatewayCookies::store("u1", "example.com", "/", false, "short=1; Path=/; Max-Age=2");
  expect(has(GatewayCookies::requestHeader("u1", "example.com", "/", true), "short=1"),
         "cookie present before Max-Age expiry");
  gFakeEspTimerUs += 3000000;
  expect(!has(GatewayCookies::requestHeader("u1", "example.com", "/", true), "short=1"),
         "cookie expires using monotonic milliseconds");
  expect(has(GatewayCookies::requestHeader("u1", "example.com", "/", true), "pref=dark"),
         "session cookie survives clock advance");

  GatewayCookies::store("u1", "example.com", "/", false, "bad name=1");
  expect(!has(GatewayCookies::requestHeader("u1", "example.com", "/", true), "bad name"),
         "invalid cookie name rejected");
  String longValue;
  for (int i = 0; i < 900; ++i) longValue += 'a';
  GatewayCookies::store("u1", "example.com", "/", false, String("big=") + longValue);
  expect(!has(GatewayCookies::requestHeader("u1", "example.com", "/", true), "big="),
         "oversized cookie value rejected");
  GatewayCookies::clear();
  expect(GatewayCookies::requestHeader("u1", "example.com", "/", true).isEmpty(), "clear empties jar");

  if (failures) {
    printf("gateway cookies: %d failure(s)\n", failures);
    return 1;
  }
  printf("PASS gateway cookies: isolation, path/domain/secure matching, overwrite and expiry\n");
  return 0;
}
