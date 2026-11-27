#pragma once

#include <Arduino.h>
#include <WiFiClient.h>

#include "CaptureLog.h"

// Pass-through for everything that is not part of the iflytek demo.
//
// Why a relay and not NAT: the Arduino ESP32 core ships lwIP without
// CONFIG_LWIP_IP_FORWARD, so the AP side can never be routed off-board. Instead
// every intercepted TCP connection is spliced byte for byte to the real server
// through the STA uplink - TLS stays end to end (we never terminate it), the
// only thing we peek at is the SNI / Host header needed to pick the target.
namespace RelayGateway {

void begin(CaptureLog* log);

// Hands the socket to a worker task and returns immediately. `preload` is the
// part of the stream that was already consumed for inspection (ClientHello or
// request head); it is replayed upstream before splicing. Returns false when the
// session limit / heap guard rejects the relay - the caller keeps the socket.
bool pass(WiFiClient client, const String& host, uint16_t port, const uint8_t* preload,
          size_t preloadLen);

uint32_t activeCount();
uint32_t sessionCount();
uint32_t byteCount();
uint32_t deniedCount();

}  // namespace RelayGateway
