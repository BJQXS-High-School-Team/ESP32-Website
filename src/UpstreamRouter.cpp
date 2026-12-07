// Phase 1.6: see include/UpstreamRouter.h for why this exists.
//
// The one interesting decision here is where the route is pinned. lwIP picks a
// netif by destination address, and in this deployment both radios sit on the
// same /24, so the destination says nothing. What *does* say something is the
// source address: ip4_route_src() matches the netif that owns it. So a
// connection is bound (tcp_bind) to the uplink's own lease before tcp_connect,
// and then exactly one netif can carry it.

#include "UpstreamRouter.h"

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
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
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

// The raw-API callbacks run on the tcpip thread and have no context argument
// beyond what tcp_arg() remembers, so the job lives at file scope and only one
// fetch may be in flight. That is enough for a diagnostic endpoint and keeps a
// timed-out fetch from leaving a dangling stack pointer behind.
struct Job {
  bool active = false;
  struct tcp_pcb* pcb = nullptr;
  ip4_addr_t dst{};
  uint16_t port = 0;
  bool connected = false;
  bool closed = false;
  bool want_uplink = false;
  size_t bytes = 0;
  size_t header_end = 0;   // 0 until the blank line is seen
  char target[96] = "/";
  char first_line[64] = {0};
  char text[kBodyCap + 1] = {0};
  int err = 0;
};

Job gJob;
SemaphoreHandle_t gLock = nullptr;
// One handle for the life of the program. Deleting it per fetch was the bug:
// a callback on the tcpip thread can give it at the very moment the fetching
// task deletes it, and then the heap owns a semaphore that is still in use.
SemaphoreHandle_t gDone = nullptr;

void captureLine(Job& job, const char* data, size_t len) {
  if (job.header_end != 0 || job.first_line[0] != '\0') return;
  size_t i = 0;
  size_t out = 0;
  while (i < len && out + 1 < sizeof(job.first_line)) {
    const char c = data[i++];
    if (c == '\r' || c == '\n') break;
    job.first_line[out++] = c;
  }
  job.first_line[out] = '\0';
}

void finish(Job& job) {
  job.closed = true;
  if (gDone != nullptr) xSemaphoreGive(gDone);
}

void closeNow(struct tcp_pcb* pcb, Job& job) {
  if (pcb == nullptr) return;
  tcp_arg(pcb, nullptr);
  tcp_recv(pcb, nullptr);
  tcp_err(pcb, nullptr);
  tcp_sent(pcb, nullptr);
  const err_t err = tcp_close(pcb);
  if (err != ERR_OK) {
    // tcp_close refuses while unacked data is queued; abort is the documented
    // answer, and this connection has already done its job.
    tcp_abort(pcb);
  }
  job.pcb = nullptr;
  finish(job);
}

err_t onRecv(void* arg, struct tcp_pcb* pcb, struct pbuf* p, err_t err) {
  auto* job = static_cast<Job*>(arg);
  if (job == nullptr) {
    if (p != nullptr) {
      tcp_recved(pcb, p->tot_len);
      pbuf_free(p);
    }
    return ERR_OK;
  }
  if (err != ERR_OK || p == nullptr) {
    if (p != nullptr) pbuf_free(p);
    closeNow(pcb, *job);
    return ERR_OK;
  }

  const size_t room = kBodyCap > job->bytes ? kBodyCap - job->bytes : 0;
  const size_t take = p->tot_len < room ? p->tot_len : room;
  size_t copied = 0;
  for (struct pbuf* q = p; q != nullptr && copied < take; q = q->next) {
    const size_t n = q->len < (take - copied) ? q->len : (take - copied);
    memcpy(job->text + job->bytes, q->payload, n);
    copied += n;
    job->bytes += n;
  }
  job->text[job->bytes] = '\0';
  captureLine(*job, job->text, job->bytes);
  if (job->header_end == 0) {
    const char* blank = strstr(job->text, "\r\n\r\n");
    if (blank != nullptr) job->header_end = (size_t)(blank - job->text) + 4;
  }
  tcp_recved(pcb, p->tot_len);
  pbuf_free(p);

  // One response is all this needs; stop as soon as the first chunk lands.
  closeNow(pcb, *job);
  return ERR_OK;
}

err_t onSent(void* arg, struct tcp_pcb* pcb, uint16_t len) {
  (void)arg;
  (void)pcb;
  (void)len;
  return ERR_OK;
}

void onError(void* arg, err_t err) {
  auto* job = static_cast<Job*>(arg);
  if (job == nullptr) return;
  // lwIP has already freed the pcb; touching it here would be a use-after-free.
  job->pcb = nullptr;
  job->err = (int)err;
  finish(*job);
}

err_t onConnected(void* arg, struct tcp_pcb* pcb, err_t err) {
  auto* job = static_cast<Job*>(arg);
  if (job == nullptr) return ERR_VAL;
  if (err != ERR_OK) {
    job->pcb = nullptr;
    job->err = (int)err;
    finish(*job);
    return ERR_OK;
  }
  job->connected = true;

  char request[224];
  // "Connection: close" so the far side closes promptly instead of counting on us.
  // The Host header is the literal address we dialled: this endpoint takes IPv4
  // literals only (see parseUrl), so there is nothing to resolve a name to.
  const uint8_t* b = reinterpret_cast<const uint8_t*>(&job->dst);
  const int n = snprintf(request, sizeof(request),
                         "GET %s HTTP/1.0\r\nHost: %u.%u.%u.%u\r\nConnection: close\r\n"
                         "User-Agent: esp32-upstream/1\r\n\r\n",
                         job->target, b[0], b[1], b[2], b[3]);
  if (n <= 0) {
    closeNow(pcb, *job);
    return ERR_OK;
  }
  tcp_write(pcb, request, (uint16_t)n, TCP_WRITE_FLAG_COPY);
  tcp_output(pcb);
  return ERR_OK;
}

void abortCallback(void* arg) {
  auto* job = static_cast<Job*>(arg);
  if (job == nullptr || job->pcb == nullptr) return;
  struct tcp_pcb* pcb = job->pcb;
  job->pcb = nullptr;
  tcp_arg(pcb, nullptr);
  tcp_recv(pcb, nullptr);
  tcp_err(pcb, nullptr);
  tcp_abort(pcb);
  job->closed = true;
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
    if (n == 0 || n >= sizeof(hostbuf)) return false;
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
    if (n == 0 || n >= sizeof(hostbuf)) return false;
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
  if (gLock == nullptr) gLock = xSemaphoreCreateMutex();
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
  if (out == nullptr) return false;
  memset(out, 0, sizeof(*out));
  snprintf(out->egress, sizeof(out->egress), "%s", want == Egress::C5 ? "c5" : "default");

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

  if (gLock == nullptr) gLock = xSemaphoreCreateMutex();
  if (gLock == nullptr) {
    if (why != nullptr) snprintf(why, why_cap, "没有锁可用");
    return false;
  }
  if (xSemaphoreTake(gLock, pdMS_TO_TICKS(kFetchTimeoutMs + 2000)) != pdTRUE) {
    if (why != nullptr) snprintf(why, why_cap, "上一次抓取还没收尾");
    return false;
  }
  struct LockGuard {
    ~LockGuard() { xSemaphoreGive(gLock); }
  } guard;

  const uint32_t started = millis();
  gJob = Job{};
  gJob.dst = dst;
  gJob.port = port;
  gJob.want_uplink = actual == Egress::C5;
  snprintf(gJob.target, sizeof(gJob.target), "%s", target);
  if (gDone == nullptr) gDone = xSemaphoreCreateBinary();
  if (gDone == nullptr) {
    if (why != nullptr) snprintf(why, why_cap, "没有信号量可用");
    return false;
  }
  while (xSemaphoreTake(gDone, 0) == pdTRUE) {
    // A late give from a previous fetch is history, not this fetch's answer.
  }

  struct tcp_pcb* pcb = tcp_new();
  if (pcb == nullptr) {
    if (why != nullptr) snprintf(why, why_cap, "lwIP 没有空闲的 TCP 控制块");
    return false;
  }
  if (actual == Egress::C5) {
    // Not ip_addr_set_ip4_u32(): the prebuilt lwIP headers in the napt env wrap
    // it in a form that trips -Werror=address. Writing the V4 field directly is
    // the same thing without the macro.
    ip_addr_t src;
    ip4_addr_set_u32(ip_2_ip4(&src), uplink);
    // Binding the lease is the route decision: ip4_route_src() then has exactly
    // one netif that owns this address.
    if (tcp_bind(pcb, &src, 0) != ERR_OK) {
      tcp_close(pcb);
      if (why != nullptr) snprintf(why, why_cap, "绑不上上行的地址（lwIP 拒绝了）");
      return false;
    }
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&uplink);
    snprintf(out->source, sizeof(out->source), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
  } else {
    snprintf(out->source, sizeof(out->source), "default");
  }

  gJob.pcb = pcb;
  gJob.active = true;
  tcp_arg(pcb, &gJob);
  tcp_recv(pcb, onRecv);
  tcp_err(pcb, onError);
  tcp_sent(pcb, onSent);

  ip_addr_t dst_addr;
  ip4_addr_set_u32(ip_2_ip4(&dst_addr), ip4_addr_get_u32(&dst));
  const err_t started_err = tcp_connect(pcb, &dst_addr, port, onConnected);
  if (started_err != ERR_OK) {
    gJob.pcb = nullptr;
    gJob.active = false;
    tcp_arg(pcb, nullptr);
    tcp_close(pcb);
    if (why != nullptr) snprintf(why, why_cap, "tcp_connect 直接就失败了（%d）", (int)started_err);
    return false;
  }

  const bool signalled = xSemaphoreTake(gDone, pdMS_TO_TICKS(kFetchTimeoutMs)) == pdTRUE;
  if (!signalled) {
    // Block until the tcpip thread has actually torn the pcb down. Returning
    // while it might still call onError()/onRecv() is what made this endpoint
    // reboot the board.
    tcpip_callback_with_block(abortCallback, &gJob, 1);
    gJob.active = false;
    if (why != nullptr) snprintf(why, why_cap, "%u ms 内没有回应", (unsigned)kFetchTimeoutMs);
    return false;
  }
  gJob.active = false;

  out->ms = millis() - started;
  out->bytes = (uint32_t)gJob.bytes;
  snprintf(out->first_line, sizeof(out->first_line), "%s", gJob.first_line);
  if (!gJob.connected && gJob.err != 0) {
    if (why != nullptr) snprintf(why, why_cap, "连接失败（lwIP err %d）", gJob.err);
    return false;
  }
  if (!gJob.connected) {
    if (why != nullptr) snprintf(why, why_cap, "没连上（超时或对端拒绝）");
    return false;
  }
  const char* space = strchr(gJob.first_line, ' ');
  out->status = space != nullptr ? atoi(space + 1) : 0;
  if (out->status == 0) {
    if (why != nullptr) snprintf(why, why_cap, "回了 %u 字节，但不是 HTTP（%.24s）", (unsigned)gJob.bytes,
                                 gJob.first_line);
    return false;
  }
  return true;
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
  out += F("}");
  return out;
}
