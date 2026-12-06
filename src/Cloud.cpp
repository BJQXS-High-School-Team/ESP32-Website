#include "Cloud.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "Config.h"
#include "PortalPages.h"
#include "PsramJson.h"

#if __has_include("Secrets.h")
#include "Secrets.h"
#endif

#ifndef SECRET_BOARD_KEY
#define SECRET_BOARD_KEY ""
#endif

#ifndef SECRET_CLOUD_DEVICE_TOKEN
#define SECRET_CLOUD_DEVICE_TOKEN ""
#endif

namespace {
String gErr;
String keyHeader() { return String(SECRET_BOARD_KEY); }

// One request, one connection. The relay answers in well under a second, so the
// keep-alive we would save is not worth the extra ~40 KB of a warm TLS session.
bool request(const char* method, const String& path, const char* body, size_t len, PsramString& resp,
             int& status, String& err, const char* auth = nullptr, const char* ctype = nullptr) {
  status = 0;
  err = "";
  WiFiClientSecure client;
  client.setInsecure();
  client.setTimeout(CLOUD_TIMEOUT_MS / 1000);
  client.setHandshakeTimeout(15);
  if (!client.connect(CLOUD_HOST, CLOUD_PORT, CLOUD_TIMEOUT_MS)) {
    err = String(F("连不上 ")) + CLOUD_HOST;
    return false;
  }
  String head;
  head.reserve(220);
  head += method;
  head += ' ';
  head += path;
  head += F(" HTTP/1.1\r\nHost: " CLOUD_HOST "\r\n");
  // 页面中继用共享的 X-Board-Key（那份 key 编译在每一块板子里，只够读公开页面）；
  // 同步/备份用按设备签发的令牌，可以在服务器上单独吊销，不牵连别人。
  if (auth != nullptr && auth[0] != '\0') {
    head += F("X-Device-Token: ");
    head += auth;
    head += F("\r\n");
  } else {
    head += F("X-Board-Key: ");
    head += keyHeader();
    head += F("\r\n");
  }
  // 注意：这一行开头不能有 "\r\n" —— 那会提前结束头部，后面的 Content-Length
  // 会被当成正文的一部分，服务器收到的是一个"声明里没有正文"的请求（实测
  // 云端因此一直回 400 正文是空的）。
  head += F("Accept: */*\r\nAccept-Encoding: identity\r\nUser-Agent: ESP32-TRACE/1.0\r\nConnection: close\r\n");
  if (len > 0 || strcmp(method, "PUT") == 0) {
    head += F("Content-Type: ");
    head += (ctype != nullptr && ctype[0] != '\0') ? ctype : "text/html; charset=utf-8";
    head += F("\r\nContent-Length: ");
    head += String(static_cast<unsigned>(len));
    head += F("\r\n");
  }
  head += F("\r\n");
  if (!client.print(head)) {
    err = F("发请求失败");
    client.stop();
    return false;
  }
  // A single TLS write only takes as much as the record buffer allows and
  // returns the short count, so a 48 KB page has to be fed in pieces or the
  // server sits waiting for the rest of the body and never answers.
  size_t sent = 0;
  while (sent < len) {
    const size_t n = client.write(reinterpret_cast<const uint8_t*>(body) + sent, len - sent);
    if (n == 0) {
      err = F("传页面失败");
      client.stop();
      return false;
    }
    sent += n;
  }

  // Status line, then headers (we only need Content-Length / chunked), then body.
  String line;
  const uint32_t deadline = millis() + CLOUD_TIMEOUT_MS;
  auto readLine = [&](String& out) -> bool {
    out = "";
    while (static_cast<int32_t>(millis() - deadline) < 0) {
      while (client.available()) {
        const char c = static_cast<char>(client.read());
        if (c == '\n') {
          if (!out.isEmpty() && out[out.length() - 1] == '\r') out.remove(out.length() - 1);
          return true;
        }
        if (out.length() < 512) out += c;
      }
      if (!client.connected() && !client.available()) return false;
      vTaskDelay(pdMS_TO_TICKS(2));
    }
    return false;
  };
  if (!readLine(line) || line.length() < 12) {
    err = F("服务器没有响应");
    client.stop();
    return false;
  }
  const int sp = line.indexOf(' ');
  status = sp > 0 ? line.substring(sp + 1, sp + 4).toInt() : 0;
  bool chunked = false;
  size_t declared = 0;
  while (readLine(line) && !line.isEmpty()) {
    if (line.startsWith(F("Transfer-Encoding:")) && line.indexOf(F("chunked")) > 0) chunked = true;
    if (line.startsWith(F("Content-Length:"))) declared = static_cast<size_t>(line.substring(15).toInt());
  }

  // Body: either exact Content-Length or chunked. Both write into PSRAM, and both
  // bail out at CLOUD_MAX_BYTES so a surprise 200 MB answer cannot eat the heap.
  if (chunked) {
    while (true) {
      if (!readLine(line)) break;
      const int semi = line.indexOf(';');
      const long chunk = strtol((semi >= 0 ? line.substring(0, semi) : line).c_str(), nullptr, 16);
      if (chunk <= 0) break;
      size_t left = static_cast<size_t>(chunk);
      while (left > 0 && static_cast<int32_t>(millis() - deadline) < 0) {
        if (!client.available()) {
          if (!client.connected()) break;
          vTaskDelay(pdMS_TO_TICKS(2));
          continue;
        }
        char buf[256];
        const int n = client.read(reinterpret_cast<uint8_t*>(buf), left < sizeof(buf) ? left : sizeof(buf));
        if (n <= 0) break;
        if (resp.length() + static_cast<size_t>(n) > CLOUD_MAX_BYTES) break;
        resp.append(buf, static_cast<size_t>(n));
        left -= static_cast<size_t>(n);
      }
      readLine(line);  // trailing CRLF of the chunk
    }
  } else {
    size_t got = 0;
    while (declared == 0 || got < declared) {
      if (static_cast<int32_t>(millis() - deadline) >= 0) break;
      if (!client.available()) {
        if (!client.connected()) break;
        vTaskDelay(pdMS_TO_TICKS(2));
        continue;
      }
      char buf[256];
      const int n = client.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
      if (n <= 0) break;
      if (resp.length() + static_cast<size_t>(n) > CLOUD_MAX_BYTES) break;
      resp.append(buf, static_cast<size_t>(n));
      got += static_cast<size_t>(n);
    }
  }
  client.stop();
  return true;
}

String pagePath(const String& name) {
  String path = CLOUD_PAGES_PATH;
  path += '/';
  path += name;
  return path;
}
}  // namespace

namespace Cloud {
bool configured() { return keyHeader().length() >= 16; }

bool list(Item* out, size_t max, size_t& count, String& err) {
  count = 0;
  if (!configured()) {
    err = F("没配 X-Board-Key（include/Secrets.h 里的 SECRET_BOARD_KEY）");
    return false;
  }
  PsramString resp;
  int status = 0;
  if (!request("GET", CLOUD_PAGES_PATH, nullptr, 0, resp, status, err)) return false;
  if (status != 200) {
    err = String(F("服务器回 ")) + String(status);
    return false;
  }
  PsramJson::Span span;
  if (!PsramJson::containerSpan(resp.c_str(), resp.length(), "\"pages\"", span)) {
    err = F("服务器没给 pages 字段");
    return false;
  }
  PsramJson::Span items[CLOUD_LIST_MAX];
  size_t n = PsramJson::objectSpans(resp.c_str() + span.start, span.length, items, CLOUD_LIST_MAX);
  for (size_t i = 0; i < n && count < max; ++i) {
    const char* base = resp.c_str() + span.start + items[i].start;
    const size_t blen = items[i].length;
    PsramString name;
    if (!PsramJson::stringValue(base, blen, "\"name\"", name)) continue;
    long bytes = 0;
    long updated = 0;
    PsramJson::numberValue(base, blen, "\"bytes\"", bytes);
    PsramJson::numberValue(base, blen, "\"updated\"", updated);
    out[count].name = String(name.c_str());
    out[count].bytes = static_cast<size_t>(bytes > 0 ? bytes : 0);
    out[count].updated = static_cast<uint32_t>(updated > 0 ? updated : 0);
    ++count;
  }
  return true;
}

bool pull(const String& name, PsramString& out, String& err) {
  if (!configured()) {
    err = F("没配 X-Board-Key");
    return false;
  }
  int status = 0;
  if (!request("GET", pagePath(name), nullptr, 0, out, status, err)) return false;
  if (status == 404) {
    err = F("服务器上没有这个名字");
    return false;
  }
  if (status != 200) {
    err = String(F("服务器回 ")) + String(status);
    return false;
  }
  return true;
}

bool push(const String& name, const char* html, size_t len, String& err) {
  if (!configured()) {
    err = F("没配 X-Board-Key");
    return false;
  }
  if (len > CLOUD_MAX_BYTES) {
    err = String(F("页面太大了（上限 ")) + String(CLOUD_MAX_BYTES / 1024) + F(" KB）");
    return false;
  }
  PsramString resp;
  int status = 0;
  if (!request("PUT", pagePath(name), html, len, resp, status, err)) return false;
  if (status != 200) {
    err = String(F("服务器回 ")) + String(status) + F("：") + String(resp.c_str());
    return false;
  }
  return true;
}

bool drop(const String& name, String& err) {
  if (!configured()) {
    err = F("没配 X-Board-Key");
    return false;
  }
  PsramString resp;
  int status = 0;
  if (!request("DELETE", pagePath(name), nullptr, 0, resp, status, err)) return false;
  if (status != 200) {
    err = String(F("服务器回 ")) + String(status);
    return false;
  }
  return true;
}

bool search(const String& query, int count, PsramString& out, String& err) {
  if (!configured()) {
    err = F("没配 X-Board-Key");
    return false;
  }
  String path = F("/api/search?q=");
  for (size_t i = 0; i < query.length(); ++i) {
    const char c = query[i];
    if (isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.') {
      path += c;
    } else {
      char esc[4];
      snprintf(esc, sizeof(esc), "%%%02X", static_cast<unsigned char>(c));
      path += esc;
    }
  }
  path += F("&n=");
  path += String(count);
  int status = 0;
  if (!request("GET", path, nullptr, 0, out, status, err)) return false;
  if (status != 200) {
    err = String(F("服务器回 ")) + String(status);
    return false;
  }
  return true;
}

bool fwLatest(String& version, String& url, String& sha, size_t& bytes, String& err) {
  if (!configured()) {
    err = F("没配 X-Board-Key");
    return false;
  }
  String path = F(OTA_FW_PATH "?env=" OTA_FW_ENV);
  PsramString resp;
  int status = 0;
  if (!request("GET", path, nullptr, 0, resp, status, err)) return false;
  if (status == 404) {
    err = F("仓库里还没有这个环境的固件");
    return false;
  }
  if (status != 200) {
    err = String(F("服务器回 ")) + String(status);
    return false;
  }
  PsramString value;
  if (!PsramJson::stringValue(resp.c_str(), resp.length(), "\"version\"", value)) {
    err = F("服务器没给版本号");
    return false;
  }
  version = String(value.c_str(), value.length());
  value.clear();
  if (PsramJson::stringValue(resp.c_str(), resp.length(), "\"url\"", value)) {
    url = String(value.c_str(), value.length());
  } else {
    url = "";
  }
  value.clear();
  if (PsramJson::stringValue(resp.c_str(), resp.length(), "\"sha256\"", value)) {
    sha = String(value.c_str(), value.length());
  } else {
    sha = "";
  }
  long size = 0;
  bytes = PsramJson::numberValue(resp.c_str(), resp.length(), "\"bytes\"", size)
              ? static_cast<size_t>(size)
              : 0;
  if (url.isEmpty()) {
    err = F("服务器没给下载地址");
    return false;
  }
  return true;
}

bool fwReport(const String& version, bool ok, const String& message, String& err) {
  if (!configured()) {
    err = F("没配 X-Board-Key");
    return false;
  }
  String body = F("{\"device\":\"");
  body += WiFi.macAddress();
  body += F("\",\"env\":\"" OTA_FW_ENV "\",\"version\":\"");
  body += version;
  body += F("\",\"ok\":");
  body += ok ? F("true") : F("false");
  body += F(",\"message\":\"");
  body += PortalPages::jsonEscape(message);
  body += F("\"}");
  PsramString resp;
  int status = 0;
  if (!request("POST", "/api/fw/result", body.c_str(), body.length(), resp, status, err)) return false;
  if (status != 200) {
    err = String(F("服务器回 ")) + String(status);
    return false;
  }
  return true;
}
// ---- device-token calls to the cloud API -----------------------------------
//
// 一个请求一个连接：云端的回答通常在几百毫秒内，省下的 keep-alive 抵不上一个
// 热 TLS 会话占的约 40 KB。
namespace {
String deviceToken() { return String(SECRET_CLOUD_DEVICE_TOKEN); }

bool apiRequest(const char* method, const String& path, const char* body, size_t len,
                PsramString& out, int& status, String& err) {
  out.clear();
  status = 0;
  if (deviceToken().length() < 32) {
    err = F("没配设备令牌（include/Secrets.h 里的 SECRET_CLOUD_DEVICE_TOKEN）");
    return false;
  }
  return request(method, path, body, len, out, status, err, SECRET_CLOUD_DEVICE_TOKEN,
                 "application/octet-stream");
}
}  // namespace

bool apiConfigured() { return deviceToken().length() >= 32; }

bool apiGet(const String& path, PsramString& out, int& status, String& err) {
  return apiRequest("GET", path, nullptr, 0, out, status, err);
}

bool apiPut(const String& path, const char* body, size_t len, PsramString& out, int& status,
            String& err) {
  return apiRequest("PUT", path, body, len, out, status, err);
}

bool apiPost(const String& path, const char* body, size_t len, PsramString& out, int& status,
             String& err) {
  return apiRequest("POST", path, body, len, out, status, err);
}

bool apiDelete(const String& path, PsramString& out, int& status, String& err) {
  return apiRequest("DELETE", path, nullptr, 0, out, status, err);
}
}  // namespace Cloud
