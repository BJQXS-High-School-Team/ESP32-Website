#include "TlsSniffer.h"

#include <string.h>

#include "Config.h"
#include "PortalPages.h"
#include "RelayGateway.h"
#include "TlsHello.h"
#include "DomainPolicy.h"

namespace {

String composeInfo(const TlsHello& hello, bool dot) {
  String info;
  info.reserve(120);
  info += tlsVersionName(hello.version);
  info += F(" ");
  info += tlsCipherName(hello.firstCipher);
  if (hello.alpn[0] != '\0') {
    info += F(" alpn=");
    info += hello.alpn;
  }
#if CAPTURE_JA3
  if (hello.ja3[0] != '\0') {
    info += F(" ja3=");
    info += hello.ja3;
  }
#endif
  if (dot) info += F(" (DoT)");
  return info;
}

// A ClientHello may carry a literal IP as SNI (that is what a client does when
// it connects to an address). Relaying such a target would bounce straight back
// into this sniffer, so those are never handed to the relay.
bool ipLiteral(const char* text) {
  bool digit = false;
  for (const char* p = text; *p != '\0'; ++p) {
    if (*p >= '0' && *p <= '9') {
      digit = true;
      continue;
    }
    if (*p == '.' || *p == ':') continue;
    return false;
  }
  return digit;
}

}  // namespace

void TlsSniffer::begin(CaptureLog* log, HttpPortal* http, TlsPortal* portal, bool allowTlsSniff) {
  log_ = log;
  http_ = http;
  portal_ = portal;

  // A browser that types https://www.iflytek.com hits the 443 listener. When
  // the provisioned native HTTPS portal owns 443, DoT sniffing can still run.
  bool tlsOk = false;
  // Do not even bind :443 when the native HTTPS server owns it.
  if (allowTlsSniff) tlsOk = tlsServer_.begin();
  if (tlsOk) tlsServer_.setNoDelay(true);
  else Serial.printf("[tls] cannot listen on tcp/%u\n", TLS_PORT);
  tlsEnabled_ = tlsOk;
#if CAPTURE_DOT_SNIFF
  bool dotOk = dotServer_.begin();
  if (dotOk) dotServer_.setNoDelay(true);
  else Serial.printf("[tls] cannot listen on tcp/%u\n", DOT_PORT);
  dotEnabled_ = dotOk;
#else
  bool dotOk = false;
  dotEnabled_ = false;
#endif
  if (tlsOk || dotOk) Serial.printf("[tls] sniffer started (tcp/%u %s, tcp/%u %s)\n",
                                    TLS_PORT, tlsOk ? "on" : "off", DOT_PORT, dotOk ? "on" : "off");
}

void TlsSniffer::poll() {
  if (tlsEnabled_) {
    WiFiClient client = tlsServer_.available();
    if (client) {
      handle(client, TLS_PORT);
      return;
    }
  }
#if CAPTURE_DOT_SNIFF
  if (!dotEnabled_) return;
  WiFiClient client = dotServer_.available();
  if (client) handle(client, DOT_PORT);
#endif
}

bool TlsSniffer::readSome(WiFiClient& client, uint8_t* dst, size_t want, uint32_t idleMs) {
  size_t got = 0;
  uint32_t lastActivity = millis();
  while (got < want) {
    const int avail = client.available();
    if (avail > 0) {
      const size_t chunk = (static_cast<size_t>(avail) < want - got) ? static_cast<size_t>(avail)
                                                                      : want - got;
      const int n = client.read(dst + got, chunk);
      if (n > 0) {
        got += static_cast<size_t>(n);
        lastActivity = millis();
        continue;
      }
    }
    if (!client.connected()) break;
    if (millis() - lastActivity > idleMs) break;
    vTaskDelay(pdMS_TO_TICKS(1));
  }
  return got == want;
}

void TlsSniffer::handle(WiFiClient& client, uint16_t port) {
  client.setTimeout(2);  // seconds, not ms

  // TLS record header: type(1) version(2) length(2).
  if (!readSome(client, buffer_, 5, 2500)) {
    client.stop();
    return;
  }

  const uint8_t recordType = buffer_[0];
  const uint16_t recordLen = static_cast<uint16_t>((buffer_[3] << 8) | buffer_[4]);
  const size_t bodyCap = sizeof(buffer_) - 5;
  const size_t bodyLen = recordLen < bodyCap ? recordLen : bodyCap;
  const bool fullBody = readSome(client, buffer_ + 5, bodyLen, 2500);
  const size_t total = 5 + (fullBody ? bodyLen : 0);

  // Cleartext HTTP that landed on the TLS port (captive-portal probes do this).
  if (recordType == 'G' || recordType == 'P' || recordType == 'H' || recordType == 'D') {
    // The native build has no Arduino HttpPortal. Plain HTTP is served by
    // esp_http_server on :80; a cleartext request arriving on :443 is closed
    // after its frame has been captured by the TLS listener below.
    client.stop();
    return;
  }

  TlsHello hello;
  if (recordType == 0x16 && total > 5 && buffer_[5] == 0x01) {
    parseClientHello(buffer_ + 5, total - 5, hello);
  }

  const String peer = client.remoteIP().toString();
  if (hello.valid) {
    const String host = hello.sni[0] != '\0' ? String(hello.sni) : String("<no-sni>");
    const String info = composeInfo(hello, port == DOT_PORT);
    if (log_ != nullptr) {
      log_->add(port == DOT_PORT ? CAP_DOT : CAP_TLS, host, peer, port, info,
                static_cast<uint16_t>(total));
    }
    Serial.printf("[tls] %s:%u sni=%s %s\n", peer.c_str(), port, host.c_str(), info.c_str());
  } else if (log_ != nullptr) {
    char info[64];
    snprintf(info, sizeof(info), "record type %u, %u bytes", recordType,
             static_cast<unsigned>(total));
    log_->add(port == DOT_PORT ? CAP_DOT : CAP_TLS, "<unknown>", peer, port, info,
              static_cast<uint16_t>(total));
  }

#if CAPTURE_PASS_THROUGH
  // Optional domain policy. www.iflytek.com stays the board's own portal; for
  // every other SNI, only allowlisted suffixes are relayed with their genuine
  // certificate. Missing/invalid SNI and names outside the list close here.
  if (DomainPolicy::enabled()) {
    const bool named = hello.valid && hello.sni[0] != '\0' && !ipLiteral(hello.sni);
    if (!named) {
      Serial.printf("[policy] %s:%u TLS without a usable SNI -> close\n", peer.c_str(), port);
      client.stop();
      return;
    }
    const String target(hello.sni);
    if (!PortalPages::isIflytekHost(target)) {
      if (!DomainPolicy::allowed(target)) {
        Serial.printf("[policy] %s:%u SNI %s is not in the domain allowlist -> close\n",
                      peer.c_str(), port, target.c_str());
        client.stop();
        return;
      }
      if (port == DOT_PORT || port == TLS_PORT) {
        if (RelayGateway::pass(client, target, port, buffer_, total)) return;
      }
      Serial.printf("[policy] %s:%u relay for %s refused -> close\n",
                    peer.c_str(), port, target.c_str());
      client.stop();
      return;
    }
  }
  // Anything that is not www.iflytek.com is spliced to the real server. The
  // SNI is only used to pick the destination: the connection stays end-to-end,
  // so the client still sees the genuine certificate chain.
  if (!DomainPolicy::enabled() && hello.valid && hello.sni[0] != '\0' && !ipLiteral(hello.sni) &&
      !PortalPages::isIflytekHost(String(hello.sni))) {
    const String target(hello.sni);
    if (RelayGateway::pass(client, target, port, buffer_, total)) return;
    Serial.printf("[pass] %s:%u relay refused\n", target.c_str(), port);
    client.stop();
    return;
  }
#endif

#if CAPTURE_TLS_PORTAL
  if (port == TLS_PORT && portal_ != nullptr && portal_->ready()) {
    portal_->serve(client, buffer_, total, hello.sni);
    return;
  }
#else
  (void)portal_;
#endif

  client.stop();
}
