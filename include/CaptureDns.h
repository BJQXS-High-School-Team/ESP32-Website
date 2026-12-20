#pragma once

#include "NativeText.h"
#include "WiFiUdp.h"

#include "CaptureLog.h"
#include "Config.h"

// Wildcard DNS responder: every A question is answered with the soft AP
// address, AAAA/HTTPS/SVCB get an empty NOERROR so clients fall back to IPv4
// immediately instead of waiting for a timeout.
//
// Whether a real-world name is forwarded upstream is decided by whether the S3
// lwIP behind this build can route AP clients' packets at all: CAPTURE_NAPT=1
// forwards every name except www.iflytek.com; a non-NAPT build (the prebuilt
// Arduino lwIP has no IP_FORWARD) answers every name with the AP address so the
// traffic lands in the user-space TCP/TLS relay. LAN mode never hijacks and
// always forwards. Both paths are always compiled; the choice is made at run
// time from CAPTURE_NAPT and the current AppMode.
class DnsServer {
 public:
  bool begin(CaptureLog* log);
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
