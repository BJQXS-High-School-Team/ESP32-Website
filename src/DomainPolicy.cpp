#include "DomainPolicy.h"

#include <cstring>
#include <cctype>

#ifdef ESP_PLATFORM
#include <esp_attr.h>
#include "nvs.h"
#include <mutex>
#endif

namespace DomainPolicy {
namespace {

bool normalize(const char* input, char* out, size_t cap) {
  if (input == nullptr || out == nullptr || cap < 2) return false;
  while (*input == ' ' || *input == '\t') ++input;
  size_t len = strlen(input);
  while (len > 0 && (input[len - 1] == ' ' || input[len - 1] == '\t' || input[len - 1] == '\r')) --len;
  if (len >= 2 && input[0] == '*' && input[1] == '.') { input += 2; len -= 2; }
  while (len > 0 && input[0] == '.') { ++input; --len; }
  while (len > 0 && input[len - 1] == '.') --len;
  if (len == 0 || len >= cap || len >= DomainRules::kNameMax) return false;
  bool labelStart = true;
  size_t labelLen = 0;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c == '.') {
      if (labelStart || labelLen > 63 || input[i - 1] == '-') return false;
      labelStart = true;
      labelLen = 0;
      out[i] = '.';
      continue;
    }
    if (!(std::isalnum(c) || c == '-' || c == '_')) return false;
    if (labelStart && c == '-') return false;
    out[i] = static_cast<char>(std::tolower(c));
    labelStart = false;
    ++labelLen;
  }
  if (labelStart || labelLen > 63 || input[len - 1] == '-') return false;
  out[len] = '\0';
  // A bare IPv4 literal is not a domain.  The whitelist is deliberately
  // name-based so it cannot be widened accidentally by a numeric address.
  bool digitsDots = true;
  for (size_t i = 0; i < len; ++i) if (!(std::isdigit(static_cast<unsigned char>(out[i])) || out[i] == '.')) { digitsDots = false; break; }
  return !digitsDots;
}

bool allowedRules(const DomainRules& rules, const char* host) {
  char normalized[DomainRules::kNameMax];
  if (!normalize(host, normalized, sizeof(normalized))) return false;
  const size_t hlen = strlen(normalized);
  for (size_t i = 0; i < rules.count(); ++i) {
    const char* rule = rules.at(i);
    const size_t rlen = strlen(rule);
    if (hlen == rlen && memcmp(normalized, rule, rlen) == 0) return true;
    if (hlen > rlen && normalized[hlen - rlen - 1] == '.' &&
        memcmp(normalized + hlen - rlen, rule, rlen) == 0) return true;
  }
  return false;
}

}  // namespace

void DomainRules::clear() {
  count_ = 0;
  memset(names_, 0, sizeof(names_));
}

bool DomainRules::add(const char* input) {
  char normalized[kNameMax];
  if (!normalize(input, normalized, sizeof(normalized))) return false;
  for (size_t i = 0; i < count_; ++i) {
    if (strcmp(names_[i], normalized) == 0) return true;
  }
  if (count_ >= kMaxDomains) return false;
  memcpy(names_[count_], normalized, strlen(normalized) + 1);
  ++count_;
  return true;
}

bool DomainRules::remove(const char* input) {
  char normalized[kNameMax];
  if (!normalize(input, normalized, sizeof(normalized))) return false;
  for (size_t i = 0; i < count_; ++i) {
    if (strcmp(names_[i], normalized) == 0) {
      for (size_t j = i; j + 1 < count_; ++j) memcpy(names_[j], names_[j + 1], kNameMax);
      --count_;
      memset(names_[count_], 0, kNameMax);
      return true;
    }
  }
  return false;
}

bool DomainRules::allows(const char* host) const { return allowedRules(*this, host); }

String DomainRules::serialize() const {
  String out;
  for (size_t i = 0; i < count_; ++i) {
    out += names_[i];
    out += '\n';
  }
  return out;
}

bool DomainRules::load(const String& text) {
  clear();
  size_t start = 0;
  while (start <= text.length()) {
    int end = text.indexOf('\n', start);
    if (end < 0) end = static_cast<int>(text.length());
    String line = text.substring(start, end);
    line.trim();
    if (!line.isEmpty() && !add(line.c_str())) return false;
    if (end >= static_cast<int>(text.length())) break;
    start = static_cast<size_t>(end) + 1;
  }
  return true;
}

#ifdef ESP_PLATFORM
namespace {
std::mutex gMutex;
EXT_RAM_BSS_ATTR DomainRules gRules;
bool gEnabled = false;
constexpr const char* kNamespace = "capture_policy";

bool persist(bool enabled, const DomainRules& rules) {
  nvs_handle_t h = 0;
  if (nvs_open(kNamespace, NVS_READWRITE, &h) != ESP_OK) return false;
  bool ok = nvs_set_u8(h, "en", enabled ? 1 : 0) == ESP_OK;
  const String text = rules.serialize();
  if (ok) ok = nvs_set_str(h, "domains", text.c_str()) == ESP_OK;
  if (ok) ok = nvs_commit(h) == ESP_OK;
  nvs_close(h);
  return ok;
}

bool saveWith(bool enabled, const DomainRules& candidate) {
  if (!persist(enabled, candidate)) return false;
  gEnabled = enabled;
  gRules = candidate;
  return true;
}

String jsonEscape(const String& in) {
  String out;
  for (size_t i = 0; i < in.length(); ++i) {
    const char c = in[i];
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (static_cast<unsigned char>(c) >= 0x20) out += c;
  }
  return out;
}
}  // namespace

void begin() {
  std::lock_guard<std::mutex> lock(gMutex);
  gRules.clear();
  gEnabled = false;
  nvs_handle_t h = 0;
  if (nvs_open(kNamespace, NVS_READONLY, &h) != ESP_OK) return;
  uint8_t en = 0;
  if (nvs_get_u8(h, "en", &en) == ESP_OK) gEnabled = en != 0;
  size_t len = 0;
  if (nvs_get_str(h, "domains", nullptr, &len) == ESP_OK && len > 1 && len < 4096) {
    char* buf = static_cast<char*>(malloc(len));
    if (buf != nullptr) {
      if (nvs_get_str(h, "domains", buf, &len) == ESP_OK && !gRules.load(String(buf))) gRules.clear();
      free(buf);
    }
  }
  nvs_close(h);
}

bool enabled() {
  std::lock_guard<std::mutex> lock(gMutex);
  return gEnabled;
}

bool setEnabled(bool on) {
  std::lock_guard<std::mutex> lock(gMutex);
  DomainRules copy = gRules;
  return saveWith(on, copy);
}

bool add(const String& domain) {
  std::lock_guard<std::mutex> lock(gMutex);
  DomainRules copy = gRules;
  if (!copy.add(domain.c_str())) return false;
  return saveWith(gEnabled, copy);
}

bool remove(const String& domain) {
  std::lock_guard<std::mutex> lock(gMutex);
  DomainRules copy = gRules;
  if (!copy.remove(domain.c_str())) return false;
  return saveWith(gEnabled, copy);
}

bool clear() {
  std::lock_guard<std::mutex> lock(gMutex);
  DomainRules copy;
  copy.clear();
  return saveWith(gEnabled, copy);
}

bool allowed(const String& host) {
  std::lock_guard<std::mutex> lock(gMutex);
  return gRules.allows(host.c_str());
}

String statusJson() {
  std::lock_guard<std::mutex> lock(gMutex);
  String out = "{\"enabled\":";
  out += gEnabled ? "true" : "false";
  out += ",\"mode\":\"domain\",\"max\":";
  out += String(static_cast<unsigned>(DomainRules::kMaxDomains));
  out += ",\"count\":";
  out += String(static_cast<unsigned>(gRules.count()));
  out += ",\"domains\":[";
  for (size_t i = 0; i < gRules.count(); ++i) {
    if (i) out += ',';
    out += '"';
    out += jsonEscape(String(gRules.at(i)));
    out += '"';
  }
  out += "],\"behavior\":\"enabled: A queries -> portal, allowlisted SNI is relayed unchanged, others close\"}";
  return out;
}
#endif

}  // namespace DomainPolicy
