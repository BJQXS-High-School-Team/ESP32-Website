#pragma once

#include <Arduino.h>
#include <WiFiUdp.h>

#include "CaptureLog.h"
#include "Config.h"

// Wildcard DNS responder: every A question is answered with the soft AP
// address, AAAA/HTTPS/SVCB get an empty NOERROR so clients fall back to IPv4
// immediately instead of waiting for a timeout.
//
// In NAPT mode (CAPTURE_NAPT) the AP really routes, so only the iflytek hosts
// are hijacked; every other question is forwarded to the upstream resolver and
// its answer is relayed verbatim. Both paths are always compiled - CAPTURE_NAPT
// just picks which one handle() takes at run time, so the Arduino build does not
// need a separate copy of this class.
class DnsServer {
 public:
  void begin(CaptureLog* log);
  void poll();

 private:
  void handle(const uint8_t* packet, size_t length, IPAddress peer, uint16_t peerPort);
  static bool readQuestionName(const uint8_t* packet, size_t length, size_t& offset,
                               char* out, size_t outSize);
  static bool isQuietHost(const char* name);
  static bool isHijackHost(const char* name);
  bool forward(const uint8_t* packet, size_t length, size_t& outLength);

  WiFiUDP udp_;
  CaptureLog* log_ = nullptr;
  uint8_t response_[640] = {0};
  WiFiUDP fwd_;
  bool fwdReady_ = false;
  uint8_t fwdReply_[640] = {0};
};
