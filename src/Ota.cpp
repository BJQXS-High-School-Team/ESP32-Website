#include "Ota.h"

#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

#include "Config.h"
#include "BuildStamp.h"

#if __has_include("Secrets.h")
#include "Secrets.h"
#endif
#ifndef SECRET_BOARD_KEY
#define SECRET_BOARD_KEY ""
#endif

namespace {

// The partition we booted from, e.g. "app0"; filled lazily so statusJson() works
// even before the first update.
char gRunning[24] = "";
const char* kNone = "none";

void fillRunning() {
  if (gRunning[0] != '\0') return;
  const esp_partition_t* part = esp_ota_get_running_partition();
  snprintf(gRunning, sizeof(gRunning), "%s", part != nullptr ? part->label : "?");
}

size_t slotBytes() {
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  return next != nullptr ? next->size : 0;
}

String hexOf(const uint8_t* digest, size_t len) {
  static const char* kHex = "0123456789abcdef";
  String out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out += kHex[digest[i] >> 4];
    out += kHex[digest[i] & 0x0f];
  }
  return out;
}

// Reads one CRLF/LF terminated line into `line`. False on timeout.
bool readLine(WiFiClient* client, String& line, uint32_t deadline) {
  line = "";
  while (millis() < deadline) {
    if (!client->available()) {
      delay(1);
      continue;
    }
    const int c = client->read();
    if (c < 0) continue;
    if (c == '\n') {
      if (line.endsWith("\r")) line.remove(line.length() - 1);
      return true;
    }
    if (line.length() > 1024) return false;
    line += static_cast<char>(c);
  }
  return false;
}

bool readFully(WiFiClient* client, uint8_t* buf, size_t want, uint32_t deadline, uint32_t idleMs) {
  size_t got = 0;
  uint32_t lastProgress = millis();
  while (got < want) {
    if (client->available()) {
      const int n = client->read(buf + got, want - got);
      if (n > 0) {
        got += static_cast<size_t>(n);
        lastProgress = millis();
        continue;
      }
    }
    if (millis() >= deadline) return false;
    if (!client->connected() && client->available() == 0) return false;
    if (millis() - lastProgress >= idleMs) return false;
    delay(2);
  }
  return true;
}

}  // namespace

namespace Ota {

const char* runningPartition() {
  fillRunning();
  return gRunning;
}

const char* buildVersion() {
  const esp_app_desc_t* desc = esp_ota_get_app_description();
  return desc != nullptr ? desc->version : "?";
}

String statusJson() {
  fillRunning();
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  String out;
  out.reserve(360);
  out += F("{\"running\":\"");
  out += running != nullptr ? running->label : "?";
  out += F("\",\"version\":\"");
  out += buildVersion();
  out += F("\",\"slot_bytes\":");
  out += String(static_cast<unsigned>(running != nullptr ? running->size : 0));
  out += F(",\"next_slot\":\"");
  out += next != nullptr ? next->label : kNone;
  out += F("\",\"next_bytes\":");
  out += String(static_cast<unsigned>(next != nullptr ? next->size : 0));
  out += F(",\"free_heap\":");
  out += String(ESP.getFreeHeap());
  out += F(",\"build\":\"" BUILD_STAMP "\"}");
  return out;
}

bool begin(size_t total) {
  if (total == 0) return false;
  const size_t slot = slotBytes();
  if (slot > 0 && total > slot) {
    Serial.printf("[ota] image %u B does not fit the %u B slot\n",
                  static_cast<unsigned>(total), static_cast<unsigned>(slot));
    return false;
  }
  if (!Update.begin(total)) {
    Serial.printf("[ota] Update.begin(%u) failed: %s\n", static_cast<unsigned>(total),
                  Update.errorString());
    return false;
  }
  Serial.printf("[ota] writing %u B into the inactive slot\n", static_cast<unsigned>(total));
  return true;
}

bool writeChunk(const uint8_t* data, size_t len) {
  const size_t wrote = Update.write(const_cast<uint8_t*>(data), len);
  if (wrote != len) {
    Serial.printf("[ota] short write %u/%u: %s\n", static_cast<unsigned>(wrote),
                  static_cast<unsigned>(len), Update.errorString());
    return false;
  }
  return true;
}

bool finish(String& err) {
  if (!Update.end(true)) {
    err = Update.errorString();
    Serial.printf("[ota] Update.end failed: %s\n", err.c_str());
    Update.abort();
    return false;
  }
  Serial.printf("[ota] %u B committed; reboot to boot it\n",
                static_cast<unsigned>(Update.size()));
  return true;
}

void abort() { Update.abort(); }

uint32_t gRebootAt = 0;

void scheduleReboot(uint32_t delayMs) { gRebootAt = millis() + delayMs; }

bool rebootDue() { return gRebootAt != 0 && static_cast<int32_t>(millis() - gRebootAt) >= 0; }

bool pullUrl(const String& url, const String& expectSha, String& err, size_t& written) {
  written = 0;
  if (WiFi.status() != WL_CONNECTED) {
    err = "upstream is down";
    return false;
  }
  String rest = url;
  bool tls = true;
  if (rest.startsWith("https://")) {
    rest = rest.substring(8);
  } else if (rest.startsWith("http://")) {
    rest = rest.substring(7);
    tls = false;
  } else {
    err = "only http/https urls";
    return false;
  }
  const int slash = rest.indexOf('/');
  String authority = slash < 0 ? rest : rest.substring(0, slash);
  const String path = slash < 0 ? String("/") : rest.substring(slash);
  uint16_t port = tls ? 443 : 80;
  const int colon = authority.lastIndexOf(':');
  if (colon > 0) {
    port = static_cast<uint16_t>(authority.substring(colon + 1).toInt());
    authority = authority.substring(0, colon);
  }
  if (authority.isEmpty() || path.isEmpty()) {
    err = "url has no host or path";
    return false;
  }

  WiFiClient plain;
  WiFiClientSecure secure;
  WiFiClient* client = tls ? static_cast<WiFiClient*>(&secure) : &plain;
  if (tls) {
    secure.setInsecure();
    secure.setHandshakeTimeout(15);
  }
  if (!client->connect(authority.c_str(), port)) {
    err = String("cannot reach ") + authority;
    return false;
  }
  client->setTimeout(1);  // seconds, not ms

  const uint32_t deadline = millis() + OTA_TIMEOUT_MS;
  String req;
  req.reserve(240);
  req += F("GET ");
  req += path;
  req += F(" HTTP/1.1\r\nHost: ");
  req += authority;
  req += F("\r\nUser-Agent: ESP32-TRACE-OTA/1.0\r\nAccept: application/octet-stream\r\n");
#if 1
  // The relay hands the firmware out behind the same X-Board-Key as the pages.
  req += F("X-Board-Key: ");
  req += SECRET_BOARD_KEY;
  req += F("\r\n");
#endif
  req += F("Connection: close\r\n\r\n");
  client->print(req);

  String line;
  if (!readLine(client, line, deadline)) {
    err = "no status line";
    client->stop();
    return false;
  }
  const int firstSpace = line.indexOf(' ');
  int status = firstSpace > 0 ? line.substring(firstSpace + 1).toInt() : 0;
  size_t declared = 0;
  bool chunked = false;
  bool sawEnd = false;
  while (readLine(client, line, deadline)) {
    if (line.isEmpty()) {
      sawEnd = true;
      break;
    }
    const int colonAt = line.indexOf(':');
    if (colonAt < 0) continue;
    String name = line.substring(0, colonAt);
    name.toLowerCase();
    String value = line.substring(colonAt + 1);
    value.trim();
    if (name == "content-length") {
      declared = static_cast<size_t>(value.toInt());
    } else if (name == "transfer-encoding" && value.indexOf("chunked") >= 0) {
      chunked = true;
    }
  }
  if (!sawEnd) {
    err = "headers truncated";
    client->stop();
    return false;
  }
  if (status != 200) {
    err = String("server said ") + status;
    client->stop();
    return false;
  }
  if (chunked) {
    // nginx serves static files with Content-Length; a chunked firmware would be
    // a proxy in between, and those are out of scope here.
    err = "chunked firmware is not supported";
    client->stop();
    return false;
  }
  if (declared == 0) {
    err = "no Content-Length";
    client->stop();
    return false;
  }
  if (!Ota::begin(declared)) {
    err = "Update.begin refused the image (slot too small?)";
    client->stop();
    return false;
  }

  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts_ret(&sha, 0);

  uint8_t buf[2048];
  bool ok = true;
  while (written < declared) {
    const size_t want = declared - written < sizeof(buf) ? declared - written : sizeof(buf);
    if (!readFully(client, buf, want, deadline, OTA_IDLE_MS)) {
      err = "download stalled";
      ok = false;
      break;
    }
    mbedtls_sha256_update_ret(&sha, buf, want);
    if (!Ota::writeChunk(buf, want)) {
      err = "flash write failed";
      ok = false;
      break;
    }
    written += want;
  }
  client->stop();

  uint8_t digest[32];
  mbedtls_sha256_finish_ret(&sha, digest);
  mbedtls_sha256_free(&sha);

  if (!ok) {
    Update.abort();
    return false;
  }
  if (!expectSha.isEmpty()) {
    const String got = hexOf(digest, sizeof(digest));
    if (!got.equalsIgnoreCase(expectSha)) {
      err = String("sha256 mismatch: got ") + got;
      Update.abort();
      return false;
    }
    Serial.printf("[ota] sha256 ok (%s)\n", got.c_str());
  }
  return Ota::finish(err);
}

}  // namespace Ota
