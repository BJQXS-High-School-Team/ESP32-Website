#pragma once

#include <Arduino.h>
#include <WiFi.h>

#include "CaptureLog.h"
#include "NetManager.h"

// Plain HTTP portal on :80 (setup page, captive-portal landing, dashboard, CA
// download, JSON API). Also used for cleartext requests that arrive on :443,
// where browsers and captive-portal probes occasionally knock without TLS.
class HttpPortal {
 public:
  void begin(CaptureLog* log, NetManager* net, const String& ssid);
  void poll();

  // Serves one already-accepted socket. `preload` may carry bytes that were
  // consumed by the caller (e.g. the SNI sniffer's first read).
  void serve(WiFiClient& client, const uint8_t* preload = nullptr, size_t preloadLen = 0);

 private:
  void route(WiFiClient& client, const String& method, const String& path, const String& query,
             const String& host, const String& agent, const String& body,
             const String& ifNoneMatch);

  WiFiServer server_{HTTP_PORT};
  CaptureLog* log_ = nullptr;
  NetManager* net_ = nullptr;
  String ssid_;
  // Set when a streaming handler (AI chat / agent) moved the socket into its own
  // task: serve() must not close a connection it no longer owns.
  bool detached_ = false;
};
