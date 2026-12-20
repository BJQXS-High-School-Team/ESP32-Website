// Host test for the pure egress policy table (no sockets / NVS required).
#include <stdio.h>
#include <string.h>

#include "RoutePolicy.h"

static int failures = 0;
static void expect(bool cond, const char* what) {
  if (!cond) { printf("FAIL %s\n", what); ++failures; }
}

int main() {
  RouteTable table;
  String why;
  expect(table.choose("api.example.com") == RouteEgress::C5, "unknown host uses C5");
  expect(table.set("Example.COM.", RouteEgress::STA, &why), "normalized suffix accepted");
  expect(table.count() == 1 && strcmp(table.hostAt(0), "example.com") == 0, "lowercase no trailing dot");
  expect(table.choose("api.example.com") == RouteEgress::STA, "subdomain uses suffix rule");
  expect(table.choose("EXAMPLE.com") == RouteEgress::STA, "case-insensitive query");
  expect(table.choose("badexample.com") == RouteEgress::C5, "label boundary");

  expect(table.set(".api.example.com", RouteEgress::C5, &why), "longer override accepted");
  expect(table.choose("v2.api.example.com") == RouteEgress::C5, "longest suffix wins");
  expect(table.choose("api.example.com") == RouteEgress::C5, "exact suffix wins");
  expect(table.choose("example.com") == RouteEgress::STA, "short suffix remains");
  expect(table.set("api.example.com", RouteEgress::STA, &why) && table.count() == 2, "upsert in place");
  expect(table.choose("api.example.com") == RouteEgress::STA, "updated value applied");

  // Round-trip through the same line format persisted in NVS.
  RouteTable restored;
  expect(restored.load(table.serialize()) == 2, "load restores two rules");
  expect(restored.choose("x.api.example.com") == RouteEgress::STA, "restored override");
  expect(restored.serialize() == table.serialize(), "stable serialization");

  expect(!table.set("https://example.org/path", RouteEgress::C5, &why), "URL rejected");
  expect(!table.set("has space.example.com", RouteEgress::C5, &why), "space rejected");
  expect(!table.set("bad|host.example.com", RouteEgress::C5, &why), "bad character rejected");
  expect(!table.set("", RouteEgress::C5, &why), "empty host rejected");
  String tooLong;
  for (int i = 0; i < 48; ++i) tooLong += 'a';
  expect(!table.set(tooLong.c_str(), RouteEgress::C5, &why), "48 bytes rejected");
  for (int i = 0; i < 6; ++i) {
    char host[32];
    snprintf(host, sizeof host, "host%d.example", i);
    expect(table.set(host, RouteEgress::STA, &why), "fills remaining slot");
  }
  expect(table.count() == 8, "capacity eight");
  expect(!table.set("overflow.example", RouteEgress::C5, &why) && why.indexOf("满") >= 0, "ninth rule rejected");
  expect(table.clear(" .EXAMPLE.com. ", &why) && table.count() == 7, "clear normalizes host");
  expect(!table.clear("example.com", &why), "missing clear reports failure");

  RouteEgress parsed = RouteEgress::C5;
  expect(routeEgressFromName("default", &parsed) && parsed == RouteEgress::STA, "default alias is STA");
  expect(routeEgressFromName("c5", &parsed) && parsed == RouteEgress::C5, "c5 name");
  expect(!routeEgressFromName("wlan", &parsed), "unknown egress rejected");

  // Malformed persisted lines are ignored, valid ones still load.
  RouteTable tolerant;
  expect(tolerant.load("badline\nnot a host=default\ngood.example=default\nfoo=c4\n") == 1,
         "load skips invalid lines");
  expect(tolerant.choose("www.good.example") == RouteEgress::STA, "valid persisted line works");
  printf(failures == 0 ? "PASS route policy\n" : "FAILURES: %d\n", failures);
  return failures == 0 ? 0 : 2;
}
