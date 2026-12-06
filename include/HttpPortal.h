#pragma once

#include <Arduino.h>
#include <WiFi.h>

#include "CaptureLog.h"
#include "NetManager.h"
#include "http_stats_core.h"

// Plain HTTP portal on :80 (setup page, captive-portal landing, dashboard, CA
// download, JSON API). Also used for cleartext requests that arrive on :443,
// where browsers and captive-portal probes occasionally knock without TLS.
class HttpPortal {
 public:
  void begin(CaptureLog* log, NetManager* net, const String& ssid);
  void poll();

  // Serves one already-accepted socket. `preload` may carry bytes that were
  // consumed by the caller (e.g. the SNI sniffer's first read). The socket is
  // closed before this returns unless a handler took ownership of it.
  void serve(WiFiClient& client, const uint8_t* preload = nullptr, size_t preloadLen = 0);

  // Request timings and connection counters, for /api/status and the monitor.
  void stats(http_stats_t* out) const;

  // The portal currently serving. There is one per firmware, but the instance
  // itself lives in an anonymous namespace inside main.cpp, so callers that
  // want its counters (the status route) ask here instead of reaching for a
  // symbol that does not have external linkage.
  static HttpPortal* active();

 private:
  // One request on an open connection. Returns false when nothing was answered
  // (the client went away, or a kept-alive socket stayed quiet too long); sets
  // keepAlive_ when the connection can serve another request.
  bool serveOne(WiFiClient& client, const uint8_t* preload, size_t preloadLen, uint32_t idleMs);

  void route(WiFiClient& client, const String& method, const String& path, const String& query,
             const String& host, const String& agent, const String& body,
             const String& ifNoneMatch);

  WiFiServer server_{HTTP_PORT};
  CaptureLog* log_ = nullptr;
  NetManager* net_ = nullptr;
  String ssid_;
  // Set when a streaming handler (AI chat / agent / event stream) moved the
  // socket into its own task: serve() must not close a connection it no longer
  // owns.
  bool detached_ = false;
  // Whether the last request produced a response at all.
  bool answered_ = false;
  // Whether the last request left the connection usable.
  bool keepAlive_ = false;

  // Every connection this portal accepted since boot, and every request it
  // answered. The two differ by exactly the keep-alive reuse, which is the
  // number that says whether the rewrite paid for itself.
  http_stats_t stats_{};

  static HttpPortal* active_;
};
