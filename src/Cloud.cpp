#include "Cloud.h"

#include "http_core.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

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

// 一个连接发多个请求。
//
// 云端本来就允许复用：cloud/service.py:759 说的是 HTTP/1.1，:819 每条响应都带
// Content-Length。以前这里每条请求都自己写 `Connection: close`，于是一次同步
// 上百个对象就是上百次 TLS 握手 —— 服务器那边一次握手 5 s 量级，比少留 40 KB
// 会话内存贵得多。
//
// 复用的前提是"正文边界确定"。判这件事的函数在 protocol/http_core.c，全是字符串
// 规矩，宿主上把边角情况都试过了（tests/host/http_core_test.cpp）；这里只管会话。
//
// 会话是全局一份，而云端请求来自两个任务：HTTP 任务（/api/cloud/* 的路由）和
// `cloud` 任务（CloudSync::poll() 的定时同步）。一开始以为"同步阻塞调用只在一个
// 任务里跑"，那是错的 —— 两个任务同时进来，会把两条 TLS 记录交错写进同一个
// WiFiClientSecure，症状是"偶尔回一段看不懂的东西"或者干脆卡住。所以整段请求
// 用一把互斥锁串起来；锁在 Cloud::begin() 里创建（开机单任务时），不在请求路径上
// 惰性创建（两个任务同时首次进来会各建一把，谁都保护不了谁）。
WiFiClientSecure gSession;
bool gSessionOpen = false;
uint32_t gSessionAt = 0;  // millis() when the last response ended
String gSessionAuth;      // 这个连接是按谁的身份建的（令牌换了就不能接着用）
constexpr size_t kHeaderCap = 2048;
SemaphoreHandle_t gLock = nullptr;

// 拿不到锁就一直等：云端请求本来就是要等网络的，排队不会让谁变慢，
// 只会让"两个任务抢同一个连接"变成"一个接一个用"。
struct RequestLock {
  RequestLock() {
    if (gLock != nullptr) xSemaphoreTake(gLock, portMAX_DELAY);
  }
  ~RequestLock() {
    if (gLock != nullptr) xSemaphoreGive(gLock);
  }
};

void sessionDrop() {
  if (gSessionOpen) gSession.stop();
  gSessionOpen = false;
  gSessionAuth = "";
}

bool request(const char* method, const String& path, const char* body, size_t len, PsramString& resp,
             int& status, String& err, const char* auth = nullptr, const char* ctype = nullptr) {
  status = 0;
  err = "";
  RequestLock held;  // 两个任务共用一条连接，见 gLock 上面那段注释

  // 请求头只拼一次：复用失败要重发，重发的还是这一份。
  String head;
  head.reserve(260);
  head += method;
  head += ' ';
  head += path;
  head += F(" HTTP/1.1\r\nHost: " CLOUD_HOST "\r\n");
  // 页面中继用共享的 X-Board-Key（那份 key 编译在每一块板子里，只够读公开页面）；
  // 同步/备份用按设备签发的令牌，可以在服务器上单独吊销，不牵连别人。
  String identity;
  if (auth != nullptr && auth[0] != '\0') {
    identity = String(auth);
    head += F("X-Device-Token: ");
    head += auth;
    head += F("\r\n");
  } else {
    identity = keyHeader();
    head += F("X-Board-Key: ");
    head += keyHeader();
    head += F("\r\n");
  }
  // 注意：这一行开头不能有 "\r\n" —— 那会提前结束头部，后面的 Content-Length
  // 会被当成正文的一部分，服务器收到的是一个"声明里没有正文"的请求（实测
  // 云端因此一直回 400 正文是空的）。
  head += F("Accept: */*\r\nAccept-Encoding: identity\r\nUser-Agent: ESP32-TRACE/1.0\r\n");
  if (len > 0 || strcmp(method, "PUT") == 0) {
    head += F("Content-Type: ");
    head += (ctype != nullptr && ctype[0] != '\0') ? ctype : "text/html; charset=utf-8";
    head += F("\r\nContent-Length: ");
    head += String(static_cast<unsigned>(len));
    head += F("\r\n");
  }
  head += F("\r\n");

  for (int attempt = 0; attempt < 3; ++attempt) {
    const bool wantReuse = gSessionOpen && gSessionAuth == identity && gSession.connected() &&
                           static_cast<uint32_t>(millis() - gSessionAt) <
                               static_cast<uint32_t>(CLOUD_KEEPALIVE_S) * 1000u;
    if (!wantReuse) {
      sessionDrop();
      gSession.setInsecure();
      gSession.setTimeout(CLOUD_TIMEOUT_MS / 1000);
      gSession.setHandshakeTimeout(15);
      if (!gSession.connect(CLOUD_HOST, CLOUD_PORT, CLOUD_TIMEOUT_MS)) {
        err = String(F("连不上 ")) + CLOUD_HOST;
        return false;
      }
      gSessionOpen = true;
      gSessionAuth = identity;
      // 刚连上也算"刚刚用过"：不然一个连上就失败的请求会让 gSessionAt 停在 0，
      // idle() 立刻把它当成空闲几十分钟的连接关掉（日志里的 idle 数也会很离谱）。
      gSessionAt = millis();
    }

    resp.clear();
    status = 0;
    bool sawStatus = false;  // 这一轮到底收没收到状态行：决定失败后还敢不敢重试
    const uint32_t deadline = millis() + CLOUD_TIMEOUT_MS;
    String line;
    auto readLine = [&](String& out) -> bool {
      out = "";
      while (static_cast<int32_t>(millis() - deadline) < 0) {
        while (gSession.available()) {
          const char c = static_cast<char>(gSession.read());
          if (c == '\n') {
            if (!out.isEmpty() && out[out.length() - 1] == '\r') out.remove(out.length() - 1);
            return true;
          }
          if (out.length() < 512) out += c;
        }
        if (!gSession.connected() && !gSession.available()) return false;
        vTaskDelay(pdMS_TO_TICKS(2));
      }
      return false;
    };

    bool ok = true;
    // 一个 TLS write 只吃下记录缓冲那么多，48 KB 的页面要分块喂，否则服务器
    // 一直在等剩下的正文、永远不回答。
    if (!gSession.print(head)) {
      err = F("发请求失败");
      ok = false;
    }
    size_t sent = 0;
    while (ok && sent < len) {
      const size_t n = gSession.write(reinterpret_cast<const uint8_t*>(body) + sent, len - sent);
      if (n == 0) {
        err = F("传页面失败");
        ok = false;
      } else {
        sent += n;
      }
    }

    // 状态行和头部，同时抄一份给 http_may_keep_alive() 判能不能接着用。
    String headText;
    headText.reserve(220);
    if (ok) {
      if (!readLine(line) || line.length() < 12) {
        err = F("服务器没有响应");
        ok = false;
      } else {
        const int sp = line.indexOf(' ');
        status = sp > 0 ? line.substring(sp + 1, sp + 4).toInt() : 0;
        sawStatus = true;
        headText += line;
        headText += F("\r\n");
        while (readLine(line) && !line.isEmpty()) {
          if (headText.length() + line.length() < kHeaderCap) {
            headText += line;
            headText += F("\r\n");
          }
        }
        headText += F("\r\n");
      }
    }

    // 正文：Content-Length 就照长度读，chunked 照块读，都没有就读到断开。
    if (ok) {
      bool chunked = false;
      size_t declared = 0;
      const bool keep = http_may_keep_alive(headText.c_str(), headText.length(), &chunked, &declared);
      bool whole = false;
      if (chunked) {
        while (true) {
          if (!readLine(line)) break;
          const int semi = line.indexOf(';');
          const long chunk = strtol((semi >= 0 ? line.substring(0, semi) : line).c_str(), nullptr, 16);
          if (chunk <= 0) break;
          size_t left = static_cast<size_t>(chunk);
          while (left > 0 && static_cast<int32_t>(millis() - deadline) < 0) {
            if (!gSession.available()) {
              if (!gSession.connected()) break;
              vTaskDelay(pdMS_TO_TICKS(2));
              continue;
            }
            char buf[256];
            const int n =
                gSession.read(reinterpret_cast<uint8_t*>(buf), left < sizeof(buf) ? left : sizeof(buf));
            if (n <= 0) break;
            if (resp.length() + static_cast<size_t>(n) > CLOUD_MAX_BYTES) break;
            resp.append(buf, static_cast<size_t>(n));
            left -= static_cast<size_t>(n);
          }
          readLine(line);  // 块尾的 CRLF
        }
        whole = false;  // 块尾的 trailer 我们没读，连接不能复用
      } else {
        // keep 为真已经蕴含"这条响应有 Content-Length 且不是 chunked"（见 http_may_keep_alive），
        // 所以正文边界是已知的：按 declared 读，一个字节不多等。以前这里写 declared == 0 就
        // 一直读到断开，于是 Content-Length: 0 的空正文会白等四秒、还把会话丢掉；
        // 空正文也是完整正文，照样可以接着用这条连接。
        const bool known = keep;
        size_t got = 0;
        while (!known || got < declared) {
          if (static_cast<int32_t>(millis() - deadline) >= 0) break;
          if (!gSession.available()) {
            if (!gSession.connected()) break;
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
          }
          char buf[256];
          const int n = gSession.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
          if (n <= 0) break;
          if (resp.length() + static_cast<size_t>(n) > CLOUD_MAX_BYTES) break;
          resp.append(buf, static_cast<size_t>(n));
          got += static_cast<size_t>(n);
        }
        whole = known && got == declared;
      }

      if (keep && whole) {
        gSessionAt = millis();  // 留着，下一个请求接在这条连接上
      } else {
        sessionDrop();
      }
    } else {
      sessionDrop();
    }

    if (ok) return true;
    if (!wantReuse) return false;
    // 复用失败：对端多半已经把这条空闲连接关掉了，换一条新的再试一次（最多三轮）。
    // 但只在"一个响应字节都没收到"时才敢重试——收到状态行之后再断，服务端可能已经把
    // 请求做完了，重试会让它做第二遍（创建备份这类 POST 不是幂等的），那种情况宁可报错。
    if (sawStatus) return false;
  }
  if (err.isEmpty()) err = F("服务器没有响应");
  return false;
}

String pagePath(const String& name) {
  String path = CLOUD_PAGES_PATH;
  path += '/';
  path += name;
  return path;
}
}  // namespace

namespace Cloud {
// 开机调一次（main.cpp 的 setup 里，此时只有 init 任务在跑）：建那把
// 串行化云端请求的互斥锁。放这里而不是惰性创建，是因为惰性创建时两个
// 任务可能各建一把，之后就谁也保护不了谁。
void begin() {
  if (gLock == nullptr) gLock = xSemaphoreCreateMutex();
}

// 空闲的会话要放掉：见 include/Cloud.h 里 idle() 上面那段（四十多 KB 内部堆）。
// 判"空闲"用 gSessionAt，它既是"上一个响应结束的时刻"，也是"刚连上的时刻"
// —— request() 在 connect 成功之后会把它也设一次。
void idle() {
  if (!gSessionOpen) return;
  // 有请求在跑就别插队：那条请求正握着这条连接，关掉它等于把响应撕了。
  const bool locked = gLock != nullptr && xSemaphoreTake(gLock, 0) == pdTRUE;
  if (gLock != nullptr && !locked) return;
  const bool stale = !gSession.connected() ||
                     static_cast<uint32_t>(millis() - gSessionAt) >=
                         static_cast<uint32_t>(CLOUD_KEEPALIVE_S) * 1000u;
  if (stale) {
    const uint32_t before = ESP.getFreeHeap();
    const uint32_t idleFor = static_cast<uint32_t>(millis() - gSessionAt);
    sessionDrop();
    Serial.printf("[cloud] session closed after %u ms idle, heap %u -> %u\n",
                  static_cast<unsigned>(idleFor), static_cast<unsigned>(before),
                  static_cast<unsigned>(ESP.getFreeHeap()));
  }
  if (locked) xSemaphoreGive(gLock);
}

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
