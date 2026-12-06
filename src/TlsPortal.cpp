#include "TlsPortal.h"

#include <WiFi.h>
#include <mbedtls/error.h>
#include <string.h>

#include "Config.h"
#include "PortalCerts.h"
#include "PortalRoutes.h"

namespace {

bool headersDone(const char* data, size_t length) {
  for (size_t i = 0; i + 3 < length; ++i) {
    if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
      return true;
    }
  }
  return false;
}

String tlsHeaderValue(const char* request, const char* name) {
  const size_t nameLen = strlen(name);
  const char* line = strstr(request, "\r\n");
  while (line != nullptr) {
    line += 2;
    if (strncasecmp(line, name, nameLen) == 0 && line[nameLen] == ':') {
      const char* value = line + nameLen + 1;
      while (*value == ' ') value++;
      const char* end = strstr(value, "\r\n");
      if (end == nullptr) end = value + strlen(value);
      String out;
      for (const char* p = value; p < end; ++p) out += *p;
      return out;
    }
    line = strstr(line, "\r\n");
  }
  return String();
}

}  // namespace

bool TlsPortal::begin(CaptureLog* log, NetManager* net, const String& ssid) {
  log_ = log;
  net_ = net;
  ssid_ = ssid;

  mbedtls_ssl_config_init(&conf_);
  mbedtls_x509_crt_init(&cert_);
  mbedtls_pk_init(&key_);
  mbedtls_entropy_init(&entropy_);
  mbedtls_ctr_drbg_init(&drbg_);
  confInit_ = certInit_ = keyInit_ = entropyInit_ = drbgInit_ = true;

  int rc = mbedtls_x509_crt_parse(&cert_, reinterpret_cast<const unsigned char*>(PORTAL_CERT_PEM),
                                  strlen(PORTAL_CERT_PEM) + 1);
  if (rc != 0) {
    Serial.printf("[tls] cert parse failed -0x%04x\n", static_cast<unsigned>(-rc));
    return false;
  }
  rc = mbedtls_pk_parse_key(&key_, reinterpret_cast<const unsigned char*>(PORTAL_KEY_PEM),
                            strlen(PORTAL_KEY_PEM) + 1, nullptr, 0);
  if (rc != 0) {
    Serial.printf("[tls] key parse failed -0x%04x\n", static_cast<unsigned>(-rc));
    return false;
  }

  static const char kPers[] = "iflytek-trace";
  rc = mbedtls_ctr_drbg_seed(&drbg_, mbedtls_entropy_func, &entropy_,
                             reinterpret_cast<const unsigned char*>(kPers), strlen(kPers));
  if (rc != 0) {
    Serial.printf("[tls] drbg seed failed -0x%04x\n", static_cast<unsigned>(-rc));
    return false;
  }

  rc = mbedtls_ssl_config_defaults(&conf_, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                   MBEDTLS_SSL_PRESET_DEFAULT);
  if (rc != 0) {
    Serial.printf("[tls] config defaults failed -0x%04x\n", static_cast<unsigned>(-rc));
    return false;
  }

  mbedtls_ssl_conf_rng(&conf_, mbedtls_ctr_drbg_random, &drbg_);
  mbedtls_ssl_conf_authmode(&conf_, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_min_version(&conf_, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
  mbedtls_ssl_conf_session_tickets(&conf_, MBEDTLS_SSL_SESSION_TICKETS_DISABLED);

  static const char* kAlpn[] = {"http/1.1", nullptr};
  mbedtls_ssl_conf_alpn_protocols(&conf_, kAlpn);

  rc = mbedtls_ssl_conf_own_cert(&conf_, &cert_, &key_);
  if (rc != 0) {
    Serial.printf("[tls] own cert failed -0x%04x\n", static_cast<unsigned>(-rc));
    return false;
  }

  ready_ = true;
  Serial.println("[tls] self-signed portal armed (CA at /ca.crt)");
  return true;
}

int TlsPortal::bioSend(void* ctx, const unsigned char* buf, size_t len) {
  Session* session = static_cast<Session*>(ctx);
  if (session == nullptr || session->client == nullptr) return MBEDTLS_ERR_SSL_WANT_WRITE;
  const int written = session->client->write(buf, len);
  if (written <= 0) return MBEDTLS_ERR_SSL_WANT_WRITE;
  return written;
}

int TlsPortal::bioRecv(void* ctx, unsigned char* buf, size_t len) {
  Session* session = static_cast<Session*>(ctx);
  if (session == nullptr || session->client == nullptr) return MBEDTLS_ERR_SSL_WANT_READ;

  if (session->replayPos < session->replayLen) {
    const size_t left = session->replayLen - session->replayPos;
    const size_t n = len < left ? len : left;
    memcpy(buf, session->replay + session->replayPos, n);
    session->replayPos += n;
    return static_cast<int>(n);
  }

  const int avail = session->client->available();
  if (avail <= 0) return MBEDTLS_ERR_SSL_WANT_READ;
  const size_t want = (static_cast<size_t>(avail) < len) ? static_cast<size_t>(avail) : len;
  const int n = session->client->read(buf, want);
  if (n <= 0) return MBEDTLS_ERR_SSL_WANT_READ;
  return n;
}

void TlsPortal::serve(WiFiClient& client, const uint8_t* replay, size_t replayLen,
                      const char* sni) {
  if (!ready_) {
    client.stop();
    return;
  }

  // The gauge counts this call, not the socket: serve() returns on every path
  // (including the six early stops below), and a scope guard keeps the count
  // honest without an edit to each exit.
  struct ActiveGuard {
    volatile uint16_t* counter;
    explicit ActiveGuard(volatile uint16_t* c) : counter(c) { ++*counter; }
    ~ActiveGuard() { --*counter; }
  } guard(&active_);

  Session session;
  session.client = &client;
  session.replay = replay;
  session.replayLen = replayLen;
  session.replayPos = 0;

  mbedtls_ssl_context ssl;
  mbedtls_ssl_init(&ssl);

  int rc = mbedtls_ssl_setup(&ssl, &conf_);
  if (rc != 0) {
    mbedtls_ssl_free(&ssl);
    client.stop();
    return;
  }
  mbedtls_ssl_set_bio(&ssl, &session, bioSend, bioRecv, nullptr);

  const uint32_t deadline = millis() + 8000;
  while ((rc = mbedtls_ssl_handshake(&ssl)) != 0) {
    if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
      Serial.printf("[tls] handshake failed -0x%04x\n", static_cast<unsigned>(-rc));
      mbedtls_ssl_free(&ssl);
      client.stop();
      return;
    }
    if (!client.connected() || static_cast<int32_t>(millis() - deadline) > 0) {
      mbedtls_ssl_free(&ssl);
      client.stop();
      return;
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }

  const char* alpn = mbedtls_ssl_get_alpn_protocol(&ssl);
  Serial.printf("[tls] handshake ok sni=%s alpn=%s\n", sni != nullptr ? sni : "-",
                alpn != nullptr ? alpn : "-");

  // Read the request over the tunnel.
  char request[1024];
  size_t got = 0;
  const uint32_t readDeadline = millis() + 4000;
  while (got < sizeof(request) - 1) {
    const int n = mbedtls_ssl_read(&ssl, reinterpret_cast<unsigned char*>(request) + got,
                                   sizeof(request) - 1 - got);
    if (n > 0) {
      got += static_cast<size_t>(n);
      if (headersDone(request, got)) break;
      continue;
    }
    if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
      if (!client.connected() || static_cast<int32_t>(millis() - readDeadline) > 0) break;
      vTaskDelay(pdMS_TO_TICKS(2));
      continue;
    }
    break;
  }
  request[got] = '\0';

  char method[12] = {0};
  // /web/r?u=<percent-encoded url> needs more room than a plain page path.
  char path[1024] = {0};
  String host;
  String agent;
  if (got > 0) {
    const char* firstSpace = strchr(request, ' ');
    if (firstSpace != nullptr) {
      size_t methodLen = static_cast<size_t>(firstSpace - request);
      if (methodLen >= sizeof(method)) methodLen = sizeof(method) - 1;
      memcpy(method, request, methodLen);
      const char* targetStart = firstSpace + 1;
      const char* secondSpace = strchr(targetStart, ' ');
      size_t pathLen = secondSpace ? static_cast<size_t>(secondSpace - targetStart)
                                   : strlen(targetStart);
      if (pathLen >= sizeof(path)) pathLen = sizeof(path) - 1;
      memcpy(path, targetStart, pathLen);
    }
    host = tlsHeaderValue(request, "Host");
    agent = tlsHeaderValue(request, "User-Agent");
  }

  String hostForLog = host.length() > 0 ? host : String(sni != nullptr ? sni : "-");
  const int colon = hostForLog.indexOf(':');
  if (colon > 0) hostForLog = hostForLog.substring(0, colon);
  if (path[0] == '\0') {
    snprintf(path, sizeof(path), "/");
  }

  // Form body: the config page posts the WiFi credentials here, and /api/ai
  // posts a transcript, so the cap depends on the path.
  String body;
  const int declared = tlsHeaderValue(request, "Content-Length").toInt();
  const size_t bodyCap = String(path) == "/api/ai" ? 4096 : 512;
  if (declared > 0 && got > 0) {
    size_t want = static_cast<size_t>(declared);
    if (want > bodyCap) want = bodyCap;
    const char* sep = strstr(request, "\r\n\r\n");
    if (sep != nullptr) {
      const size_t start = static_cast<size_t>(sep - request) + 4;
      for (size_t i = start; i < got && body.length() < want; ++i) body += request[i];
    }
    const uint32_t bodyDeadline = millis() + 2500;
    while (body.length() < want && static_cast<int32_t>(millis() - bodyDeadline) < 0) {
      unsigned char chunk[256];
      const int n = mbedtls_ssl_read(&ssl, chunk, sizeof(chunk));
      if (n > 0) {
        for (int i = 0; i < n && body.length() < want; ++i) {
          body += static_cast<char>(chunk[i]);
        }
        continue;
      }
      if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
        vTaskDelay(pdMS_TO_TICKS(2));
        continue;
      }
      break;
    }
  }

  // The target may carry ?query (only /web/r uses it): the logger and the router
  // both want the bare path, so split it here once.
  String pathStr(path);
  String query;
  const int queryMark = pathStr.indexOf('?');
  if (queryMark >= 0) {
    query = pathStr.substring(queryMark + 1);
    pathStr = pathStr.substring(0, queryMark);
  }

  logRequest(hostForLog, String(method[0] ? method : "-"), pathStr, agent,
             client.remoteIP().toString());
  answer(&ssl, client, String(method[0] ? method : "GET"), hostForLog, pathStr, query, agent,
         body, tlsHeaderValue(request, "If-None-Match"));
  mbedtls_ssl_close_notify(&ssl);
  mbedtls_ssl_free(&ssl);
  client.stop();
}

void TlsPortal::logRequest(const String& host, const String& method, const String& path,
                           const String& agent, const String& peer) {
  if (log_ == nullptr) return;
  String info = method + " " + path;
  if (info.length() > 100) info = info.substring(0, 100);
  log_->add(CAP_HTTP, host, peer, TLS_PORT, info, 0, true);
  (void)agent;
}

void TlsPortal::answer(mbedtls_ssl_context* ssl, WiFiClient& client, const String& method,
                       const String& host, const String& path, const String& query,
                       const String& agent, const String& body, const String& ifNoneMatch) {
  (void)client;
  // /chat and /ai are plain-HTTP only; resolve() answers them with a redirect.
  PortalRoutes::Response out;
  PortalRoutes::resolve(method, path, query, host, agent, body, net_, log_,
                        WiFi.softAPIP().toString(), ssid_, true, out);

  // Same caching contract as the plain portal: resolve() decides, this side just
  // renders it. A 304 here saves the whole page body over TLS.
  const bool notModified = out.code == 200 && out.etag.length() > 0 &&
                           ifNoneMatch.length() > 0 && ifNoneMatch.indexOf(out.etag) >= 0;
  String cache;
  if (out.maxAge > 0) {
    cache += F("Cache-Control: public, max-age=");
    cache += String(static_cast<unsigned long>(out.maxAge));
    cache += F("\r\n");
    if (out.etag.length() > 0) {
      cache += F("ETag: ");
      cache += out.etag;
      cache += F("\r\n");
    }
  }

  String head;
  head.reserve(300);
  const bool raw = out.rawLen > 0;
  head += F("HTTP/1.1 ");
  head += String(notModified ? 304 : out.code);
  head += ' ';
  head += notModified ? "Not Modified" : out.reason;
  head += F("\r\nServer: esp32-trace\r\nContent-Type: ");
  head += out.contentType;
  head += F("\r\nContent-Length: ");
  head += String(static_cast<unsigned>(notModified ? 0 : (raw ? out.rawLen : out.body.length())));
  // Same rule as the plain portal: a handler that manages its own caching (the
  // proxy does) puts Cache-Control in extraHeader, and we do not add a second.
  head += F("\r\n");
  if (cache.length() > 0) {
    head += cache;
  } else if (out.extraHeader.indexOf("Cache-Control") < 0) {
    head += F("Cache-Control: no-store\r\n");
  }
  head += F("Connection: close\r\n");
  if (out.extraHeader.length() > 0) head += out.extraHeader;
  head += F("\r\n");

  mbedtls_ssl_write(ssl, reinterpret_cast<const unsigned char*>(head.c_str()), head.length());
  if (notModified) return;
  // Proxied images arrive as PSRAM bytes; pages as a String.
  const char* payload = raw ? out.raw : out.body.c_str();
  const size_t total = raw ? out.rawLen : out.body.length();
  size_t sent = 0;
  while (sent < total) {
    const int n = mbedtls_ssl_write(ssl, reinterpret_cast<const unsigned char*>(payload) + sent,
                                   total - sent);
    if (n <= 0) {
      if (n == MBEDTLS_ERR_SSL_WANT_WRITE || n == MBEDTLS_ERR_SSL_WANT_READ) {
        vTaskDelay(pdMS_TO_TICKS(2));
        continue;
      }
      break;
    }
    sent += static_cast<size_t>(n);
  }
}
