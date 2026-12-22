// Host test for the pure suffix whitelist used by the optional domain mode.
#include <stdio.h>
#include <string.h>

#include "DomainPolicy.h"

static int failures = 0;
static void expect(bool cond, const char* what) {
  if (!cond) { printf("FAIL %s\n", what); ++failures; }
}

int main() {
  DomainPolicy::DomainRules rules;
  expect(rules.count() == 0, "starts empty");
  expect(rules.add("  *.Example.COM. "), "normalizes wildcard, case and dots");
  expect(rules.count() == 1 && strcmp(rules.at(0), "example.com") == 0, "stored canonical suffix");
  expect(rules.add("example.com") && rules.count() == 1, "duplicate is idempotent");
  expect(rules.allows("example.com"), "covers exact name");
  expect(rules.allows("API.Example.Com"), "covers subdomain case-insensitively");
  expect(!rules.allows("badexample.com"), "enforces label boundary");
  expect(!rules.allows("example.com.evil.test"), "rejects suffix position confusion");
  expect(!rules.add("127.0.0.1"), "rejects bare IPv4 literal");
  expect(!rules.add("https://example.com/path"), "rejects URL with scheme and path");
  expect(!rules.add("bad host.example"), "rejects whitespace");
  expect(!rules.add("-bad.example"), "rejects leading hyphen");
  expect(!rules.add("bad-.example"), "rejects trailing hyphen");
  expect(!rules.add("a..example"), "rejects empty label");
  expect(!rules.add(""), "rejects empty name");

  expect(rules.add(".api.other.org"), "adds a second explicit suffix");
  expect(rules.allows("v2.api.other.org"), "second suffix matches its subdomain");
  expect(rules.remove(" .API.other.org. "), "remove uses same normalization");
  expect(!rules.allows("v2.api.other.org"), "removed suffix no longer matches");
  expect(rules.allows("v2.example.com"), "unrelated suffix still covers it");

  const String serialized = rules.serialize();
  DomainPolicy::DomainRules restored;
  expect(restored.load(serialized), "round-trip load");
  expect(restored.count() == 1 && strcmp(restored.at(0), "example.com") == 0, "round-trip content");

  rules.clear();
  for (int i = 0; i < static_cast<int>(DomainPolicy::DomainRules::kMaxDomains); ++i) {
    char host[40];
    snprintf(host, sizeof host, "site%d.example", i);
    expect(rules.add(host), "fills remaining slots");
  }
  expect(rules.count() == DomainPolicy::DomainRules::kMaxDomains, "capacity is exact");
  expect(!rules.add("overflow.example"), "rejects entry beyond capacity");
  rules.clear();
  expect(rules.count() == 0 && !rules.allows("example.com"), "clear empties rules");

  if (failures) {
    printf("domain policy: %d failure(s)\n", failures);
    return 1;
  }
  printf("PASS domain policy: normalization, suffix boundary, capacity, removal and round trip\n");
  return 0;
}
