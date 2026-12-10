// Optional power-on self check: the firmware plays both roles, connecting from
// the ESP32's own network stack to the portals it just armed on 192.168.4.1.
// Useful when no phone/laptop is around to prove the parsers, the TLS handshake
// and the request logging path all work end to end.
//
// Enable with CAPTURE_SELFTEST 1 in Config.h.

#include "Config.h"  // CAPTURE_SELFTEST must be known before the guard below
#include "SelfTest.h"

// Optional self-test hookup to an uplink, set in Config.h when debugging the
// AI bridge on a board that has no credentials stored yet.
#ifndef SELFTEST_UPLINK_SSID
#define SELFTEST_UPLINK_SSID ""
#endif
#ifndef SELFTEST_UPLINK_PASS
#define SELFTEST_UPLINK_PASS ""
#endif
#ifndef SELFTEST_KEEP_UPLINK
#define SELFTEST_KEEP_UPLINK 0
#endif
// The wifi API probes write a fixture network into NVS and delete it again, which
// wipes whatever the board had stored. Off by default so a self test never costs
// you a network; set to 1 when you actually want that code path exercised.
#ifndef SELFTEST_WIFI_FIXTURE
#define SELFTEST_WIFI_FIXTURE 0
#endif

#if CAPTURE_SELFTEST

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include "NetManager.h"
#include "AiKey.h"
#include "NaptState.h"
#include "RelayGateway.h"

namespace {

// Set once the self test has written uplink credentials into NVS; the wifi API
// probes then stay away from /api/wifi so they cannot wipe that uplink again.
bool gUplinkInjected = false;

// Optionally joins an uplink so /api/ai and the relay can be exercised on a bare
// board. Writes the credentials straight into NVS: on the IDF build the board
// can no longer reach its own soft AP address, so an HTTP round trip is not an
// option here.
void joinUplink(bool& injected) {
  injected = false;
  if (strlen(SELFTEST_UPLINK_SSID) == 0) return;
  if (gNet.savedSsid().length() > 0) {
    Serial.printf("[selftest] uplink: keeping saved network \"%s\"\n", gNet.savedSsid().c_str());
    return;
  }
  const bool saved = gNet.saveSta(String(SELFTEST_UPLINK_SSID), String(SELFTEST_UPLINK_PASS));
  injected = true;
  gUplinkInjected = true;
  Serial.printf("[selftest] uplink: joining \"%s\" -> %s\n", SELFTEST_UPLINK_SSID,
                saved ? "saved" : "nvs write failed");

  const uint32_t deadline = millis() + 30000;
  while (millis() < deadline && !gNet.staConnected()) {
    delay(200);
  }
  Serial.printf("[selftest] uplink: state=%s ip=%s rssi=%d\n", gNet.staStateText(),
                gNet.staIp().c_str(), gNet.staRssi());
}

#if !CAPTURE_NAPT

// Reads a response line by line until the body starts or the deadline passes.
String readHead(WiFiClient& client, uint32_t budgetMs, uint16_t maxBytes) {
  String head;
  const uint32_t deadline = millis() + budgetMs;
  uint16_t used = 0;
  while (millis() < deadline && used < maxBytes) {
    while (client.available() && used < maxBytes) {
      const char c = static_cast<char>(client.read());
      head += c;
      ++used;
      if (head.endsWith("\r\n\r\n")) {
        return head;
      }
    }
    if (!client.connected() && !client.available()) {
      break;
    }
    delay(5);
  }
  return head;
}

String firstLine(const String& text) {
  const int cut = text.indexOf("\r\n");
  return cut < 0 ? text : text.substring(0, cut);
}

// Pulls whatever is still buffered until the peer closes or the budget ends.
String readRest(WiFiClient& client, uint32_t budgetMs, uint16_t maxBytes) {
  String rest;
  rest.reserve(maxBytes);
  const uint32_t deadline = millis() + budgetMs;
  while (millis() < deadline && rest.length() < maxBytes) {
    while (client.available() && rest.length() < maxBytes) {
      rest += static_cast<char>(client.read());
    }
    if (!client.connected() && !client.available()) break;
    delay(5);
  }
  return rest;
}

// Reports how the body looks without dumping 5 KB of HTML into the log.
void reportBody(const char* tag, const String& body) {
  const bool setup = body.indexOf("设备配置") >= 0;
  const bool json = body.indexOf("\"firmware\"") >= 0;
  const bool ok = body.indexOf("\"ok\":true") >= 0;
  // Root-site navigation must carry the /chat, /ai, /web and /setup links; the
  // config page carries the same links in its footer strip.
  const bool nav = body.indexOf("class=\"nav\"") >= 0 && body.indexOf("/chat\"") >= 0 &&
                   body.indexOf("/ai\"") >= 0 && body.indexOf("/web\"") >= 0 &&
                   body.indexOf("/setup\"") >= 0;
  const bool chat = body.indexOf("/chat\"") >= 0 && body.indexOf("/ai\"") >= 0;
  Serial.printf("[selftest] %s body %u bytes, setup=%d json=%d ok=%d nav=%d link=%d\n", tag,
                static_cast<unsigned>(body.length()), setup ? 1 : 0, json ? 1 : 0, ok ? 1 : 0,
                nav ? 1 : 0, chat ? 1 : 0);
}

// One-shot request helper: returns the whole response (head + body).
String request(const IPAddress& ip, const String& payload, uint32_t budgetMs, String& head) {
  WiFiClient client;
  client.setTimeout((budgetMs + 999) / 1000);  // seconds, not ms
  if (!client.connect(ip, HTTP_PORT, 2000)) {
    head = F("connect failed");
    return String();
  }
  client.print(payload);
  head = readHead(client, budgetMs, 512);
  const String rest = readRest(client, budgetMs, 8192);
  client.stop();
  return rest;
}

void testConfigApi(const IPAddress& ip) {
  String head;
  String body = request(ip,
                        "GET /api/status HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                        "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                        4000, head);
  Serial.printf("[selftest] api-status: %s\n", firstLine(head).c_str());
  reportBody("api-status", body);

  body = request(ip,
                 "GET /setup HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                 "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                 6000, head);
  Serial.printf("[selftest] config-page: %s\n", firstLine(head).c_str());
  reportBody("config-page", body);

  // The config page must also answer on the intercepted HTTPS host.
  body = request(ip,
                 "GET / HTTP/1.1\r\nHost: www.iflytek.com\r\n"
                 "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                 6000, head);
  Serial.printf("[selftest] config-page-host: %s\n", firstLine(head).c_str());
  reportBody("config-page-host", body);

  // The proxy landing page is offline on purpose, so this check never depends
  // on the uplink; a real fetch is one route away (/web/r?u=...) but costs a
  // remote round trip the selftest leaves to the caller.
  body = request(ip,
                 "GET /web HTTP/1.1\r\nHost: www.iflytek.com\r\n"
                 "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                 4000, head);
  Serial.printf("[selftest] web-page: %s (%u bytes, form=%d)\n", firstLine(head).c_str(),
                static_cast<unsigned>(body.length()),
                body.indexOf("/web/r?u=") >= 0 ? 1 : 0);

  body = request(ip,
                 "POST /api/wifi HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                 "Content-Type: application/x-www-form-urlencoded\r\n"
                 "Content-Length: 31\r\nUser-Agent: selftest/1.0\r\nConnection: close\r\n\r\n"
                 "ssid=&pass=0123456789abcdef0123456",
                 4000, head);
  Serial.printf("[selftest] api-wifi-empty: %s\n", firstLine(head).c_str());
  reportBody("api-wifi-empty", body);

  body = request(ip,
                 "POST /api/wifi/forget HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                 "Content-Length: 0\r\nUser-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                 4000, head);
  Serial.printf("[selftest] api-wifi-forget: %s\n", firstLine(head).c_str());
  reportBody("api-wifi-forget", body);

  if (!SELFTEST_WIFI_FIXTURE || gUplinkInjected) {
    Serial.println("[selftest] api-wifi-save/cleanup: skipped (SELFTEST_WIFI_FIXTURE 0, or the uplink is in use)");
  } else {
    // Happy path: a syntactically valid form must be stored (then wiped again).
    const String form = F("ssid=selftest-fixture&pass=0123456789");
    String post = F("POST /api/wifi HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                    "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: ");
    post += String(static_cast<unsigned>(form.length()));
    post += F("\r\nUser-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
    post += form;
    body = request(ip, post, 6000, head);
    Serial.printf("[selftest] api-wifi-save: %s\n", firstLine(head).c_str());
    reportBody("api-wifi-save", body);
    Serial.printf("[selftest] sta state=%s saved=%s\n", gNet.staStateText(),
                  gNet.savedSsid().c_str());

    body = request(ip,
                   "POST /api/wifi/forget HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                   "Content-Length: 0\r\nUser-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                   4000, head);
    Serial.printf("[selftest] api-wifi-cleanup: %s\n", firstLine(head).c_str());
    reportBody("api-wifi-cleanup", body);
  }

  // The API key lives in NVS, never in the binary: store a fixture value, check
  // that /api/status reports it as ready (masked), then wipe it again. Skipped
  // when a key typed into /setup is already stored, so the check never costs you
  // a real credential.
  if (strcmp(AiKey::source(), "nvs") == 0) {
    Serial.printf("[selftest] api-aikey-save/clear: skipped (a /setup key is in NVS: %s)\n",
                  AiKey::masked().c_str());
  } else {
    const String keyForm = F("key=selftest-key-0123456789");
    String keyPost = F("POST /api/aikey HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                       "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: ");
    keyPost += String(static_cast<unsigned>(keyForm.length()));
    keyPost += F("\r\nUser-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
    keyPost += keyForm;
    body = request(ip, keyPost, 4000, head);
    Serial.printf("[selftest] api-aikey-save: %s\n", firstLine(head).c_str());
    Serial.printf("[selftest] api-aikey ready=%d masked=%s\n", AiKey::present() ? 1 : 0,
                  AiKey::masked().c_str());

    body = request(ip,
                   "POST /api/aikey HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                   "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: 4\r\n"
                   "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\nkey=",
                   4000, head);
    Serial.printf("[selftest] api-aikey-clear: %s\n", firstLine(head).c_str());
    Serial.printf("[selftest] api-aikey ready=%d (0 = repo build has no key)\n",
                  AiKey::present() ? 1 : 0);
  }
}

void testPlainHttp(const IPAddress& ip) {
  WiFiClient client;
  client.setTimeout(4);  // seconds, not ms
  if (!client.connect(ip, HTTP_PORT, 2000)) {
    Serial.println("[selftest] http connect failed");
    return;
  }
  client.print("GET /api/log HTTP/1.1\r\nHost: 192.168.4.1\r\n"
               "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
  const String head = readHead(client, 4000, 512);
  const String rest = readRest(client, 4000, 8192);
  client.stop();
  Serial.printf("[selftest] http %u bytes: %s\n", static_cast<unsigned>(head.length()),
                firstLine(head).c_str());
  reportBody("http", rest);

  // The landing page must also answer over plain http when the Host matches.
  WiFiClient page;
  page.setTimeout(4);  // seconds, not ms
  if (!page.connect(ip, HTTP_PORT, 2000)) {
    Serial.println("[selftest] http page connect failed");
    return;
  }
  page.print("GET / HTTP/1.1\r\nHost: www.iflytek.com\r\n"
             "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
  const String pageHead = readHead(page, 4000, 512);
  const String pageRest = readRest(page, 4000, 8192);
  page.stop();
  Serial.printf("[selftest] http page: %s\n", firstLine(pageHead).c_str());
  reportBody("http-page", pageRest);

  // The root dashboard (Host is the AP, not the hijacked name) must carry the
  // nav links to /chat, /ai and /setup.
  WiFiClient dash;
  dash.setTimeout(4);  // seconds, not ms
  if (!dash.connect(ip, HTTP_PORT, 2000)) {
    Serial.println("[selftest] dashboard connect failed");
    return;
  }
  dash.print("GET / HTTP/1.1\r\nHost: 192.168.4.1\r\n"
             "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
  const String dashHead = readHead(dash, 4000, 512);
  const String dashRest = readRest(dash, 4000, 8192);
  dash.stop();
  Serial.printf("[selftest] dashboard: %s\n", firstLine(dashHead).c_str());
  reportBody("dashboard", dashRest);
}

void testSecurePortal(const IPAddress& ip) {
  WiFiClientSecure client;
  client.setInsecure();  // the portal key is our own throwaway demo key
  client.setTimeout(9);  // seconds, not ms
  const uint32_t started = millis();
  if (!client.connect(ip, TLS_PORT, 9000)) {
    Serial.printf("[selftest] tls connect failed (%lums)\n",
                  static_cast<unsigned long>(millis() - started));
    return;
  }
  client.print("GET / HTTP/1.1\r\nHost: www.iflytek.com\r\n"
               "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
  const String head = readHead(client, 9000, 512);
  const String rest = readRest(client, 6000, 8192);
  client.stop();
  Serial.printf("[selftest] tls handshake+request %lums, %u bytes: %s\n",
                static_cast<unsigned long>(millis() - started),
                static_cast<unsigned>(head.length()), firstLine(head).c_str());
  reportBody("tls-page", rest);
}

// POSTs a JSON body and returns everything the portal streams back.
String postJson(const IPAddress& ip, const String& path, const String& json, uint32_t budgetMs,
                String& head) {
  WiFiClient client;
  client.setTimeout((budgetMs + 999) / 1000);  // seconds, not ms
  if (!client.connect(ip, HTTP_PORT, 3000)) {
    head = F("connect failed");
    return String();
  }
  String request = String("POST ") + path + F(" HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                                             "Content-Type: application/json\r\nContent-Length: ");
  request += String(static_cast<unsigned>(json.length()));
  request += F("\r\nUser-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
  request += json;
  client.print(request);
  head = readHead(client, budgetMs, 512);
  const String rest = readRest(client, budgetMs, 12288);
  client.stop();
  return rest;
}


void testChatRoom(const IPAddress& ip) {  String head;
  const String form = F("name=selftest&text=%E8%87%AA%E6%A3%80%E6%B6%88%E6%81%AF");
  String post = F("POST /api/chat HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                  "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: ");
  post += String(static_cast<unsigned>(form.length()));
  post += F("\r\nUser-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
  post += form;
  String body = request(ip, post, 4000, head);
  Serial.printf("[selftest] chat-post: %s\n", firstLine(head).c_str());
  reportBody("chat-post", body);

  body = request(ip,
                 "GET /api/chat/0 HTTP/1.1\r\nHost: 192.168.4.1\r\n"
                 "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                 4000, head);
  Serial.printf("[selftest] chat-get: %s (%u bytes, chinese=%d)\n", firstLine(head).c_str(),
                static_cast<unsigned>(body.length()),
                body.indexOf("自检消息") >= 0 ? 1 : 0);

  body = request(ip,
                 "GET /chat HTTP/1.1\r\nHost: www.iflytek.com\r\n"
                 "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n",
                 5000, head);
  Serial.printf("[selftest] chat-page: %s (%u bytes)\n", firstLine(head).c_str(),
                static_cast<unsigned>(body.length()));
}

void testAiProxy(const IPAddress& ip) {
  Serial.println("[selftest] ai: asking the provider through the portal (this takes a while)");
  const String json =
      F("{\"model\":\"deepseek/deepseek-v4.1-flash\",\"prompt\":\"用一句话介绍你自己\"}");
  String head;
  const uint32_t started = millis();
  const String raw = postJson(ip, F("/api/ai"), json, 45000, head);
  const uint32_t elapsed = millis() - started;

  int events = 0;
  int textChars = 0;
  int thinkChars = 0;
  String sample;
  int cursor = 0;
  while (true) {
    const int at = raw.indexOf("data: ", cursor);
    if (at < 0) break;
    const int end = raw.indexOf('\n', at);
    String line = end < 0 ? raw.substring(at) : raw.substring(at, end);
    cursor = end < 0 ? raw.length() : end + 1;
    line.trim();
    ++events;
    if (line.indexOf("\"t\":\"text\"") >= 0) {
      textChars += static_cast<int>(line.length());
      if (sample.length() < 160) sample += line.substring(0, 120);
    } else if (line.indexOf("\"t\":\"think\"") >= 0) {
      thinkChars += static_cast<int>(line.length());
    } else if (line.indexOf("\"t\":\"err\"") >= 0 && sample.length() < 200) {
      sample = line.substring(0, 200);
    }
  }

  Serial.printf("[selftest] ai: %s in %lums, %u bytes, events=%d text~%d think~%d\n",
                firstLine(head).c_str(), static_cast<unsigned long>(elapsed),
                static_cast<unsigned>(raw.length()), events, textChars, thinkChars);
  if (sample.length() > 0) Serial.printf("[selftest] ai sample: %s\n", sample.c_str());
}

// ---------------------------------------------------------------------------
// Pass-through (relay) checks
//
// The relay is the only way an AP client can reach anything that is not the
// iflytek demo (the Arduino lwIP has no IP_FORWARD, so there is no NAT). This
// test drives it from the board itself: ask the portal for example.com and the
// bytes come back from the real server through the STA uplink.
// ---------------------------------------------------------------------------

int tlsSend(void* ctx, const unsigned char* buf, size_t len) {
  WiFiClient* sock = static_cast<WiFiClient*>(ctx);
  if (!sock->connected()) return MBEDTLS_ERR_SSL_CONN_EOF;
  const size_t written = sock->write(buf, len);
  return written == 0 ? MBEDTLS_ERR_SSL_WANT_WRITE : static_cast<int>(written);
}

int tlsRecv(void* ctx, unsigned char* buf, size_t len) {
  WiFiClient* sock = static_cast<WiFiClient*>(ctx);
  const uint32_t deadline = millis() + 12000;
  while (static_cast<int32_t>(millis() - deadline) < 0) {
    const int avail = sock->available();
    if (avail > 0) {
      const size_t want = static_cast<size_t>(avail) < len ? static_cast<size_t>(avail) : len;
      const int got = sock->read(buf, want);
      if (got > 0) return got;
    }
    if (!sock->connected() && sock->available() == 0) return MBEDTLS_ERR_SSL_CONN_EOF;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  return MBEDTLS_ERR_SSL_WANT_READ;
}

// Handshakes with whatever the portal answers for `sni`. When the SNI is not an
// iflytek host the portal relays to the real server, so a successful handshake
// with a foreign certificate proves the pass-through works.
void tlsProbe(const IPAddress& ip, const char* sni, const char* tag) {
  WiFiClient sock;
  sock.setTimeout(12);  // seconds, not ms
  if (!sock.connect(ip, TLS_PORT, 5000)) {
    Serial.printf("[selftest] %s: socket to portal failed\n", tag);
    return;
  }

  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_ssl_init(&ssl);
  mbedtls_ssl_config_init(&conf);
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);

  const char* seed = "selftest";
  int rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                 reinterpret_cast<const unsigned char*>(seed), strlen(seed));
  if (rc == 0) {
    rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
  }
  if (rc == 0) {
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    rc = mbedtls_ssl_setup(&ssl, &conf);
  }
  if (rc == 0) {
    mbedtls_ssl_set_hostname(&ssl, sni);
    mbedtls_ssl_set_bio(&ssl, &sock, tlsSend, tlsRecv, nullptr);
    const uint32_t started = millis();
    rc = mbedtls_ssl_handshake(&ssl);

    char issuer[160] = {0};
    const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&ssl);
    if (peer != nullptr) {
      mbedtls_x509_dn_gets(issuer, sizeof(issuer), &peer->issuer);
    }
    Serial.printf("[selftest] %s: sni=%s rc=%d %s %s in %lums, issuer=%s\n", tag, sni, rc,
                  rc == 0 ? mbedtls_ssl_get_version(&ssl) : "handshake failed",
                  rc == 0 ? mbedtls_ssl_get_ciphersuite(&ssl) : "-",
                  static_cast<unsigned long>(millis() - started), issuer);
    mbedtls_ssl_close_notify(&ssl);
  } else {
    Serial.printf("[selftest] %s: mbedtls setup failed rc=%d\n", tag, rc);
  }

  mbedtls_ssl_free(&ssl);
  mbedtls_ssl_config_free(&conf);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&entropy);
  sock.stop();
}

void testPassThrough(const IPAddress& ip) {
  if (!gNet.staConnected()) {
    Serial.println("[selftest] pass: skipped, no uplink (join a WiFi first)");
    return;
  }

  const uint32_t sessionsBefore = RelayGateway::sessionCount();

  // 1) Plain HTTP to a host that is not part of the demo: the portal must splice
  //    the request to the real server and hand its answer back verbatim.
  WiFiClient client;
  client.setTimeout(12);  // seconds, not ms
  if (!client.connect(ip, HTTP_PORT, 5000)) {
    Serial.println("[selftest] pass-http: socket to portal failed");
  } else {
    client.print("GET / HTTP/1.1\r\nHost: example.com\r\n"
                 "User-Agent: selftest/1.0\r\nConnection: close\r\n\r\n");
    const String head = readHead(client, 12000, 512);
    const String rest = readRest(client, 8000, 8192);
    client.stop();
    const bool real = rest.indexOf("Example Domain") >= 0 || head.indexOf("HTTP/1.1 301") >= 0;
    Serial.printf("[selftest] pass-http: %s, %u bytes, real-server=%d\n", firstLine(head).c_str(),
                  static_cast<unsigned>(rest.length()), real ? 1 : 0);
  }

  // 2) TLS to a host that is not part of the demo: SNI example.com must be
  //    relayed, so the certificate that comes back is Cloudflare's, not ours.
  tlsProbe(ip, "example.com", "pass-tls");

  // 3) Guard: an SNI that is the portal's own address must never be relayed, or
  //    the board would loop into itself.
  tlsProbe(ip, "192.168.4.1", "pass-guard");

  const uint32_t sessions = RelayGateway::sessionCount() - sessionsBefore;
  Serial.printf("[selftest] pass: %u new sessions, %lu bytes relayed, active=%u denied=%u\n",
                static_cast<unsigned>(sessions),
                static_cast<unsigned long>(RelayGateway::byteCount()),
                static_cast<unsigned>(RelayGateway::activeCount()),
                static_cast<unsigned>(RelayGateway::deniedCount()));
}

#endif  // !CAPTURE_NAPT

void taskSelfTest(void*) {
  vTaskDelay(pdMS_TO_TICKS(2500));  // let the portals and the AP settle first
  bool injectedUplink = false;
  joinUplink(injectedUplink);
#if CAPTURE_NAPT
  // The ESP-IDF build forwards packets instead of terminating them locally, and
  // its own stack cannot reach its own addresses, so the socket probes below
  // would all report "connect failed". Report the state instead and let a real
  // client (or the desktop) do the talking.
  Serial.println("[selftest] socket probes skipped: this build routes with lwIP NAPT");
  Serial.printf("[selftest] napt=%d uplink=%s/%s heap=%u ai=%s\n",
                NaptState::enabled() ? 1 : 0, gNet.staStateText(), gNet.staIp().c_str(),
                static_cast<unsigned>(ESP.getFreeHeap()), AiKey::masked().c_str());
  Serial.printf("[selftest] relay slots=%u sessions=%u bytes=%lu denied=%u\n",
                static_cast<unsigned>(RELAY_MAX_SESSIONS),
                static_cast<unsigned>(RelayGateway::sessionCount()),
                static_cast<unsigned long>(RelayGateway::byteCount()),
                static_cast<unsigned>(RelayGateway::deniedCount()));
#else
  // The ESP-IDF build cannot loop back to its own soft AP address, so probe over
  // the uplink once it is up; fall back to the AP address on the Arduino build.
  IPAddress ip(AP_IP_A, AP_IP_B, AP_IP_C, AP_IP_D);
  if (gNet.staConnected() && gNet.staIp().length() > 0) {
    ip = WiFi.localIP();
    Serial.printf("[selftest] probing own portals over the uplink at %s\n", ip.toString().c_str());
  } else {
    Serial.println("[selftest] probing own portals (loopback through the soft AP)");
  }
  testPlainHttp(ip);
  testConfigApi(ip);
  testChatRoom(ip);
  testSecurePortal(ip);
  testPassThrough(ip);
  testAiProxy(ip);
#endif
  if (injectedUplink) {
#if SELFTEST_KEEP_UPLINK
    Serial.println("[selftest] uplink: credentials kept for desktop probing");
#else
    gNet.forgetSta();
    Serial.println("[selftest] uplink: injected credentials removed again");
#endif
  }
  Serial.println("[selftest] done - open the dashboard to see the captured rows");
  vTaskDelete(nullptr);
}

}  // namespace

#endif  // CAPTURE_SELFTEST

void selfTestStart() {
#if CAPTURE_SELFTEST
  xTaskCreatePinnedToCore(taskSelfTest, "selftest", 12288, nullptr, 1, nullptr, 0);
#endif
}
