#pragma once

#include "NativeText.h"

// Parsed view of a TLS ClientHello — everything a passive sniffer can learn
// about an HTTPS connection before any key material exists.
struct TlsHello {
  bool valid = false;
  uint16_t version = 0;      // legacy_version from the ClientHello body
  uint16_t handshakeLen = 0;
  uint16_t cipherCount = 0;
  uint16_t firstCipher = 0;
  uint16_t extensionCount = 0;
  char sni[72] = {0};
  char alpn[48] = {0};
  char curves[48] = {0};
  char ja3[33] = {0};
};

// `data` must point at the handshake message itself: 0x01 || u24 length || body.
// Returns false when the buffer is too short or structurally not a ClientHello.
bool parseClientHello(const uint8_t* data, size_t length, TlsHello& out);

const char* tlsVersionName(uint16_t version);
const char* tlsCipherName(uint16_t cipher);
