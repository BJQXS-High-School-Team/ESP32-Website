#pragma once

#include "NativeText.h"

// Host-suffix policy for the two real egresses of this board:
//   C5  - the companion radio, reached through the SDIO netif (primary);
//   STA - the S3's own Wi-Fi station interface (optional second uplink).
// The table itself is pure so the matching and persistence format can be
// exercised by the host suite. Runtime I/O and NVS live in RoutePolicy.cpp.
enum class RouteEgress : uint8_t { C5 = 0, STA = 1 };
inline const char* routeEgressName(RouteEgress e) { return e == RouteEgress::STA ? "default" : "c5"; }
bool routeEgressFromName(const String& name, RouteEgress* out);

class RouteTable {
 public:
  static constexpr int kMaxRules = 8;
  static constexpr size_t kHostMax = 48;

  RouteEgress choose(const char* host, uint16_t port = 0) const;
  bool set(const char* host, RouteEgress egress, String* why);
  bool clear(const char* host, String* why);
  int count() const { return count_; }
  const char* hostAt(int i) const { return i >= 0 && i < count_ ? rules_[i] : ""; }
  RouteEgress egressAt(int i) const { return i >= 0 && i < count_ ? egress_[i] : RouteEgress::C5; }
  String serialize() const;
  int load(const String& text);

 private:
  char rules_[kMaxRules][kHostMax]{};
  RouteEgress egress_[kMaxRules]{};
  int count_ = 0;
};

namespace RoutePolicy {
void begin();
RouteEgress egressFor(const char* host, uint16_t port = 0, bool* fellBack = nullptr);
// Binds an already-created socket to the local address of that egress.
bool bindSocket(int fd, RouteEgress egress, char* source = nullptr, size_t sourceCap = 0);
// Name of the lwIP netif implementing `egress`, for esp_tls cfg.if_name or
// SO_BINDTODEVICE. Returns false when the selected egress is not ready.
bool deviceName(RouteEgress egress, char* name, size_t cap);
bool setRule(const String& host, const String& egress, String* why);
bool clearRule(const String& host, String* why);
String statusJson();

struct ProbeResult {
  bool ok = false;
  RouteEgress used = RouteEgress::C5;
  bool fellBack = false;
  int status = 0;
  uint32_t bytes = 0;
  uint32_t ms = 0;
  char source[24]{};
  char firstLine[80]{};
  String message;
};
ProbeResult probe(const String& url, const String& want, uint32_t maxBytes = 384, bool headersOnly = true);
}  // namespace RoutePolicy
