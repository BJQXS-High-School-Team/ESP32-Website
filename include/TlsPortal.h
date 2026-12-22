#pragma once

#include "NativeText.h"
#include "WiFi.h"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include "CaptureLog.h"
#include "WebProxy.h"
#include "native_io.h"

// Offline HTTPS portal. The sniffer has already read the ClientHello, so this
// class replays those bytes into mbedtls and then continues on the live socket.
// With the demo CA installed on the client, the handshake succeeds and the
// plaintext request line lands in the capture log.
class TlsPortal {
 public:
  bool begin(CaptureLog* log, NetManager* net, const String& ssid);
  bool ready() const { return ready_; }
  // Live gauge for the monitor page: how many TLS sessions are being served
  // right now. The sniffer serves synchronously, so this is 0 or 1 today; it is a
  // gauge rather than a constant so that stays visible if that changes.
  uint16_t activeConnections() const { return active_; }
  void serve(WiFiClient& client, const uint8_t* replay, size_t replayLen, const char* sni);

 private:
  struct Session {
    WiFiClient* client = nullptr;
    const uint8_t* replay = nullptr;
    size_t replayLen = 0;
    size_t replayPos = 0;
  };

  static int bioSend(void* ctx, const unsigned char* buf, size_t len);
  static int bioRecv(void* ctx, unsigned char* buf, size_t len);
  void answer(mbedtls_ssl_context* ssl, WiFiClient& client, const String& method,
              const String& host, const String& path, const String& query, const String& agent,
              const String& body, const String& cookie, const String& origin,
              bool bodyTooLarge, const WebProxy::ClientInfo& info);
  void logRequest(const String& host, const String& method, const String& path,
                  const String& agent, const String& peer);

  CaptureLog* log_ = nullptr;
  NetManager* net_ = nullptr;
  String ssid_;
  bool ready_ = false;
  // Bumped around serve(); read by the monitor task, so it is a plain counter
  // rather than something that needs a lock to observe.
  volatile uint16_t active_ = 0;

  mbedtls_ssl_config conf_;
  mbedtls_x509_crt cert_;
  mbedtls_pk_context key_;
  mbedtls_entropy_context entropy_;
  mbedtls_ctr_drbg_context drbg_;
  bool confInit_ = false;
  bool certInit_ = false;
  bool keyInit_ = false;
  bool entropyInit_ = false;
  bool drbgInit_ = false;
};
