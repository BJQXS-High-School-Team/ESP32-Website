#pragma once

#include "NativeText.h"
#include "WiFi.h"

#include "CaptureLog.h"
#include "TlsPortal.h"
class HttpPortal;

// Passive TLS sniffer. It peeks at the first record on :443 (and :853 for
// DoT), extracts SNI/ALPN/ciphers/JA3 from the ClientHello, logs the metadata,
// then either hands the socket to the offline TLS portal or drops it.
class TlsSniffer {
 public:
  void begin(CaptureLog* log, HttpPortal* http, TlsPortal* portal, bool allowTlsSniff = true);
  void poll();

 private:
  bool readSome(WiFiClient& client, uint8_t* dst, size_t want, uint32_t idleMs);
  void handle(WiFiClient& client, uint16_t port);

  WiFiServer tlsServer_{TLS_PORT};
#if CAPTURE_DOT_SNIFF
  WiFiServer dotServer_{DOT_PORT};
#endif
  CaptureLog* log_ = nullptr;
  HttpPortal* http_ = nullptr;
  TlsPortal* portal_ = nullptr;
  bool tlsEnabled_ = false;
  bool dotEnabled_ = false;

  uint8_t buffer_[4096] = {0};
};
