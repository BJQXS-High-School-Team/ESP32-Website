#pragma once

#include "NativeText.h"

namespace DomainPolicy {

// A small, allocation-free suffix matcher.  A configured name covers itself
// and its subdomains (example.com also covers static.example.com).
class DomainRules {
 public:
  static constexpr size_t kMaxDomains = 32;
  static constexpr size_t kNameMax = 96;

  void clear();
  bool add(const char* input);
  bool remove(const char* input);
  bool allows(const char* host) const;
  size_t count() const { return count_; }
  const char* at(size_t i) const { return i < count_ ? names_[i] : ""; }
  String serialize() const;
  bool load(const String& text);

 private:
  char names_[kMaxDomains][kNameMax] = {};
  size_t count_ = 0;
};

#ifdef ESP_PLATFORM
void begin();
bool enabled();
bool setEnabled(bool on);
bool add(const String& domain);
bool remove(const String& domain);
bool clear();
bool allowed(const String& host);
String statusJson();
#endif

}  // namespace DomainPolicy
