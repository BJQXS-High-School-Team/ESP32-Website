#pragma once

// Phase 1.6: who carries the packet.
//
// Both radios end up on the same LAN here (the S3's station link and the C5's
// station link each get a DHCP lease from the same router), so "which netif"
// cannot be answered by looking at the destination address: lwIP would pick
// whichever netif happens to match first. A rule has to decide, and the
// decision has to be pinned onto the connection itself.
//
// Two halves, deliberately small:
//
//   * a rule table (host suffix + port -> egress), so an operator can say
//     "anything for api.deepseek.com goes out through the C5";
//   * `fetch()`, one HTTP GET over a raw lwIP PCB that is *bound to the uplink's
//     address*. Binding the source address is what pins the route: lwIP's
//     ip4_route_src() then has exactly one netif that owns that address.
//
// If the C5 uplink is not usable (link down, no lease) `fetch()` falls back to
// the S3's own station and says so, rather than failing: "the C5 is gone" must
// not mean "the board is offline".
#include "NativeText.h"

class C5Link;
class C5Netif;
class CaptureLog;

class UpstreamRouter {
 public:
  enum class Egress { Default, C5 };

  static UpstreamRouter& instance();

  void begin(C5Link* link, C5Netif* netif, CaptureLog* log);

  // Which egress a destination should use, before asking whether it is usable.
  Egress choose(const char* host, uint16_t port) const;

  // Rule table, persisted to flash ("uroute", one "host=egress" per line).
  bool setRule(const char* host, Egress egress, char* why, size_t why_cap);
  bool clearRule(const char* host, char* why, size_t why_cap);
  String rulesJson() const;

  // One HTTP GET, optionally pinned to the C5 uplink.
  struct FetchResult {
    int status;            // HTTP status, or 0 when the connection failed
    uint32_t bytes;        // body bytes read (bounded)
    uint32_t ms;           // wall time
    char egress[8];        // "c5" or "default" - what actually carried it
    char source[16];       // local address the PCB was bound to
    char first_line[64];   // status line, for evidence
    bool fell_back;        // asked for the C5, got the S3
  };
  bool fetch(const char* url, Egress want, FetchResult* out, char* why, size_t why_cap);

  // Phase 1.8: the same road, read to the end. `fetch()` stops after the headers
  // because it only has to prove a path works; this one keeps reading until the
  // body ends (or `max_bytes` arrives) and reports how long it took, so the
  // roadmap can print a throughput number instead of a promise.
  bool bench(const char* url, Egress want, uint32_t max_bytes, FetchResult* out, char* why,
             size_t why_cap);

  String statusJson() const;

  // Diagnostic: ask lwIP which netif it would use for this destination, from
  // the tcpip thread (ip4_route asserts core-locked). Returns "" when lwIP says
  // there is no route at all.
  String routeProbe(uint32_t dest_be) const;

 private:
  UpstreamRouter() = default;

  struct Rule {
    char host[48];
    Egress egress;
    bool used;
  };
  static constexpr int kMaxRules = 8;
  Rule rules_[kMaxRules]{};
  int rule_count_ = 0;

  C5Link* link_ = nullptr;
  C5Netif* netif_ = nullptr;
  CaptureLog* log_ = nullptr;
  bool loaded_ = false;

  void loadRules();
  void saveRules() const;
  bool uplinkUsable(uint32_t* addr) const;
  // The one connection path: dial (directly, or through the C5 relay), ask for
  // the URL, then read. `stop_at_headers` is what separates fetch() from bench().
  bool transfer(const char* url, Egress want, uint32_t max_body, bool stop_at_headers,
                FetchResult* out, char* why, size_t why_cap);
};
