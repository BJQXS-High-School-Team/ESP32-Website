#ifdef ESP_PLATFORM
#include <esp_attr.h>
#else
#define EXT_RAM_BSS_ATTR
#endif
#include "GatewayCookies.h"

#include <mutex>
#include <cstdlib>
#include <cstring>
#include "esp_timer.h"

namespace GatewayCookies {
namespace {

constexpr size_t kMaxCookies = 48;
constexpr size_t kMaxValue = 768;
constexpr size_t kMaxDomain = 96;
constexpr size_t kMaxPath = 96;
constexpr size_t kMaxName = 40;

struct Entry {
  bool used = false;
  String client;
  char domain[kMaxDomain] = {};
  char path[kMaxPath] = {};
  char name[kMaxName] = {};
  String value;
  bool hostOnly = true;
  bool secure = false;
  uint64_t expiresAt = 0;
  uint64_t lastUsed = 0;
};

EXT_RAM_BSS_ATTR Entry gEntries[kMaxCookies];
std::mutex gMutex;
uint64_t gClock = 0;

uint64_t nowMs() {
  return static_cast<uint64_t>(esp_timer_get_time() / 1000);
}

String trimCopy(String s) {
  s.trim();
  return s;
}

bool validToken(const String& s, bool cookieName) {
  if (s.isEmpty()) return false;
  for (size_t i = 0; i < s.length(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c <= 0x20 || c >= 0x7f || c == ';' || c == ',' || c == '"' || c == '\\') return false;
    if (cookieName && (c == '=' || c == '\t')) return false;
  }
  return true;
}

String defaultPath(const String& requestPath) {
  const int q = requestPath.indexOf('?');
  const String p = q >= 0 ? requestPath.substring(0, q) : requestPath;
  const int slash = p.lastIndexOf('/');
  return slash > 0 ? p.substring(0, slash) : String("/");
}

String lowerCopy(String s) {
  s.toLowerCase();
  return s;
}

bool domainMatches(const Entry& e, const String& hostLower) {
  const String d(e.domain);
  if (hostLower == d) return true;
  if (e.hostOnly || hostLower.length() <= d.length()) return false;
  return hostLower.endsWith(String(".") + d);
}

bool pathMatches(const char* stored, const String& requestPath) {
  const String p(stored);
  if (requestPath.startsWith(p)) {
    if (p.endsWith("/") || requestPath.length() == p.length() || requestPath[p.length()] == '/') return true;
  }
  return false;
}

void expireLocked(uint64_t now) {
  for (Entry& e : gEntries) {
    if (e.used && e.expiresAt != 0 && e.expiresAt <= now) e = Entry{};
  }
}

}  // namespace

void store(const String& client, const String& host, const String& requestPath,
           bool secure, const String& setCookie) {
  const int semi = setCookie.indexOf(';');
  const String pair = trimCopy(semi >= 0 ? setCookie.substring(0, semi) : setCookie);
  const int eq = pair.indexOf('=');
  if (eq <= 0) return;
  const String name = trimCopy(pair.substring(0, eq));
  const String value = trimCopy(pair.substring(eq + 1));
  if (!validToken(name, true) || value.length() > kMaxValue) return;
  const String hostLower = lowerCopy(host);

  String domain = hostLower;
  String path = defaultPath(requestPath);
  bool hostOnly = true;
  bool isSecure = secure;
  bool remove = false;
  uint64_t expiresAt = 0;

  int pos = semi;
  while (pos >= 0 && static_cast<size_t>(pos + 1) < setCookie.length()) {
    const int next = setCookie.indexOf(';', static_cast<size_t>(pos + 1));
    const String attr = trimCopy(setCookie.substring(pos + 1, next >= 0 ? next : setCookie.length()));
    pos = next;
    const int aeq = attr.indexOf('=');
    String key = lowerCopy(trimCopy(aeq >= 0 ? attr.substring(0, aeq) : attr));
    String val = aeq >= 0 ? trimCopy(attr.substring(aeq + 1)) : String();
    if (key == "domain" && !val.isEmpty()) {
      val.toLowerCase();
      if (val.startsWith(".")) val = val.substring(1);
      // Domain must be the request host or a parent with at least two labels.
      if (val.indexOf('.') <= 0 || val.length() >= kMaxDomain ||
          !(hostLower == val || hostLower.endsWith(String(".") + val))) {
        return;
      }
      domain = val;
      hostOnly = false;
    } else if (key == "path" && val.startsWith("/") && val.length() < kMaxPath) {
      path = val;
    } else if (key == "secure") {
      isSecure = true;
    } else if (key == "max-age") {
      const long seconds = strtol(val.c_str(), nullptr, 10);
      if (seconds <= 0) remove = true;
      else {
        const uint64_t capped = seconds > 2592000L ? 2592000ULL : static_cast<uint64_t>(seconds);
        expiresAt = nowMs() + capped * 1000ULL;
      }
    }
    // Expires is intentionally not trusted without a valid wall clock.  Session
    // cookies live until reboot; Max-Age gives a deterministic expiry.
  }

  std::lock_guard<std::mutex> lock(gMutex);
  const uint64_t now = nowMs();
  expireLocked(now);
  Entry* slot = nullptr;
  for (Entry& e : gEntries) {
    if (!e.used) continue;
    if (e.client == client && e.domain == domain && e.path == path && e.name == name) {
      if (remove) { e = Entry{}; return; }
      slot = &e;
      break;
    }
  }
  if (remove) return;
  if (slot == nullptr) {
    for (Entry& e : gEntries) if (!e.used) { slot = &e; break; }
  }
  if (slot == nullptr) {
    slot = &gEntries[0];
    for (Entry& e : gEntries) if (e.lastUsed < slot->lastUsed) slot = &e;
  }
  *slot = Entry{};
  slot->used = true;
  slot->client = client;
  strncpy(slot->domain, domain.c_str(), kMaxDomain - 1);
  strncpy(slot->path, path.c_str(), kMaxPath - 1);
  strncpy(slot->name, name.c_str(), kMaxName - 1);
  slot->value = value;
  slot->hostOnly = hostOnly;
  slot->secure = isSecure;
  slot->expiresAt = expiresAt;
  slot->lastUsed = ++gClock;
}

String requestHeader(const String& client, const String& host, const String& requestPath,
                     bool secure) {
  std::lock_guard<std::mutex> lock(gMutex);
  const uint64_t now = nowMs();
  expireLocked(now);
  const String hostLower = lowerCopy(host);
  // RFC cookie path matching applies to the URL pathname, never to its query
  // or fragment. url.path also feeds the HTTP request line and may contain ?.
  String cookiePath = requestPath;
  const int query = cookiePath.indexOf('?');
  if (query >= 0) cookiePath = cookiePath.substring(0, query);
  const int hash = cookiePath.indexOf('#');
  if (hash >= 0) cookiePath = cookiePath.substring(0, hash);
  String header;
  for (Entry& e : gEntries) {
    if (!e.used || e.client != client || (e.secure && !secure)) continue;
    if (!domainMatches(e, hostLower) || !pathMatches(e.path, cookiePath)) continue;
    if (header.isEmpty()) header = "Cookie: ";
    else header += "; ";
    header += e.name;
    header += '=';
    header += e.value;
    e.lastUsed = ++gClock;
  }
  if (!header.isEmpty()) header += "\r\n";
  return header;
}

void clear() {
  std::lock_guard<std::mutex> lock(gMutex);
  for (Entry& e : gEntries) e = Entry{};
}

}  // namespace GatewayCookies
