#pragma once

#include "NativeText.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "Config.h"

enum CaptureKind : uint8_t {
  CAP_DNS = 0,   // DNS question hijacked to the AP address
  CAP_TLS = 1,   // TLS ClientHello on :443
  CAP_HTTP = 2,  // plaintext HTTP request (port 80 or decrypted portal)
  CAP_DOT = 3,   // DNS-over-TLS ClientHello on :853
  CAP_KIND_COUNT = 4
};

struct CaptureEvent {
  CaptureKind kind = CAP_DNS;
  uint32_t firstMs = 0;
  uint32_t lastMs = 0;
  uint16_t hits = 1;
  uint16_t port = 0;
  uint16_t bytes = 0;
  bool iflytek = false;
  bool decrypted = false;
  bool relayed = false;  // spliced to the real server (pass-through, not stopped)
  char host[72] = {0};
  char peer[18] = {0};
  char info[128] = {0};
};

struct CaptureStats {
  uint32_t dns = 0;
  uint32_t tls = 0;
  uint32_t http = 0;
  uint32_t dot = 0;
  uint32_t portal = 0;
  uint32_t relay = 0;  // sessions spliced to the real server (pass-through)
  uint32_t bytes = 0;
};

// Newest-first ring buffer shared by the capture tasks (core 0) and the TFT
// renderer (core 1). Every mutation bumps version(), which the UI uses as a
// dirty flag.
class CaptureLog {
 public:
  void begin();

  void add(CaptureKind kind, const String& host, const String& peer, uint16_t port,
           const String& info, uint16_t bytes, bool decrypted = false, bool relayed = false);

  size_t snapshot(CaptureEvent* out, size_t max) const;
  CaptureStats stats() const;
  uint32_t version() const;
  void clear();

 private:
  SemaphoreHandle_t mutex_ = nullptr;
  CaptureEvent items_[CAPTURE_LOG_CAPACITY];
  size_t head_ = 0;  // index of the newest entry
  size_t size_ = 0;
  CaptureStats stats_{};
  uint32_t version_ = 0;
};
