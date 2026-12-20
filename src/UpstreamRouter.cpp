// Phase 1.6: see include/UpstreamRouter.h for why this exists.
//
// The one interesting decision here is where the route is pinned. lwIP picks a
// netif by destination address, and in this deployment both radios sit on the
// same /24, so the destination says nothing. What *does* say something is the
// source address: ip4_route_src() matches the netif that owns it. So a
// connection is bound (tcp_bind) to the uplink's own lease before tcp_connect,
// and then exactly one netif can carry it.

#include "UpstreamRouter.h"

#include "WiFi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "C5Link.h"
#include "C5Netif.h"
#include "CaptureLog.h"
#include "StorageService.h"

extern "C" {
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
}

namespace {

constexpr const char* kRuleName = "uroute";
constexpr size_t kBodyCap = 384;
constexpr uint32_t kFetchTimeoutMs = 4000;

bool readText(const char* name, String* out) {
  char buf[512];
  size_t len = 0;
  if (StorageService::instance().get(name, buf, sizeof(buf) - 1, &len) != STORAGE_OK) return false;
  buf[len] = '\0';
  *out = buf;
  return true;
}

void writeText(const char* name, const String& text) {
  StorageService::instance().put(name, text.c_str(), text.length());
}

// "http://1.2.3.4:8080/path" -> host bytes, port, and the request target. Only
// literal IPv4 is accepted: DNS here would need lwIP's resolver bound to one
// netif, which is its own piece of work.
bool parseUrl(const char* url, ip4_addr_t* dst, uint16_t* port, char* target, size_t cap,
              char* why, size_t why_cap) {
  if (url == nullptr) return false;
  const char* p = url;
  if (strncmp(p, "http://", 7) == 0) p += 7;
  const char* host = p;
  const char* slash = strchr(p, '/');
  const char* colon = strchr(p, ':');
  if (colon != nullptr && (slash == nullptr || colon < slash)) {
    char hostbuf[16] = {0};
    const size_t n = (size_t)(colon - host);
    if (n == 0 || n >= sizeof(hostbuf)) {
      if (why != nullptr) {
        snprintf(why, why_cap, n == 0 ? "地址是空的" : "只认 IPv4 字面量（%.24s 不是）", host);
      }
      return false;
    }
    memcpy(hostbuf, host, n);
    if (!ip4addr_aton(hostbuf, dst)) {
      if (why != nullptr) snprintf(why, why_cap, "只认 IPv4 字面量（%s 不是）", hostbuf);
      return false;
    }
    const long v = strtol(colon + 1, nullptr, 10);
    if (v <= 0 || v > 65535) {
      if (why != nullptr) snprintf(why, why_cap, "端口 %ld 不像端口", v);
      return false;
    }
    *port = (uint16_t)v;
    p = slash != nullptr ? slash : "/";
  } else {
    char hostbuf[16] = {0};
    const size_t n = slash != nullptr ? (size_t)(slash - host) : strlen(host);
    if (n == 0 || n >= sizeof(hostbuf)) {
      // A 19-byte hostname used to leave `why` untouched, and the caller then
      // reported `"message":""` — which reads like a network fault, not like
      // "this endpoint only dials IPv4 literals".
      if (why != nullptr) {
        snprintf(why, why_cap, n == 0 ? "地址是空的" : "只认 IPv4 字面量（%.24s 不是）", host);
      }
      return false;
    }
    memcpy(hostbuf, host, n);
    if (!ip4addr_aton(hostbuf, dst)) {
      if (why != nullptr) snprintf(why, why_cap, "只认 IPv4 字面量（%s 不是）", hostbuf);
      return false;
    }
    *port = 80;
    p = slash != nullptr ? slash : "/";
  }
  if (target != nullptr && cap > 0) {
    strncpy(target, p, cap - 1);
    target[cap - 1] = '\0';
  }
  return true;
}

}  // namespace

UpstreamRouter& UpstreamRouter::instance() {
  static UpstreamRouter router;
  return router;
}

void UpstreamRouter::begin(C5Link* link, C5Netif* netif, CaptureLog* log) {
  link_ = link;
  netif_ = netif;
  log_ = log;
  if (!loaded_) {
    loadRules();
    loaded_ = true;
  }
}

void UpstreamRouter::loadRules() {
  String text;
  if (!readText(kRuleName, &text)) return;
  int pos = 0;
  while (pos < (int)text.length() && rule_count_ < kMaxRules) {
    int nl = text.indexOf('\n', pos);
    if (nl < 0) nl = text.length();
    String line = text.substring(pos, nl);
    pos = nl + 1;
    line.trim();
    if (line.isEmpty()) continue;
    const int eq = line.indexOf('=');
    if (eq <= 0) continue;
    String host = line.substring(0, eq);
    String egress = line.substring(eq + 1);
    host.trim();
    egress.trim();
    if (host.isEmpty()) continue;
    Rule& r = rules_[rule_count_++];
    strncpy(r.host, host.c_str(), sizeof(r.host) - 1);
    r.host[sizeof(r.host) - 1] = '\0';
    r.egress = egress.equalsIgnoreCase("c5") ? Egress::C5 : Egress::Default;
    r.used = true;
  }
}

void UpstreamRouter::saveRules() const {
  String text;
  for (int i = 0; i < rule_count_; ++i) {
    if (!rules_[i].used) continue;
    text += rules_[i].host;
    text += rules_[i].egress == Egress::C5 ? "=c5\n" : "=default\n";
  }
  StorageService::instance().put(kRuleName, text.c_str(), text.length());
}

UpstreamRouter::Egress UpstreamRouter::choose(const char* host, uint16_t port) const {
  (void)port;  // port rules are the next step; host suffix is what the field needs
  if (host == nullptr || host[0] == '\0') return Egress::Default;
  const size_t hlen = strlen(host);
  for (int i = 0; i < rule_count_; ++i) {
    if (!rules_[i].used) continue;
    const char* suffix = rules_[i].host;
    const size_t slen = strlen(suffix);
    if (slen == 0 || slen > hlen) continue;
    if (strcasecmp(host + (hlen - slen), suffix) == 0) return rules_[i].egress;
  }
  return Egress::Default;
}

bool UpstreamRouter::setRule(const char* host, Egress egress, char* why, size_t why_cap) {
  if (host == nullptr || host[0] == '\0') {
    if (why != nullptr) snprintf(why, why_cap, "要带 host（域名后缀，例如 api.deepseek.com）");
    return false;
  }
  if (strlen(host) >= sizeof(Rule::host)) {
    if (why != nullptr) snprintf(why, why_cap, "host 太长（最多 %u 字节）", (unsigned)sizeof(Rule::host) - 1);
    return false;
  }
  for (int i = 0; i < rule_count_; ++i) {
    if (rules_[i].used && strcasecmp(rules_[i].host, host) == 0) {
      rules_[i].egress = egress;
      saveRules();
      return true;
    }
  }
  if (rule_count_ >= kMaxRules) {
    if (why != nullptr) snprintf(why, why_cap, "规则表满了（最多 %d 条）", kMaxRules);
    return false;
  }
  Rule& r = rules_[rule_count_++];
  strncpy(r.host, host, sizeof(r.host) - 1);
  r.host[sizeof(r.host) - 1] = '\0';
  r.egress = egress;
  r.used = true;
  saveRules();
  return true;
}

bool UpstreamRouter::clearRule(const char* host, char* why, size_t why_cap) {
  if (host == nullptr) {
    if (why != nullptr) snprintf(why, why_cap, "要带 host");
    return false;
  }
  for (int i = 0; i < rule_count_; ++i) {
    if (!rules_[i].used || strcasecmp(rules_[i].host, host) != 0) continue;
    for (int j = i + 1; j < rule_count_; ++j) rules_[j - 1] = rules_[j];
    --rule_count_;
    memset(&rules_[rule_count_], 0, sizeof(Rule));
    saveRules();
    return true;
  }
  if (why != nullptr) snprintf(why, why_cap, "没有这条规则");
  return false;
}

String UpstreamRouter::rulesJson() const {
  String out = F("{\"count\":");
  out += String(rule_count_);
  out += F(",\"items\":[");
  bool first = true;
  for (int i = 0; i < rule_count_; ++i) {
    if (!rules_[i].used) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"host\":\"");
    out += rules_[i].host;
    out += F("\",\"egress\":\"");
    out += rules_[i].egress == Egress::C5 ? "c5" : "default";
    out += F("\"}");
  }
  out += F("]}");
  return out;
}

bool UpstreamRouter::uplinkUsable(uint32_t* addr) const {
  if (link_ == nullptr || netif_ == nullptr) return false;
  if (!link_->ready() || !netif_->started()) return false;
  return netif_->uplinkAddr(addr, nullptr, nullptr);
}

bool UpstreamRouter::fetch(const char* url, Egress want, FetchResult* out, char* why, size_t why_cap) {
  return transfer(url, want, kBodyCap, true, out, why, why_cap);
}

bool UpstreamRouter::bench(const char* url, Egress want, uint32_t max_bytes, FetchResult* out, char* why,
                          size_t why_cap) {
  if (max_bytes == 0) max_bytes = 1;
  return transfer(url, want, max_bytes, false, out, why, why_cap);
}

bool UpstreamRouter::transfer(const char* url, Egress want, uint32_t max_body, bool stop_at_headers,
                              FetchResult* out, char* why, size_t why_cap) {
  if (out == nullptr) return false;
  memset(out, 0, sizeof(*out));
  snprintf(out->egress, sizeof(out->egress), "%s", want == Egress::C5 ? "c5" : "default");
  out->source[0] = '\0';

  ip4_addr_t dst;
  uint16_t port = 0;
  char target[96];
  if (!parseUrl(url, &dst, &port, target, sizeof(target), why, why_cap)) return false;

  uint32_t uplink = 0;
  Egress actual = want;
  if (want == Egress::C5 && !uplinkUsable(&uplink)) {
    // Falling back is the point of the rule table: a dead coprocessor must not
    // turn "this host goes out the C5" into "this host is unreachable".
    actual = Egress::Default;
    out->fell_back = true;
    snprintf(out->egress, sizeof(out->egress), "default");
  }

  const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) {
    if (why != nullptr) snprintf(why, why_cap, "开不了 socket（errno %d）", errno);
    return false;
  }
  struct FdGuard {
    int fd;
    ~FdGuard() { close(fd); }
  } guard{fd};

  // Where the socket actually points. Egress::Default dials the destination
  // directly; Egress::C5 dials the coprocessor's relay on 10.7.0.1, which is on
  // our own subnet and therefore always wins ip4_route() without touching
  // netif_default. See firmware/c5/main/tcp_relay.h for why forwarding packets
  // was abandoned: this lwIP has no source-address routing, so an off-subnet
  // address can only be reached by moving the default route, which is the
  // S3's own way to the LAN.
  const uint32_t started = millis();
  // Network order: the u32 holds the four octets as they sit in memory, so
  // 10.7.0.1 is 0x0100070A. The dotted spelling 0x0A070001 goes out as
  // 1.0.7.10 instead, which cost an afternoon of 'the frame never arrives'.
  const uint32_t relay_addr = 0x0100070Au;  // 10.7.0.1, network order
  const uint16_t relay_port = 1080;
  struct sockaddr_in addr {};
  addr.sin_family = AF_INET;
  if (actual == Egress::C5) {
    addr.sin_port = htons(relay_port);
    addr.sin_addr.s_addr = relay_addr;  // already network order
    snprintf(out->source, sizeof(out->source), "c5-relay");
  } else {
    addr.sin_port = htons(port);
    // ip4_addr_get_u32 already returns the address in network order: htonl()
    // here would send every packet to a byte-reversed address (only 1.1.1.1,
    // which reads the same backwards, appeared to work).
    addr.sin_addr.s_addr = ip4_addr_get_u32(&dst);
    snprintf(out->source, sizeof(out->source), "default");
  }

  // A blocking connect with a send timeout: the socket layer answers "did this
  // connect?" honestly, which both select() and getpeername() got wrong here.
  struct timeval rtv {};
  rtv.tv_sec = kFetchTimeoutMs / 1000;
  rtv.tv_usec = (kFetchTimeoutMs % 1000) * 1000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &rtv, sizeof(rtv));

  // Name the source before dialing, whichever egress this is. ESP-IDF's
  // ip4_route_src_hook() only finds a netif when the source address is already
  // ours: with an unspecified source it returns NULL and tcp_connect() bails out
  // with ERR_RTE before a single frame reaches C5Netif::output() - which is
  // exactly the "EHOSTUNREACH in 0 ms, tx_frames unchanged" this path kept
  // measuring on the default egress while the relay egress (already bound to
  // 10.7.0.2) worked.
  uint32_t bind_addr = 0;
  if (actual == Egress::C5) {
    bind_addr = relay_addr;
  } else if (netif_ != nullptr && netif_->isDefaultRoute()) {
    netif_->localAddr(&bind_addr);
  }
  if (bind_addr != 0) {
    // Port 0: the kernel picks the source port, which is what every other
    // outbound socket on this chip does.
    struct sockaddr_in local {};
    local.sin_family = AF_INET;
    local.sin_port = 0;
    local.sin_addr.s_addr = bind_addr;
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&local), sizeof(local)) != 0) {
      if (why != nullptr) snprintf(why, why_cap, "绑不上上行地址（errno %d）", errno);
      return false;
    }
  }

  const int rc = connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
  if (rc != 0) {
    const int saved = errno;
    // 2026-12-11: with the C5 as the only uplink this returned EHOSTUNREACH in
    // 0 ms while ip4_route() happily answered "c5". Print what lwIP actually
    // decided, plus what a bound socket would have used.
    const struct netif* route = ip4_route(&dst);
    const struct netif* dflt = netif_default;
    // ip4addr_ntoa() hands back one static buffer: two calls in a single
    // snprintf() means the second overwrites the first, which is how the
    // destination once read as the netif's own address.
    char dst_str[16];
    char route_str[16];
    snprintf(dst_str, sizeof(dst_str), "%s", ip4addr_ntoa(&dst));
    snprintf(route_str, sizeof(route_str), "%s",
             route != nullptr ? ip4addr_ntoa(netif_ip4_addr(route)) : "-");
    char line[192];
    snprintf(line, sizeof(line),
             "dial %s:%u errno=%d route=%s(%s) default=%s up=%d link=%d bound=%u.%u.%u.%u",
             dst_str, (unsigned)port, saved,
             route != nullptr ? route->name : "-", route_str,
             dflt != nullptr ? dflt->name : "-",
             route != nullptr ? (int)netif_is_up(route) : -1,
             route != nullptr ? (int)netif_is_link_up(route) : -1,
             (unsigned)((bind_addr >> 0) & 0xFF), (unsigned)((bind_addr >> 8) & 0xFF),
             (unsigned)((bind_addr >> 16) & 0xFF), (unsigned)((bind_addr >> 24) & 0xFF));
    Serial.printf("[fetch] %s\n", line);
    if (log_ != nullptr) log_->add(CAP_HTTP, String("fetch"), String("route"), 0, String(line), 0);
    if (why != nullptr) {
      snprintf(why, why_cap, actual == Egress::C5 ? "连不上协处理器的中继（errno %d）" : "连接失败（errno %d）", saved);
    }
    return false;
  }
  if (actual == Egress::C5) {
    // Ask the relay to dial the real destination. One text line in, one out;
    // after that the socket is a pipe and the far end sees the C5's address.
    const uint8_t* cb = reinterpret_cast<const uint8_t*>(&dst);
    char hello[64];
    const int hn = snprintf(hello, sizeof(hello), "CONNECT %u.%u.%u.%u:%u\r\n", cb[0], cb[1], cb[2],
                            cb[3], (unsigned)port);
    if (hn <= 0 || send(fd, hello, (size_t)hn, 0) != hn) {
      if (why != nullptr) snprintf(why, why_cap, "中继没接话（errno %d）", errno);
      return false;
    }
    char answer[32] = {0};
    size_t an = 0;
    while (an + 1 < sizeof(answer)) {
      const ssize_t r = recv(fd, answer + an, 1, 0);
      if (r <= 0) break;
      if (answer[an] == '\n') break;
      ++an;
    }
    if (strncmp(answer, "OK", 2) != 0) {
      if (why != nullptr) {
        snprintf(why, why_cap, "协处理器连不上 %s（%s）", target[0] ? target : url,
                 answer[0] ? answer : "没有回答");
      }
      return false;
    }
  }

  char request[224];
  const uint8_t* hb = reinterpret_cast<const uint8_t*>(&dst);
  const int n = snprintf(request, sizeof(request),
                         "GET %s HTTP/1.0\r\nHost: %u.%u.%u.%u\r\nConnection: close\r\n"
                         "User-Agent: esp32-upstream/1\r\n\r\n",
                         target, hb[0], hb[1], hb[2], hb[3]);
  if (n <= 0 || send(fd, request, (size_t)n, 0) != n) {
    if (why != nullptr) snprintf(why, why_cap, "请求没发出去（errno %d）", errno);
    return false;
  }

  // One short response is all fetch() reports: the status line and a few hundred
  // bytes are enough to prove a path works. bench() keeps going and counts.
  char head[kBodyCap + 1] = {0};
  char chunk[256];
  size_t got = 0;
  int status = 0;
  size_t head_len = 0;
  bool saw_end = false;
  while (got < max_body) {
    const size_t want_now = (max_body - got) < sizeof(chunk) ? (size_t)(max_body - got) : sizeof(chunk);
    const ssize_t r = recv(fd, chunk, want_now, 0);
    if (r <= 0) break;
    // The status line lives at the front of the stream, before any body: keep
    // the first bytes verbatim even in bench mode, where the rest is discarded.
    if (head_len < kBodyCap) {
      const size_t room = kBodyCap - head_len;
      const size_t take = (size_t)r < room ? (size_t)r : room;
      memcpy(head + head_len, chunk, take);
      head_len += take;
      head[head_len] = 0;
    }
    got += (size_t)r;
    if (stop_at_headers && !saw_end && strstr(head, "\r\n\r\n") != nullptr) {
      saw_end = true;
      break;
    }
  }
  out->ms = millis() - started;
  out->bytes = (uint32_t)got;
  if (got == 0) {
    if (why != nullptr) snprintf(why, why_cap, "%u ms 内没有回应", (unsigned)kFetchTimeoutMs);
    return false;
  }
  size_t line = 0;
  while (line < head_len && head[line] != '\r' && head[line] != '\n' &&
         line + 1 < sizeof(out->first_line)) {
    out->first_line[line] = head[line];
    ++line;
  }
  out->first_line[line] = '\0';
  const char* space = strchr(out->first_line, ' ');
  status = space != nullptr ? atoi(space + 1) : 0;
  out->status = status;
  if (out->status == 0) {
    if (why != nullptr) snprintf(why, why_cap, "回了 %u 字节，但不是 HTTP（%.24s）", (unsigned)got, out->first_line);
    return false;
  }
  return true;
}

namespace {
struct RouteProbe {
  ip4_addr_t dest;
  volatile bool done;
  char name[3];
};

void route_probe_cb(void* arg) {
  RouteProbe* probe = static_cast<RouteProbe*>(arg);
  struct netif* nif = ip4_route(&probe->dest);
  probe->name[0] = nif ? nif->name[0] : '-';
  probe->name[1] = nif ? nif->name[1] : '-';
  probe->name[2] = '\0';
  probe->done = true;
}
}  // namespace

String UpstreamRouter::routeProbe(uint32_t dest_be) const {
  RouteProbe probe{};
  ip4_addr_set_u32(&probe.dest, dest_be);
  probe.done = false;
  if (tcpip_callback_with_block(route_probe_cb, &probe, 1) != ERR_OK || !probe.done) return String();
  if (probe.name[0] == '-') return String();
  return String(probe.name);
}

String UpstreamRouter::statusJson() const {
  uint32_t addr = 0;
  const bool usable = uplinkUsable(&addr);
  String out = F("{\"ok\":true,\"uplink\":{\"usable\":");
  out += usable ? "true" : "false";
  out += F(",\"addr\":\"");
  if (addr != 0) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&addr);
    out += String(b[0]) + "." + String(b[1]) + "." + String(b[2]) + "." + String(b[3]);
  }
  out += F("\"},\"rules\":");
  String rules = rulesJson();
  out += rules;
  // Which netif a packet would leave by is the whole question this phase asks,
  // so the table is part of the answer. `gw` matters more than it looks: lwIP
  // treats a non-broadcast netif whose gateway equals the destination as a
  // route, and netif_default catches everything else.
  out += F(",\"netifs\":[");
  bool first = true;
  struct netif* nif = nullptr;
  for (nif = netif_list; nif != nullptr; nif = nif->next) {
    if (!first) out += ',';
    first = false;
    const ip4_addr_t* a = netif_ip4_addr(nif);
    const ip4_addr_t* m = netif_ip4_netmask(nif);
    const ip4_addr_t* g = netif_ip4_gw(nif);
    char name[3] = {static_cast<char>(nif->name[0]), static_cast<char>(nif->name[1]), 0};
    out += F("{\"name\":\"");
    out += name;
    out += F("\",\"ip\":\"");
    out += ip4addr_ntoa(a);
    out += F("\",\"mask\":\"");
    out += ip4addr_ntoa(m);
    out += F("\",\"gw\":\"");
    out += ip4addr_ntoa(g);
    out += F("\",\"up\":");
    out += netif_is_up(nif) ? "true" : "false";
    out += F(",\"link\":");
    out += netif_is_link_up(nif) ? "true" : "false";
    out += F(",\"default\":");
    out += (nif == netif_default) ? "true" : "false";
    out += '}';
  }
  out += F("]}");
  return out;
}
