#pragma once

#include <Arduino.h>
#include <WiFiUdp.h>

#include "CaptureLog.h"

// Wildcard DNS responder: every A question is answered with the soft AP
// address, AAAA/HTTPS/SVCB get an empty NOERROR so clients fall back to IPv4
// immediately instead of waiting for a timeout.
class DnsServer {
 public:
  void begin(CaptureLog* log);
  void poll();

 private:
  void handle(const uint8_t* packet, size_t length, IPAddress peer, uint16_t peerPort);
  static bool readQuestionName(const uint8_t* packet, size_t length, size_t& offset,
                               char* out, size_t outSize);
  static bool isQuietHost(const char* name);

  WiFiUDP udp_;
  CaptureLog* log_ = nullptr;
  uint8_t response_[640] = {0};
};
