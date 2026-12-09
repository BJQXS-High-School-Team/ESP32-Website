#include "CaptureDns.h"

#include <WiFi.h>
#include <ctype.h>
#include <string.h>

#include "Config.h"
#include "AppMode.h"

namespace {

uint16_t read16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

void write16(uint8_t* p, uint16_t value) {
  p[0] = static_cast<uint8_t>(value >> 8);
  p[1] = static_cast<uint8_t>(value & 0xFF);
}

// 两种模式决定两件独立的事：
//   naptMode()    还有没有"照实转发"的能力（不转发就只能通配应答）
//   hijackHosts() 还劫不劫持 www.iflytek.com 这一族名字
//
// 劫持模式：编译期 CAPTURE_NAPT 决定要不要转发；要转发时也只放过一个名字。
// 局域网模式：一律转发、一个名字都不劫持 —— 板子只是同一网段里的另一台机器，
// 没有理由抢答任何域名。这种情况下必须能转发，否则客户端解析不了任何东西，
// 所以 LAN 模式不理会 CAPTURE_NAPT。
bool naptMode() {
#if CAPTURE_NAPT
  return true;
#else
  return AppMode::lan();
#endif
}

bool hijackHosts() { return !AppMode::lan(); }

}  // namespace

void DnsServer::begin(CaptureLog* log) {
  log_ = log;
  udp_.begin(DNS_PORT);
  if (naptMode() && hijackHosts()) {
    Serial.printf("[dns] %s: hijack www.iflytek.com only, forward the rest upstream on udp/%u\n",
                  AppMode::name(), DNS_PORT);
  } else if (naptMode()) {
    Serial.printf("[dns] %s: no hijacking, every query goes upstream\n", AppMode::name());
  } else {
    Serial.printf("[dns] %s: wildcard responder on udp/%u\n", AppMode::name(), DNS_PORT);
  }
}

void DnsServer::poll() {
  const int available = udp_.parsePacket();
  if (available <= 0) return;

  uint8_t packet[512];
  const int n = udp_.read(packet, sizeof(packet));
  if (n <= 0) return;

  handle(packet, static_cast<size_t>(n), udp_.remoteIP(), udp_.remotePort());
}

void DnsServer::handle(const uint8_t* packet, size_t length, IPAddress peer, uint16_t peerPort) {
  if (length < 12) return;
  // Ignore responses and anything that is not a single-question query.
  if (packet[2] & 0x80) return;
  if (read16(packet + 4) != 1) return;

  size_t offset = 12;
  char qname[128] = {0};
  if (!readQuestionName(packet, length, offset, qname, sizeof(qname))) return;
  if (offset + 4 > length) return;

  const uint16_t qtype = read16(packet + offset);
  const uint16_t qclass = read16(packet + offset + 2);
  const size_t questionEnd = offset + 4;
  if (questionEnd > length) return;

  // NAPT mode: clients really browse, so only the iflytek names may land on the
  // board. Everything else is answered by the upstream resolver, verbatim.
  // In LAN mode even those go upstream: nothing is hijacked in that mode.
  if (naptMode() && !(hijackHosts() && isHijackHost(qname))) {
    size_t outLength = 0;
    if (forward(packet, length, outLength)) {
      udp_.beginPacket(peer, peerPort);
      udp_.write(fwdReply_, outLength);
      udp_.endPacket();
      if (log_ != nullptr && (qtype == 1 || qtype == 28) && !isQuietHost(qname)) {
        log_->add(CAP_DNS, String(qname), peer.toString(), DNS_PORT, "resolved upstream", 0);
      }
      Serial.printf("[dns] %s type=%u -> upstream %u bytes\n", qname, qtype,
                    static_cast<unsigned>(outLength));
      return;
    }
    // Upstream is silent: answer SERVFAIL instead of a wrong address.
    memcpy(response_, packet, 12);
    response_[2] = 0x81;  // QR=1, RD=1
    response_[3] = 0x82;  // RA=1, RCODE=2 SERVFAIL
    write16(response_ + 4, 1);
    write16(response_ + 6, 0);
    write16(response_ + 8, 0);
    write16(response_ + 10, 0);
    size_t failOut = 12;
    const size_t failQuestion = questionEnd - 12;
    if (failOut + failQuestion <= sizeof(response_)) {
      memcpy(response_ + failOut, packet + 12, failQuestion);
      failOut += failQuestion;
      udp_.beginPacket(peer, peerPort);
      udp_.write(response_, failOut);
      udp_.endPacket();
    }
    Serial.printf("[dns] %s type=%u upstream silent -> SERVFAIL\n", qname, qtype);
    return;
  }

  // ---- build the reply ----------------------------------------------------
  memcpy(response_, packet, 12);
  response_[2] = 0x85;  // QR=1, AA=1, RD=1
  response_[3] = 0x80;  // RA=1, RCODE=0
  write16(response_ + 4, 1);                                  // QDCOUNT
  const bool answerA = (qtype == 1 && qclass == 1);
  write16(response_ + 6, answerA ? 1 : 0);                    // ANCOUNT
  write16(response_ + 8, 0);                                  // NSCOUNT

  size_t out = 12;
  const size_t questionBytes = questionEnd - 12;
  if (out + questionBytes > sizeof(response_)) return;
  memcpy(response_ + out, packet + 12, questionBytes);
  out += questionBytes;

  if (answerA) {
    if (out + 16 > sizeof(response_)) return;
    response_[out++] = 0xC0;  // pointer to the question name
    response_[out++] = 0x0C;
    response_[out++] = 0x00;  // TYPE A
    response_[out++] = 0x01;
    response_[out++] = 0x00;  // CLASS IN
    response_[out++] = 0x01;
    response_[out++] = 0x00;  // TTL 60s
    response_[out++] = 0x00;
    response_[out++] = 0x00;
    response_[out++] = 0x3C;
    response_[out++] = 0x00;  // RDLENGTH 4
    response_[out++] = 0x04;
    const IPAddress ap = WiFi.softAPIP();
    response_[out++] = ap[0];
    response_[out++] = ap[1];
    response_[out++] = ap[2];
    response_[out++] = ap[3];
  }

  // Echo an EDNS0 OPT record when the client used one, so strict resolvers do
  // not treat our answer as malformed.
  const bool hasEdns = read16(packet + 10) > 0;
  write16(response_ + 10, hasEdns ? 1 : 0);
  if (hasEdns) {
    if (out + 11 > sizeof(response_)) return;
    response_[out++] = 0x00;  // root name
    response_[out++] = 0x00;  // TYPE OPT = 41
    response_[out++] = 0x29;
    response_[out++] = 0x04;  // CLASS = UDP payload 1232
    response_[out++] = 0xD0;
    response_[out++] = 0x00;  // TTL / extended flags = 0
    response_[out++] = 0x00;
    response_[out++] = 0x00;
    response_[out++] = 0x00;
    response_[out++] = 0x00;  // RDLENGTH = 0
    response_[out++] = 0x00;
  }

  udp_.beginPacket(peer, peerPort);
  udp_.write(response_, out);
  udp_.endPacket();

  if (log_ == nullptr) return;
  if (qtype == 1 && !isQuietHost(qname)) {
    const String info = String("A -> ") + WiFi.softAPIP().toString();
    log_->add(CAP_DNS, String(qname), peer.toString(), DNS_PORT, info, 0);
  }
  Serial.printf("[dns] %s type=%u from %s\n", qname, qtype, peer.toString().c_str());
}

bool DnsServer::readQuestionName(const uint8_t* packet, size_t length, size_t& offset,
                                 char* out, size_t outSize) {
  size_t pos = offset;
  size_t used = 0;
  if (outSize == 0) return false;
  out[0] = '\0';

  while (pos < length) {
    const uint8_t labelLen = packet[pos++];
    if (labelLen == 0) {
      offset = pos;
      return used > 0;
    }
    if ((labelLen & 0xC0) != 0) return false;  // compression is illegal here
    if (pos + labelLen > length) return false;
    if (used + labelLen + 2 >= outSize) return false;
    if (used > 0) out[used++] = '.';
    memcpy(out + used, packet + pos, labelLen);
    used += labelLen;
    pos += labelLen;
  }
  return false;
}

bool DnsServer::isQuietHost(const char* name) {
#if !CAPTURE_QUIET_DNS
  (void)name;
  return false;
#else
  static const char* kQuiet[] = {
      "connectivitycheck.gstatic.com",
      "connectivitycheck.android.com",
      "captive.apple.com",
      "time.android.com",
      "time.ios.com",
      "time.apple.com",
      "connectivitycheck.platform.hicloud.com",
      "connect.rom.miui.com",
      "msftconnecttest.com",
      "www.msftconnecttest.com",
      "detectportal.firefox.com",
      "networkcheck.kde.org",
      "connectivity-check.ubuntu.com",
      "nmcheck.gnome.org",
  };
  for (const char* q : kQuiet) {
    if (strcasecmp(name, q) == 0) return true;
  }
  const size_t n = strlen(name);
  if (n > 6 && strcasecmp(name + n - 6, ".local") == 0) return true;
  if (n > 0 && name[0] == '_') return true;  // service discovery
  return false;
#endif
}

bool DnsServer::isHijackHost(const char* name) {
  // Same rule as PortalPages::isIflytekHost: exactly one name is answered with
  // the AP address. Every other name — including mail./sso./apex iflytek ones —
  // is resolved upstream, so this demo only ever touches www.iflytek.com.
  if (name == nullptr || name[0] == '\0') return false;
  static const char kWanted[] = "www.iflytek.com";
  const size_t wantLen = sizeof(kWanted) - 1;
  size_t len = 0;
  while (name[len] != '\0') ++len;
  while (len > 0 && name[len - 1] == '.') --len;  // tolerate the root label
  if (len != wantLen) return false;
  for (size_t i = 0; i < len; ++i) {
    if (tolower(static_cast<unsigned char>(name[i])) != kWanted[i]) return false;
  }
  return true;
}

bool DnsServer::forward(const uint8_t* packet, size_t length, size_t& outLength) {
  outLength = 0;
  // Resolver learned from the uplink's DHCP, with a public fallback so the demo
  // still resolves when the router hands out nothing useful.
  IPAddress upstream = WiFi.dnsIP(0);
  if (static_cast<uint32_t>(upstream) == 0) upstream = IPAddress(223, 5, 5, 5);

  if (!fwdReady_) {
    fwd_.begin(DNS_FORWARD_PORT);
    fwdReady_ = true;
  }

  if (fwd_.beginPacket(upstream, DNS_PORT) == 0) return false;
  fwd_.write(packet, length);
  if (fwd_.endPacket() == 0) return false;

  const uint32_t deadline = millis() + DNS_FORWARD_TIMEOUT_MS;
  while (static_cast<int32_t>(millis() - deadline) < 0) {
    const int available = fwd_.parsePacket();
    if (available <= 0) {
      delay(4);
      continue;
    }
    const int got = fwd_.read(fwdReply_, sizeof(fwdReply_));
    if (got < 12) continue;
    const bool isResponse = (fwdReply_[2] & 0x80) != 0;
    const bool sameId = fwdReply_[0] == packet[0] && fwdReply_[1] == packet[1];
    if (!isResponse || !sameId) continue;  // somebody else's late answer
    outLength = static_cast<size_t>(got);
    return true;
  }
  return false;
}
