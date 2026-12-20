#include "RoutePolicy.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

namespace {
void copyHost(char* dst, size_t cap, const char* src) {
  if (dst == nullptr || cap == 0) return;
  size_t n = 0;
  if (src != nullptr) while (src[n] != '\0' && n + 1 < cap) ++n;
  if (src != nullptr && n != 0) memcpy(dst, src, n);
  dst[n] = '\0';
}
}

bool routeEgressFromName(const String& name, RouteEgress* out) {
  if (out == nullptr) return false;
  if (name.equalsIgnoreCase("c5")) { *out = RouteEgress::C5; return true; }
  if (name.equalsIgnoreCase("default") || name.equalsIgnoreCase("sta") ||
      name.equalsIgnoreCase("s3")) { *out = RouteEgress::STA; return true; }
  return false;
}

RouteEgress RouteTable::choose(const char* host, uint16_t) const {
  // The primary egress is C5. An explicit "default" rule selects the S3 STA;
  // without the companion uplink this is also the old router's fallback shape.
  if (host == nullptr || *host == '\0') return RouteEgress::C5;
  const size_t hlen = strlen(host);
  int best = -1;
  size_t bestLen = 0;
  for (int i = 0; i < count_; ++i) {
    const size_t n = strlen(rules_[i]);
    if (n == 0 || n > hlen || n <= bestLen) continue;
    // A rule is a host suffix. Requiring a label boundary avoids matching
    // "evil-example.com" with "example.com".
    if (strcasecmp(host + (hlen - n), rules_[i]) != 0) continue;
    if (n != hlen && host[hlen - n - 1] != '.') continue;
    best = i;
    bestLen = n;
  }
  return best >= 0 ? egress_[best] : RouteEgress::C5;
}

bool RouteTable::set(const char* host, RouteEgress egress, String* why) {
  if (host == nullptr) { if (why) *why = "host 不能为空"; return false; }
  String h(host);
  h.trim();
  h.toLowerCase();
  if (!h.isEmpty() && h[0] == '.') h = h.substring(1);
  while (h.endsWith(".")) h = h.substring(0, h.length() - 1);
  if (h.isEmpty() || h.length() >= kHostMax || h.indexOf("://") >= 0 || h.indexOf('/') >= 0 ||
      h.indexOf(' ') >= 0 || h.indexOf('=') >= 0 || h.indexOf('\r') >= 0 || h.indexOf('\n') >= 0) {
    if (why) *why = "host 必须是域名后缀（最多 47 字节，不带协议、路径或空白）";
    return false;
  }
  for (const char* p = h.c_str(); *p; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (!(isalnum(c) || c == '.' || c == '-' || c == '_')) {
      if (why) *why = "host 含不允许的字符";
      return false;
    }
  }
  // STORED for existing, otherwise append; an update may move no slots.
  for (int i = 0; i < count_; ++i) {
    if (strcasecmp(rules_[i], h.c_str()) == 0) {
      egress_[i] = egress;
      return true;
    }
  }
  if (count_ >= kMaxRules) { if (why) *why = "规则表已满（最多 8 条）"; return false; }
  copyHost(rules_[count_], kHostMax, h.c_str());
  egress_[count_++] = egress;
  return true;
}

bool RouteTable::clear(const char* host, String* why) {
  if (host == nullptr) { if (why) *why = "host 不能为空"; return false; }
  String h(host);
  h.trim();
  h.toLowerCase();
  if (!h.isEmpty() && h[0] == '.') h = h.substring(1);
  while (h.endsWith(".")) h = h.substring(0, h.length() - 1);
  if (h.isEmpty()) { if (why) *why = "host 不能为空"; return false; }
  for (int i = 0; i < count_; ++i) {
    if (strcasecmp(rules_[i], h.c_str()) != 0) continue;
    for (int j = i + 1; j < count_; ++j) {
      copyHost(rules_[j - 1], kHostMax, rules_[j]);
      egress_[j - 1] = egress_[j];
    }
    --count_;
    memset(rules_[count_], 0, kHostMax);
    return true;
  }
  if (why) *why = "没有这条规则";
  return false;
}

String RouteTable::serialize() const {
  String out;
  for (int i = 0; i < count_; ++i) {
    out += rules_[i];
    out += '=';
    out += routeEgressName(egress_[i]);
    out += '\n';
  }
  return out;
}

int RouteTable::load(const String& text) {
  count_ = 0;
  int pos = 0;
  while (pos < static_cast<int>(text.length()) && count_ < kMaxRules) {
    int nl = text.indexOf('\n', pos);
    if (nl < 0) nl = static_cast<int>(text.length());
    String line = text.substring(pos, nl);
    pos = nl + 1;
    line.trim();
    if (line.isEmpty()) continue;
    const int eq = line.indexOf('=');
    if (eq <= 0) continue;
    String host = line.substring(0, eq);
    String name = line.substring(eq + 1);
    RouteEgress egress;
    if (!routeEgressFromName(name, &egress)) continue;
    set(host.c_str(), egress, nullptr);
  }
  return count_;
}

#ifdef ESP_PLATFORM
#include "nvs.h"
#include "sta_egress.h"
#include "native_io.h"
#include "C5Netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include <fcntl.h>
#include <errno.h>
#include <sys/select.h>

namespace {
constexpr const char* kNamespace = "capture_route";
constexpr const char* kKey = "rules";
RouteTable gTable;
bool gLoaded = false;
SemaphoreHandle_t gLock = nullptr;
struct Guard { Guard() { if (gLock) xSemaphoreTake(gLock, portMAX_DELAY); } ~Guard() { if (gLock) xSemaphoreGive(gLock); } };
}

namespace RoutePolicy {
void begin() {
  if (!gLock) gLock = xSemaphoreCreateMutex();
  Guard guard;
  if (gLoaded) return;
  gLoaded = true;
  nvs_handle_t nv;
  if (nvs_open(kNamespace, NVS_READONLY, &nv) != ESP_OK) return;
  size_t size = 0;
  if (nvs_get_str(nv, kKey, nullptr, &size) == ESP_OK && size > 1 && size <= 1024) {
    String text;
    text.resize(size);
    if (nvs_get_str(nv, kKey, text.data(), &size) == ESP_OK) gTable.load(text);
  }
  nvs_close(nv);
}

static bool persist() {
  nvs_handle_t nv;
  if (nvs_open(kNamespace, NVS_READWRITE, &nv) != ESP_OK) return false;
  const String text = gTable.serialize();
  esp_err_t rc = text.isEmpty() ? nvs_erase_key(nv, kKey) : nvs_set_str(nv, kKey, text.c_str());
  if (rc == ESP_ERR_NVS_NOT_FOUND) rc = ESP_OK;
  if (rc == ESP_OK) rc = nvs_commit(nv);
  nvs_close(nv);
  return rc == ESP_OK;
}

RouteEgress egressFor(const char* host, uint16_t port, bool* fellBack) {
  if (fellBack) *fellBack = false;
  if (!gLock) begin();
  RouteEgress want;
  { Guard guard; want = gTable.choose(host, port); }
  if (want == RouteEgress::STA && !staEgressReady(nullptr)) {
    if (fellBack) *fellBack = true;
    return RouteEgress::C5;
  }
  return want;
}

bool bindSocket(int fd, RouteEgress egress, char* source, size_t sourceCap) {
  if (source && sourceCap) source[0] = 0;
  uint32_t be = 0;
  if (egress == RouteEgress::C5) {
    if (!c5netifInstance().localAddr(&be) || be == 0) return false;
    // Pin the socket to the C5 netif as well as its source address.
    struct ifreq ifr{};
    if (!deviceName(egress, ifr.ifr_name, sizeof ifr.ifr_name)) return false;
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof ifr) != 0) return false;
  } else {
    if (!staEgressReady(&be) || be == 0) return false;
    // A source address alone can still lose to the default route. Pin the
    // socket to the STA netif so a "default" rule really uses the S3 radio.
    if (!staEgressBindSocket(fd)) return false;
  }
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_port = 0;
  local.sin_addr.s_addr = be;  // already network order
  if (bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof local) != 0) return false;
  if (source && sourceCap) {
    char buf[INET_ADDRSTRLEN]{};
    if (inet_ntop(AF_INET, &local.sin_addr, buf, sizeof buf)) copyHost(source, sourceCap, buf);
  }
  return true;
}

bool deviceName(RouteEgress egress, char* name, size_t cap) {
  if (!name || cap < 3) return false;
  if (egress == RouteEgress::C5) {
    if (!c5netifInstance().started()) return false;
    name[0] = 'c'; name[1] = '5'; name[2] = '\0';
    return true;
  }
  return staEgressDeviceName(name, cap);
}

bool setRule(const String& host, const String& egress, String* why) {
  RouteEgress e;
  if (!routeEgressFromName(egress, &e)) { if (why) *why = "egress 只能是 c5 或 default"; return false; }
  if (!gLock) begin();
  Guard guard;
  const RouteTable old = gTable;
  if (!gTable.set(host.c_str(), e, why)) return false;
  if (!persist()) { gTable = old; if (why) *why = "写入 NVS 失败，规则未生效"; return false; }
  return true;
}

bool clearRule(const String& host, String* why) {
  if (!gLock) begin();
  Guard guard;
  const RouteTable old = gTable;
  if (!gTable.clear(host.c_str(), why)) return false;
  if (!persist()) { gTable = old; if (why) *why = "写入 NVS 失败，规则未删除"; return false; }
  return true;
}

String statusJson() {
  if (!gLock) begin();
  RouteTable copy;
  { Guard guard; copy = gTable; }
  String out = F("{\"default\":\"c5\",\"egress\":[{\"id\":\"c5\",\"primary\":true,\"ready\":");
  out += deviceNet.uplinkUp() ? "true" : "false";
  out += F("},{\"id\":\"default\",\"primary\":false,\"ready\":");
  out += staEgressReady(nullptr) ? "true" : "false";
  out += F("}],\"rules\":");
  out += copy.count();
  out += F(",\"items\":[");
  for (int i = 0; i < copy.count(); ++i) {
    if (i) out += ',';
    out += F("{\"host\":\"");
    out += copy.hostAt(i);
    out += F("\",\"egress\":\"");
    out += routeEgressName(copy.egressAt(i));
    out += F("\"}");
  }
  out += "],\"sta\":";
  out += staEgressJson();
  out += "}";
  return out;
}

ProbeResult probe(const String& url, const String& want, uint32_t maxBytes, bool headersOnly) {
  ProbeResult out;
  if (maxBytes > 4096) maxBytes = 4096;
  String u = url;
  u.trim();
  if (!u.startsWith("http://")) { out.message = "只支持 http://IPv4[:port]/path 的诊断探测"; return out; }
  String rest = u.substring(7);
  int slash = rest.indexOf('/');
  String authority = slash < 0 ? rest : rest.substring(0, slash);
  String path = slash < 0 ? String("/") : rest.substring(slash);
  int colon = authority.indexOf(':');
  String host = colon < 0 ? authority : authority.substring(0, colon);
  int port = colon < 0 ? 80 : authority.substring(colon + 1).toInt();
  if (port <= 0 || port > 65535) { out.message = "端口无效"; return out; }
  // Only literal IPv4: getaddrinfo would pick a route before the source bind,
  // which makes the measurement ambiguous on this dual-egress board.
  in_addr addr{};
  if (inet_aton(host.c_str(), &addr) == 0) { out.message = "目标只接受 IPv4 字面量"; return out; }
  RouteEgress chosen;
  if (want.equalsIgnoreCase("auto")) chosen = egressFor(host.c_str(), static_cast<uint16_t>(port));
  else if (!routeEgressFromName(want, &chosen)) { out.message = "egress 只能是 auto、c5 或 default"; return out; }
  if (chosen == RouteEgress::STA && !staEgressReady(nullptr)) { out.fellBack = true; chosen = RouteEgress::C5; }
  int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) { out.message = "socket 分配失败"; return out; }
  if (!bindSocket(fd, chosen, out.source, sizeof out.source)) { close(fd); out.message = "所选出口没有可用源地址"; return out; }
  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  sockaddr_in remote{};
  remote.sin_family = AF_INET;
  remote.sin_port = htons(static_cast<uint16_t>(port));
  remote.sin_addr = addr;
  const uint32_t started = millis();
  int rc = connect(fd, reinterpret_cast<sockaddr*>(&remote), sizeof remote);
  auto wait = [&](bool write) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    timeval tv{4, 0};
    return select(fd + 1, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv) > 0;
  };
  if (rc < 0 && errno == EINPROGRESS && wait(true)) {
    int err = 0; socklen_t len = sizeof err;
    getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
    rc = err ? -1 : 0;
  }
  if (rc != 0) { close(fd); out.message = "连接失败"; return out; }
  out.used = chosen;
  String request = "GET " + path + " HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
  send(fd, request.c_str(), request.length(), 0);
  String got;
  const uint32_t deadline = millis() + 4000;
  char buf[512];
  while (millis() < deadline && got.length() < maxBytes + 96) {
    if (!wait(false)) break;
    int n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0) break;
    got.concat(buf, n);
    const int cut = got.indexOf("\r\n");
    if (headersOnly && cut >= 0) break;
    if (got.indexOf("\r\n\r\n") >= 0 && !headersOnly && got.length() >= static_cast<int>(maxBytes)) break;
  }
  close(fd);
  out.ms = millis() - started;
  const int lineEnd = got.indexOf("\r\n");
  String line = lineEnd >= 0 ? got.substring(0, lineEnd) : got;
  if (!line.startsWith("HTTP/")) { out.message = "上游回的不是 HTTP"; return out; }
  copyHost(out.firstLine, sizeof out.firstLine, line.c_str());
  int sp = line.indexOf(' ');
  out.status = sp > 0 ? line.substring(sp + 1).toInt() : 0;
  int bodyAt = got.indexOf("\r\n\r\n");
  out.bytes = bodyAt >= 0 ? static_cast<uint32_t>(got.length() - bodyAt - 4) : 0;
  out.ok = out.status > 0;
  out.message = out.ok ? "OK" : "状态行无效";
  return out;
}
}  // namespace RoutePolicy
#endif  // ESP_PLATFORM
