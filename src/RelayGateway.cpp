#include "RelayGateway.h"

#include <WiFi.h>
#include <new>
#include <string.h>

#include "Config.h"

namespace {

struct Session {
  WiFiClient client;
  String host;
  uint16_t port = 0;
  uint8_t* preload = nullptr;
  size_t preloadLen = 0;
  uint32_t startedMs = 0;
};

CaptureLog* gLog = nullptr;
volatile uint32_t gActive = 0;
volatile uint32_t gSessions = 0;
volatile uint32_t gBytes = 0;
volatile uint32_t gDenied = 0;

CaptureKind kindFor(uint16_t port) {
  if (port == HTTP_PORT) return CAP_HTTP;
  if (port == DOT_PORT) return CAP_DOT;
  return CAP_TLS;
}

// One relayed connection: replay what we peeked at, then shovel bytes both ways
// until either side closes, the session goes quiet, or the hard cap is hit.
void splice(Session& s, uint32_t& bytes, bool& linked) {
  WiFiClient upstream;
  upstream.setNoDelay(true);
  linked = upstream.connect(s.host.c_str(), s.port, RELAY_CONNECT_TIMEOUT_MS);
  if (!linked) {
    Serial.printf("[pass] %s:%u connect failed (sta=%d)\n", s.host.c_str(), s.port,
                  static_cast<int>(WiFi.status()));
    return;
  }

  if (s.preloadLen > 0 && s.preload != nullptr) {
    upstream.write(s.preload, s.preloadLen);
    upstream.flush();
  }
  s.client.setNoDelay(true);

  uint8_t buf[1024];
  uint32_t lastActivity = millis();
  const uint32_t started = lastActivity;

  while (true) {
    bool moved = false;

    // Bounded bursts per direction so neither side can starve the other and the
    // watchdog-style idle timer keeps ticking.
    for (int i = 0; i < 8; ++i) {
      const int avail = s.client.available();
      if (avail <= 0) break;
      const int n = s.client.read(buf, avail > static_cast<int>(sizeof(buf))
                                           ? static_cast<int>(sizeof(buf))
                                           : avail);
      if (n <= 0) break;
      upstream.write(buf, static_cast<size_t>(n));
      bytes += static_cast<uint32_t>(n);
      moved = true;
      lastActivity = millis();
    }
    for (int i = 0; i < 8; ++i) {
      const int avail = upstream.available();
      if (avail <= 0) break;
      const int n = upstream.read(buf, avail > static_cast<int>(sizeof(buf))
                                           ? static_cast<int>(sizeof(buf))
                                           : avail);
      if (n <= 0) break;
      s.client.write(buf, static_cast<size_t>(n));
      bytes += static_cast<uint32_t>(n);
      moved = true;
      lastActivity = millis();
    }

    const bool clientGone = !s.client.connected() && s.client.available() == 0;
    const bool serverGone = !upstream.connected() && upstream.available() == 0;
    if (clientGone || serverGone) break;
    if (millis() - lastActivity > RELAY_IDLE_MS) break;
    if (millis() - started > RELAY_MAX_MS) break;
    if (!moved) vTaskDelay(pdMS_TO_TICKS(2));
  }

  upstream.stop();
}

void relayTask(void* arg) {
  Session* s = static_cast<Session*>(arg);

  uint32_t bytes = 0;
  bool linked = false;
  splice(*s, bytes, linked);
  s->client.stop();

  gBytes += bytes;
  gActive = gActive > 0 ? gActive - 1 : 0;

  const uint32_t elapsed = millis() - s->startedMs;
  Serial.printf("[pass] %s:%u %s %u bytes in %ums (active=%u)\n", s->host.c_str(), s->port,
                linked ? "closed" : "failed", static_cast<unsigned>(bytes),
                static_cast<unsigned>(elapsed), static_cast<unsigned>(gActive));

  free(s->preload);
  delete s;
  vTaskDelete(nullptr);
}

}  // namespace

namespace RelayGateway {

void begin(CaptureLog* log) {
  gLog = log;
  Serial.printf("[pass] relay ready: %u slots, idle %u ms\n",
                static_cast<unsigned>(RELAY_MAX_SESSIONS), static_cast<unsigned>(RELAY_IDLE_MS));
}

bool pass(WiFiClient client, const String& host, uint16_t port, const uint8_t* preload,
          size_t preloadLen) {
#if !CAPTURE_PASS_THROUGH
  (void)client; (void)host; (void)port; (void)preload; (void)preloadLen;
  return false;
#else
  if (host.isEmpty() || port == 0) return false;

  if (gActive >= RELAY_MAX_SESSIONS) {
    gDenied++;
    Serial.printf("[pass] %s:%u rejected: %u sessions already open\n", host.c_str(), port,
                  static_cast<unsigned>(gActive));
    return false;
  }
  if (ESP.getFreeHeap() < RELAY_MIN_FREE_HEAP) {
    gDenied++;
    Serial.printf("[pass] %s:%u rejected: heap %u\n", host.c_str(), port,
                  static_cast<unsigned>(ESP.getFreeHeap()));
    return false;
  }

  Session* s = new (std::nothrow) Session();
  if (s == nullptr) {
    gDenied++;
    return false;
  }
  s->client = client;
  s->host = host;
  s->port = port;
  s->startedMs = millis();
  if (preloadLen > 0 && preload != nullptr) {
    s->preload = static_cast<uint8_t*>(malloc(preloadLen));
    if (s->preload == nullptr) {
      delete s;
      gDenied++;
      return false;
    }
    memcpy(s->preload, preload, preloadLen);
    s->preloadLen = preloadLen;
  }

  gActive++;
  gSessions++;
  if (xTaskCreatePinnedToCore(relayTask, "relay", RELAY_TASK_STACK, s, 1, nullptr, 0) != pdPASS) {
    gActive--;
    free(s->preload);
    delete s;
    gDenied++;
    return false;
  }

  if (gLog != nullptr) {
    gLog->add(kindFor(port), host, client.remoteIP().toString(), port, "pass-through -> " + host, 0,
              false, true);
  }
  return true;
#endif
}

uint32_t activeCount() { return gActive; }
uint32_t sessionCount() { return gSessions; }
uint32_t byteCount() { return gBytes; }
uint32_t deniedCount() { return gDenied; }

}  // namespace RelayGateway
