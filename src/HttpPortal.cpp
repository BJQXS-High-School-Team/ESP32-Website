#include "HttpPortal.h"

#include "ImageStore.h"
#include "Ota.h"

#include <esp_heap_caps.h>
#include <string.h>

#include "NetBinding.h"

#include "Config.h"
#include "appdata_core.h"
#include "AgentLoop.h"
#include "AgentSession.h"
#include "AgentServer.h"
#include "AiServer.h"
#include "EventServer.h"
#include "PortalPages.h"
#include "PortalRoutes.h"
#include "Cloud.h"
#include "PageStore.h"
#include "PsramString.h"
#include "RelayGateway.h"
#include "HarnessStore.h"
#include "UserService.h"
#include "C5Link.h"
#include <lwip/def.h>
#include "SkillService.h"

namespace {

const char* kProbePaths[] = {
    "/generate_204",
    "/gen_204",
    "/hotspot-detect.html",
    "/library/test/success.html",
    "/ncsi.txt",
    "/connecttest.txt",
    "/redirect",
    "/canonical.html",
    "/success.txt",
    "/captiveportal",
};

bool isProbe(const String& path) {
  for (const char* probe : kProbePaths) {
    if (path.equalsIgnoreCase(probe)) return true;
  }
  return false;
}

// The API paths are the device's own plumbing: logging them would bury the
// interesting traffic under 3-second dashboard refreshes.
bool isAdminPath(const String& path) {
  return path.startsWith("/api/") || path.startsWith("/ca.crt") || path == "/favicon.ico" ||
         path == "/favicon.svg";
}

// The coprocessor's forwarder dials us from its own address on the private link
// (10.7.0.1). A connection from there is a browser on the same Wi-Fi that opened
// http://<c5 lease>/, which is this board by definition - whatever Host header the
// browser put in it. Judging it by the Host string alone needs the lease to be in
// the cache, and the C5 only answers a lease when it is asked: with the uplink on
// the C5 and an autostarted join, nothing had asked yet, so the login page was
// relayed back out to the address it came from and the four relay slots filled
// with their own reflections (503 tip: found 2026-12-11, only on http://<lease>/).
bool isC5UplinkClient(const WiFiClient& client) {
  const IPAddress peer = client.remoteIP();
  return peer[0] == 10 && peer[1] == 7 && peer[2] == 0 && peer[3] == 1;
}

// Hosts that belong to the demo: the device itself (dashboard, config, chat,
// AI) and the www.iflytek.com spoof. Everything else is relayed to the real server.
bool isDeviceHost(const String& host, const String& apIp, const String& ssid,
                   const String& ownStaIp_) {
  if (host.isEmpty()) return true;
  String h = host;
  h.toLowerCase();
  h.trim();
  if (h == "localhost" || h == apIp || h.startsWith("192.168.4.")) return true;
  // Also reachable from the LAN side over the STA address, which is handy when
  // the board is joined to a normal network and a desktop wants the dashboard.
  const String staIp = WiFi.localIP().toString();
  if (staIp != "0.0.0.0" && h == staIp) return true;
  // `WiFi.localIP()` is the AP's address when the uplink is the C5's station, so
  // the board's own STA address has to be asked for directly. Without this, a
  // browser that found the board on its station address (the fallback path)
  // arrived here as a foreign host and its request went back into the relay.
  const String ownStaIp = ownStaIp_;
  if (!ownStaIp.isEmpty() && ownStaIp != "0.0.0.0" && h == ownStaIp) return true;
  // The coprocessor's DHCP lease is a third address this board answers on: the
  // C5 forwards TCP :80 straight to us, so a browser that opened
  // http://<lease>/ arrives with that lease in the Host header. Judging it
  // foreign sends the request back into the relay - to the very address it came
  // from - and the relay's four slots fill with their own reflections until
  // every page answers 503 "pass-through busy". Found on 2026-12-11 while
  // checking the inbound path from a PC on the same Wi-Fi.
  proto_ipinfo_t info{};
  if (C5Link::instance().ipInfo(&info) && info.ip != 0) {
    const uint32_t a = ntohl(info.ip);
    char leaseHost[16];
    snprintf(leaseHost, sizeof(leaseHost), "%u.%u.%u.%u", static_cast<unsigned>((a >> 24) & 0xFFu),
             static_cast<unsigned>((a >> 16) & 0xFFu), static_cast<unsigned>((a >> 8) & 0xFFu),
             static_cast<unsigned>(a & 0xFFu));
    if (h == leaseHost) return true;
  }
  String s = ssid;
  s.toLowerCase();
  if (!s.isEmpty() && h == s) return true;
  return PortalPages::isIflytekHost(h);
}

// Whether the reply being written should keep the socket open. A file-static
// rather than a parameter because it is consulted ~60 call sites deep inside
// handlers that have no business knowing about the connection's lifecycle: the
// decision is made once per request, in serveOne(), before any handler runs.
bool gKeepAlive = false;
// Set by sendResponseData when the status code is 5xx, so the loop can count
// failures without every handler reporting them.
bool gError = false;

// A keep-alive connection that goes quiet is closed rather than parked. The
// portal is served by one task, so holding a socket while other clients queue
// would trade a TCP handshake for a latency spike.
constexpr uint32_t kKeepAliveIdleMs = 200;
// The first request on a fresh socket waits longer: the browser has opened the
// connection and is still composing the request, and dropping it there costs a
// retry. Only the reuse wait is short.
constexpr uint32_t kFirstRequestIdleMs = 1200;
// Browsers open six connections to a host. Anything past this is a client that
// stopped talking, and recycling the socket is cheaper than trusting it.
constexpr uint16_t kMaxRequestsPerConn = 16;

void sendResponseData(WiFiClient& client, int code, const char* reason, const char* contentType,
                      const char* data, size_t total, const char* extraHeader = nullptr) {
  if (code >= 500) gError = true;
  client.printf("HTTP/1.1 %d %s\r\n", code, reason);
  client.print("Server: esp32-trace\r\n");
  client.printf("Content-Type: %s\r\n", contentType);
  client.printf("Content-Length: %u\r\n", static_cast<unsigned>(total));
  // 2026-12-08: 板子不再写浏览器缓存。任何路由都可以在 extraHeader 里自己写
  // Cache-Control（目前没人写），否则一律 no-store。
  const bool ownCache = extraHeader != nullptr && strstr(extraHeader, "Cache-Control") != nullptr;
  if (!ownCache) client.print("Cache-Control: no-store\r\n");
  // 浏览器猜类型是有代价的：一个被当成 HTML 解析的文本文件就是一段 XSS。
  // 我们每个响应都显式写了 Content-Type，所以直接禁止嗅探。
  client.print("X-Content-Type-Options: nosniff\r\n");
  // 门户页面不允许被别的站点框起来（点劫持）。/a/ 与 /p/ 由应用沙箱的 CSP
  // 自己管 framing，这里不管，否则工作台里的预览 iframe 会被自己挡住。
  if (strstr(contentType, "text/html") != nullptr && strncmp(contentType, "text/html", 9) == 0 &&
      extraHeader != nullptr && strstr(extraHeader, "Content-Security-Policy") == nullptr) {
    client.print("X-Frame-Options: SAMEORIGIN\r\n");
  }
  if (gKeepAlive) {
    client.print("Connection: keep-alive\r\n");
    client.print("Keep-Alive: timeout=5\r\n");
  } else {
    client.print("Connection: close\r\n");
  }
  if (extraHeader != nullptr && extraHeader[0] != '\0') client.print(extraHeader);
  client.print("\r\n");

  // Pages here are a few KB: write in chunks and survive short writes, otherwise
  // a slow client truncates the body and the page renders half-done.
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
  size_t sent = 0;
  const uint32_t deadline = millis() + 6000;
  while (sent < total && client.connected() && static_cast<int32_t>(millis() - deadline) < 0) {
    const size_t chunk = (total - sent) > 1024 ? 1024 : (total - sent);
    const size_t written = client.write(bytes + sent, chunk);
    if (written == 0) {
      vTaskDelay(pdMS_TO_TICKS(2));
      continue;
    }
    sent += written;
  }
  client.flush();
  // A truncated body desynchronises the next request on the same socket, so a
  // short write has to end the connection even if the header promised
  // otherwise. Closing early is always legal; a stale Content-Length is not.
  if (sent < total) gKeepAlive = false;
}

void sendResponse(WiFiClient& client, int code, const char* reason, const char* contentType,
                  const String& body, const char* extraHeader = nullptr) {
  sendResponseData(client, code, reason, contentType, body.c_str(), body.length(), extraHeader);
}

bool headersComplete(const char* data, size_t length) {
  if (length < 4) return false;
  for (size_t i = 0; i + 3 < length; ++i) {
    if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
      return true;
    }
  }
  return false;
}

int readRequest(WiFiClient& client, const uint8_t* preload, size_t preloadLen, char* out,
                size_t outCap, uint32_t idleMs) {
  size_t got = 0;
  if (preload != nullptr && preloadLen > 0) {
    const size_t n = preloadLen < outCap - 1 ? preloadLen : outCap - 1;
    memcpy(out, preload, n);
    got = n;
  }

  uint32_t lastActivity = millis();
  while (got < outCap - 1) {
    const int avail = client.available();
    if (avail > 0) {
      const int r = client.read(reinterpret_cast<uint8_t*>(out) + got, (outCap - 1) - got);
      if (r > 0) {
        got += static_cast<size_t>(r);
        lastActivity = millis();
        if (headersComplete(out, got)) break;
        continue;
      }
    }
    if (!client.connected()) break;
    if (millis() - lastActivity > idleMs) break;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  out[got] = '\0';
  return static_cast<int>(got);
}

String headerValue(const char* request, const char* name) {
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
      out.reserve(static_cast<size_t>(end - value) + 1);
      for (const char* p = value; p < end; ++p) out += *p;
      return out;
    }
    line = strstr(line, "\r\n");
  }
  return String();
}
// Pulls one cookie out of the Cookie header. Cookies are ';' separated and may
// carry spaces after the semicolon, which is what browsers actually send.
String cookieValue(const char* request, const char* name) {
  String header = headerValue(request, "Cookie");
  if (header.isEmpty()) return String();
  const size_t nameLen = strlen(name);
  int at = 0;
  while (at < static_cast<int>(header.length())) {
    int end = header.indexOf(';', at);
    if (end < 0) end = header.length();
    String part = header.substring(at, end);
    part.trim();
    if (part.startsWith(name) && part.length() > nameLen + 1 && part.charAt(nameLen) == '=') {
      return part.substring(nameLen + 1);
    }
    at = end + 1;
  }
  return String();
}

// Minimal percent-encoding, only for the characters that would break a Location
// header. Deliberately not a general encoder: the value it carries is a path we
// already parsed, so the alphabet is known.
String urlEncoded(const String& in) {
  static const char kHex[] = "0123456789ABCDEF";
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); ++i) {
    const char c = in.charAt(i);
    const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '/' ||
                      c == '?' || c == '=' || c == '&' || c == '~';
    if (safe) {
      out += c;
    } else {
      out += '%';
      out += kHex[((unsigned char)c >> 4) & 0x0F];
      out += kHex[(unsigned char)c & 0x0F];
    }
  }
  return out;
}

void redirectTo(WiFiClient& client, const String& location, const char* extraHeader = nullptr) {
  String headers = "Location: ";
  headers += location;
  headers += "\r\n";
  if (extraHeader != nullptr) headers += extraHeader;
  sendResponse(client, 303, "See Other", "text/plain; charset=utf-8", "redirecting", headers.c_str());
}

// Which paths only an administrator may open. Kept as one function so the policy
// is readable in a single place instead of scattered through the route chain:
// every entry here either changes the network the device is on, replaces its
// firmware, wipes its storage, or writes the API key.
bool adminOnlyPath(const String& path) {
  return path == "/config" || path == "/setup" || path == "/api/setup" ||
         // 运行模式决定 AP 在哪一段、DNS 还劫不劫持：和 /api/wifi 同级的网络决定，
         // BOOT 键做的也是这件事，但它不需要谁批准（手在板子上）。
         path == "/api/mode" ||
         path == "/api/aikey" || path == "/api/wipe" || path == "/api/clear" ||
         path == "/api/ota" || path == "/api/ota/pull" || path == "/api/wifi" ||
         path == "/api/wifi/forget" || path == "/api/ap" || path == "/api/scan" ||
         // Accounts are the one thing an admin manages ABOUT other people, so
         // the page, the user table and the audit tail all belong here.
         path == "/accounts" || path.startsWith("/api/users") || path.startsWith("/api/audit") ||
         // A skill switch changes the prompt every account's agent runs against,
         // so it is an admin setting even though it destroys nothing.
         path == "/skills" || path.startsWith("/api/skills") || path == "/studio" || path == "/workflows" || path.startsWith("/workflows/")
        || path == "/apps" || path.startsWith("/apps/")
        || (path.startsWith("/api/apps") && !path.startsWith("/api/apps/error")) ||
         path == "/knowledge" || path == "/api/kb" ||
         // The sync table moves every account's data, so it is admin-only until
         // there is a per-account scope (the same reason /api/kb is here).
         path == "/api/sync" || path.startsWith("/api/sync/") || path == "/api/cloud" || path.startsWith("/api/cloud/") || path == "/api/workflows" || path.startsWith("/api/workflows/") ||
         // Where the board sends every prompt is as sensitive as the key it
         // sends with it: a base URL is a place a token can be made to go.
         path == "/api/ai/base" || path == "/api/ai/ping" ||
         // The workspace allocates flash and publishes pages that run in the
         // portal's origin. Until 5.4 gives each account its own quota'd slice,
         // editing it is an admin act. /a/ itself stays public: a published app
         // is meant to be opened by the phone on the same network.
         path.startsWith("/api/workspace") ||
         // A backup contains every account's pages, sessions and knowledge, and
         // restoring one replaces them: that is not a user-level act.
         path == "/api/backup" || path.startsWith("/api/backup/") ||
         path == "/backup" || path.startsWith("/backup/") ||
         // 让 C5 连别的 AP 等于换掉整块板子的上行：这是网络层的决定，和 /api/wifi
         // 同一类。读状态与扫描留在登录门内（谁都想看信号好不好），改连接只有管理员。
         path == "/api/c5/connect" || path == "/api/c5/reconnect" ||
         path == "/api/c5/disconnect" ||
         // 出口规则决定一块板子的流量走哪条射频出去，和"改上行"是同一级别的决定；
         // /api/c5/fetch 会把一条连接钉在指定出口上，也不该由普通账号发起。
         path == "/api/net/routes" || path == "/api/c5/fetch" || path == "/api/net/bench";
}


// Reads the form body of a POST. Anything beyond the header terminator that was
// already buffered counts, the rest comes off the socket.
String collectBody(WiFiClient& client, const char* request, size_t got, uint32_t idleMs,
                   size_t cap = 512) {
  const String declared = headerValue(request, "Content-Length");
  if (declared.isEmpty()) return String();
  size_t want = static_cast<size_t>(declared.toInt());
  if (want == 0) return String();
  if (want > cap) want = cap;

  String body;
  body.reserve(want + 1);
  const char* sep = strstr(request, "\r\n\r\n");
  if (sep != nullptr) {
    const size_t start = static_cast<size_t>(sep - request) + 4;
    for (size_t i = start; i < got && body.length() < want; ++i) body += request[i];
  }
  const uint32_t deadline = millis() + idleMs;
  while (body.length() < want && static_cast<int32_t>(millis() - deadline) < 0) {
    while (client.available() && body.length() < want) body += static_cast<char>(client.read());
    if (!client.connected() && !client.available()) break;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  return body;
}

// A body we refused to read stays in the socket. Closing on top of it makes the
// peer see ECONNRESET instead of the status line we just wrote - which is how a
// perfectly good 413 or 400 turns into "[WinError 10054]" on the client and a
// mystery in the logs. Read and drop the rest first; bounded, because a client
// can always lie about its Content-Length.
void drainBody(WiFiClient& client, size_t remaining, uint32_t budgetMs) {
  if (remaining == 0) return;
  const uint32_t deadline = millis() + budgetMs;
  size_t left = remaining;
  while (left > 0 && static_cast<int32_t>(millis() - deadline) < 0) {
    if (!client.available()) {
      if (!client.connected()) break;
      vTaskDelay(pdMS_TO_TICKS(2));
      continue;
    }
    while (client.available() && left > 0) {
      client.read();
      --left;
    }
  }
}

// Firmware is ~1.2 MB, so it is never buffered: the bytes go straight from the
// socket into the idle OTA slot as they arrive.
void handleOtaUpload(WiFiClient& client, const char* request, size_t got) {
  const String declared = headerValue(request, "Content-Length");
  const size_t want = declared.isEmpty() ? 0 : static_cast<size_t>(declared.toInt());
  if (want == 0) {
    sendResponse(client, 400, "Bad Request", "application/json",
                 F("{\"ok\":false,\"message\":\"没有 Content-Length，不知道固件多大\"}"));
    client.stop();
    return;
  }
  if (!Ota::begin(want)) {
    sendResponse(client, 400, "Bad Request", "application/json",
                 F("{\"ok\":false,\"message\":\"这个固件写不进去（比空槽大，或者 OTA 分区没准备好）\"}"));
    client.stop();
    return;
  }

  uint8_t buf[2048];
  size_t have = 0;
  bool ok = true;
  // Whatever of the body came in with the headers is already in `request`.
  const char* sep = strstr(request, "\r\n\r\n");
  if (sep != nullptr) {
    const size_t start = static_cast<size_t>(sep - request) + 4;
    size_t fill = 0;
    for (size_t i = start; i < got && have < want; ++i) buf[fill++] = static_cast<uint8_t>(request[i]);
    if (fill > 0) {
      ok = Ota::writeChunk(buf, fill);
      have += fill;
    }
  }
  const uint32_t deadline = millis() + OTA_TIMEOUT_MS;
  while (ok && have < want) {
    if (static_cast<int32_t>(millis() - deadline) >= 0) {
      ok = false;
      break;
    }
    const int n = client.read(buf, sizeof(buf));
    if (n <= 0) {
      if (!client.connected() && !client.available()) break;
      vTaskDelay(pdMS_TO_TICKS(2));
      continue;
    }
    if (!Ota::writeChunk(buf, static_cast<size_t>(n))) {
      ok = false;
      break;
    }
    have += static_cast<size_t>(n);
  }

  String err;
  if (!ok || have != want || !Ota::finish(err)) {
    Ota::abort();
    sendResponse(client, 400, "Bad Request", "application/json",
                 String(F("{\"ok\":false,\"message\":\"固件没写完：")) +
                     (err.isEmpty() ? String(have) + F(" / ") + String(want) + F(" 字节") : err) +
                     F("\"}"));
    client.stop();
    return;
  }
  Serial.printf("[ota] firmware accepted (%u B), rebooting\n", static_cast<unsigned>(have));
  sendResponse(client, 200, "OK", "application/json",
               String(F("{\"ok\":true,\"bytes\":")) + String(have) +
                   F(",\"message\":\"写好了，板子重启进新固件\"}"));
  client.flush();
  client.stop();
  delay(600);
  ESP.restart();
}

// A picture is not a form: /api/image posts the raw JPEG, so it is read straight
// into a PSRAM buffer instead of the 4 KB String the other endpoints get.
void handleImageUpload(WiFiClient& client, const char* request, size_t got) {
  const String declared = headerValue(request, "Content-Length");
  const size_t want = declared.isEmpty() ? 0 : static_cast<size_t>(declared.toInt());
  if (want == 0 || want > IMAGE_MAX_BYTES) {
    sendResponse(client, 413, "Payload Too Large", "application/json",
                 String(F("{\"ok\":false,\"message\":\"图片要在 1 B 到 ")) +
                     String(IMAGE_MAX_BYTES / 1024) + F(" KB 之间\"}"));
    client.stop();
    return;
  }
  uint8_t* buf = static_cast<uint8_t*>(heap_caps_malloc(want, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (buf == nullptr) buf = static_cast<uint8_t*>(heap_caps_malloc(want, MALLOC_CAP_8BIT));
  if (buf == nullptr) {
    sendResponse(client, 503, "Service Unavailable", "application/json",
                 F("{\"ok\":false,\"message\":\"内存不够收这张图\"}"));
    client.stop();
    return;
  }
  size_t have = 0;
  const char* sep = strstr(request, "\r\n\r\n");
  if (sep != nullptr) {
    const size_t start = static_cast<size_t>(sep - request) + 4;
    for (size_t i = start; i < got && have < want; ++i) buf[have++] = static_cast<uint8_t>(request[i]);
  }
  const uint32_t deadline = millis() + IMAGE_TIMEOUT_MS;
  while (have < want && static_cast<int32_t>(millis() - deadline) < 0) {
    while (client.available() && have < want) {
      const int n = client.read(buf + have, want - have);
      if (n <= 0) break;
      have += static_cast<size_t>(n);
    }
    if (!client.connected() && !client.available()) break;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  String id;
  String err;
  const String type = headerValue(request, "Content-Type");
  const bool ok = have == want && ImageStore::put(buf, have, type.c_str(), id, err);
  free(buf);
  if (!ok) {
    sendResponse(client, 400, "Bad Request", "application/json",
                 String(F("{\"ok\":false,\"message\":\"")) + (err.isEmpty() ? F("没收全") : err) +
                     F("\"}"));
    client.stop();
    return;
  }
  sendResponse(client, 200, "OK", "application/json",
               String(F("{\"ok\":true,\"id\":\"")) + id + F("\",\"bytes\":") + String(have) +
                   F(",\"count\":") + String(ImageStore::count()) +
                   F(",\"type\":\"") + ImageStore::mimeOf(id) + F("\"}"));
  client.stop();

}

}  // namespace

// The cloud editor sends the document as the raw request body, the same way the
// image endpoint does, so a 48 KB page does not get compressed through a form
// String that is capped at 512 bytes.
namespace {
using PortalRoutes::formValue;
bool readRawInto(WiFiClient& client, const char* request, size_t got, size_t want, uint32_t idleMs,
                 PsramString& out) {
  const char* sep = strstr(request, "\r\n\r\n");
  size_t have = 0;
  if (sep != nullptr) {
    const size_t start = static_cast<size_t>(sep - request) + 4;
    for (size_t i = start; i < got && have < want; ++i) {
      out.append(request[i]);
      ++have;
    }
  }
  const uint32_t deadline = millis() + idleMs;
  uint8_t chunk[512];
  while (have < want && static_cast<int32_t>(millis() - deadline) < 0) {
    const int n = client.read(chunk, sizeof(chunk));
    if (n > 0) {
      out.append(reinterpret_cast<const char*>(chunk), static_cast<size_t>(n));
      have += static_cast<size_t>(n);
      continue;
    }
    if (!client.connected() && !client.available()) break;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  return have == want;
}

void handleCloudSave(WiFiClient& client, const char* request, size_t got, const String& query) {
  const String name = formValue(query, "name");
  const String declared = headerValue(request, "Content-Length");
  const size_t want = declared.isEmpty() ? 0 : static_cast<size_t>(declared.toInt());
  if (name.isEmpty() || want == 0 || want > CLOUD_MAX_BYTES) {
    sendResponse(client, 400, "Bad Request", "application/json",
                 String(F("{\"ok\":false,\"message\":\"名字要有，正文要在 1 B 到 ")) +
                     String(CLOUD_MAX_BYTES / 1024) + F(" KB 之间\"}"));
    client.stop();
    return;
  }
  PsramString html;
  if (!html.reserve(want + 1) || !readRawInto(client, request, got, want, CLOUD_TIMEOUT_MS, html)) {
    sendResponse(client, 503, "Service Unavailable", "application/json",
                 F("{\"ok\":false,\"message\":\"没收全，或者内存不够\"}"));
    client.stop();
    return;
  }

  String cloudErr;
  const bool pushed = Cloud::push(name, html.c_str(), html.length(), cloudErr);
  String storeErr;
  const bool kept = PageStore::put(name, html.c_str(), html.length(), storeErr);
  if (!pushed) {
    sendResponse(client, 502, "Bad Gateway", "application/json",
                 String(F("{\"ok\":false,\"message\":\"")) +
                     (cloudErr.isEmpty() ? F("上传失败") : cloudErr) + F("\"}"));
    client.stop();
    return;
  }
  sendResponse(client, 200, "OK", "application/json",
               String(F("{\"ok\":true,\"name\":\"")) + name + F("\",\"bytes\":") +
                   String(static_cast<unsigned>(html.length())) + F(",\"psram\":") +
                   (kept ? F("true") : F("false")) + F("}"));
  client.stop();
}

}  // namespace

void HttpPortal::begin(CaptureLog* log, NetManager* net, const String& ssid) {
  log_ = log;
  net_ = net;
  ssid_ = ssid;
  // A listening socket takes the *default netif* at creation time, and the C5
  // netif grabs that as soon as it registers (C5Netif.cpp:231). Without the pin
  // the PCB listener landed on the C5 interface: DHCP kept working (that server
  // runs on the AP netif directly) while every TCP connection to 192.168.4.1
  // vanished without a SYN-ACK. See include/NetBinding.h.
  if (netPinDefaultToAp()) {
    Serial.println("[http] bound to the AP interface (the default netif was elsewhere)");
  }
  server_.begin();
  server_.setNoDelay(true);
  Serial.printf("[http] portal on tcp/%u\n", HTTP_PORT);
}

void HttpPortal::poll() {
  WiFiClient client = server_.available();
  if (!client) return;
  // One line per accepted connection: with the listener possibly pinned to the
  // wrong netif (see begin()) this is the cheapest proof that a browser reached
  // the board at all.
  Serial.printf("[http] accept %s\n", client.remoteIP().toString().c_str());
  // 浏览器会先开几个「预连接」socket 再发请求，其中一部分永远不发。首请求
  // 那 1200 ms 的等待是给"请求头还在路上"留的余量，可它对空 socket 一样
  // 生效：六个预连接就把这条唯一的 HTTP 任务堵住七秒，2026-12-11 的手机
  // 巡检正是这么报出 `session check never answered (6 tries over ~12 s)`。
  // 空 socket 只给它 100 ms —— 局域网里真请求的 RTT 是几毫秒，预连接则一个
  // 字节都不会来。100 ms 也是量出来的：经 C5 转发时 `GET /api/healthz` 单独
  // 128 ms，前面排六个空 socket 就变成 1,710 ms，六倍 400 ms 全耗在轮流等。
  if (!client.available()) {
    const uint32_t started = millis();
    while (millis() - started < 100 && !client.available() && client.connected()) {
      delay(5);
    }
    if (!client.available()) {
      client.stop();
      return;
    }
  }
  serve(client);
}

void HttpPortal::stats(http_stats_t* out) const {
  if (out == nullptr) return;
  *out = stats_;
}

HttpPortal* HttpPortal::active_ = nullptr;

HttpPortal* HttpPortal::active() { return active_; }

void HttpPortal::serve(WiFiClient& client, const uint8_t* preload, size_t preloadLen) {
  client.setTimeout(2);  // seconds! a stalled peer must not park the loop task
  // Registered here rather than in begin() so the counter is reported by
  // whoever actually served a request, including the cleartext-on-:443 path.
  active_ = this;
  ++stats_.conns;
  // Live gauge for the monitor page. Decremented by the guard rather than at the
  // end of the function, because serveOne can be left through six paths and a
  // gauge that leaks by one is worse than no gauge.
  struct LiveGuard {
    http_stats_t* st;
    explicit LiveGuard(http_stats_t* s) : st(s) { ++st->live; }
    ~LiveGuard() { --st->live; }
  } liveGuard(&stats_);

  const uint8_t* carry = preload;
  size_t carryLen = preloadLen;
  bool reused = false;

  for (uint16_t served = 0; served < kMaxRequestsPerConn; ++served) {
    const uint32_t started = millis();
    gError = false;
    gKeepAlive = false;

    const bool first = (served == 0);
    serveOne(client, carry, carryLen, first ? kFirstRequestIdleMs : kKeepAliveIdleMs);
    carry = nullptr;
    carryLen = 0;

    // Nothing was answered (the client went away, or a kept-alive socket stayed
    // quiet past the idle window): the connection has no more use.
    if (!answered_) break;

    http_stats_record(&stats_, static_cast<uint32_t>(millis() - started), gError, reused);
    if (!keepAlive_ || !client.connected()) break;
    reused = true;
  }
  client.stop();
}

bool HttpPortal::serveOne(WiFiClient& client, const uint8_t* preload, size_t preloadLen,
                          uint32_t idleMs) {
  keepAlive_ = false;
  answered_ = false;

  // A path-style proxy target carries a whole URL after the leading slash, so
  // the request line needs room for it.
  char request[1536];
  const int length = readRequest(client, preload, preloadLen, request, sizeof(request), idleMs);
  if (length <= 0) {
    client.stop();
    return false;
  }
  answered_ = true;

  // Request line: METHOD SP TARGET SP VERSION
  char method[12] = {0};
  // Big enough for a proxied target: /https://host/<long path> can run a few
  // hundred bytes before the first space.
  char target[1024] = {0};
  const char* firstSpace = strchr(request, ' ');
  if (firstSpace == nullptr) {
    sendResponse(client, 400, "Bad Request", "text/plain", "bad request");
    client.stop();
    return true;
  }
  size_t methodLen = static_cast<size_t>(firstSpace - request);
  if (methodLen >= sizeof(method)) methodLen = sizeof(method) - 1;
  memcpy(method, request, methodLen);
  const char* targetStart = firstSpace + 1;
  const char* secondSpace = strchr(targetStart, ' ');
  size_t targetLen = secondSpace ? static_cast<size_t>(secondSpace - targetStart) : strlen(targetStart);
  if (targetLen >= sizeof(target)) targetLen = sizeof(target) - 1;
  memcpy(target, targetStart, targetLen);

  // HTTP/1.1 keeps a connection unless the client says otherwise; 1.0 is the
  // other way round and has to ask.
  bool http11 = true;
  if (secondSpace != nullptr) http11 = strncmp(secondSpace + 1, "HTTP/1.1", 8) == 0;

  String path(target);
  String host = headerValue(request, "Host");

  // Keep-alive is decided once, here, before any handler runs: the header has
  // to be right the first time and handlers are not in a position to know.
  {
    String conn = headerValue(request, "Connection");
    conn.toLowerCase();
    const bool clientCloses = conn.indexOf("close") >= 0;
    const bool clientWants = http11 ? !clientCloses : (conn.indexOf("keep-alive") >= 0);

    // A body that did not fit in the request buffer is still coming off the
    // socket, and whatever it leaves behind would sit in front of the next
    // request line. Those connections close; the handlers that stream a large
    // body (OTA, image, cloud save) do their own reading anyway.
    const String declaredLen = headerValue(request, "Content-Length");
    const size_t bodyWant = declaredLen.isEmpty() ? 0 : static_cast<size_t>(declaredLen.toInt());
    const char* hdrEnd = strstr(request, "\r\n\r\n");
    const size_t buffered =
        hdrEnd ? static_cast<size_t>(hdrEnd - request) + 4 : static_cast<size_t>(length);
    const bool bodyBuffered = bodyWant == 0 || (buffered + bodyWant <= static_cast<size_t>(length));
    gKeepAlive = clientWants && bodyBuffered;
  }

  // Absolute-form target (proxy style) carries the host itself.
  if (path.startsWith("http://") || path.startsWith("https://")) {
    const int slash = path.indexOf('/', 8);
    if (slash > 0) {
      if (host.isEmpty()) host = path.substring(path.indexOf("://") + 3, slash);
      path = path.substring(slash);
    }
  }
  // Keep the query: /web/r?u=<encoded url> needs it, everything else ignores it.
  String query;
  const int queryMark = path.indexOf('?');
  if (queryMark >= 0) {
    query = path.substring(queryMark + 1);
    path = path.substring(0, queryMark);
  }
  if (path.isEmpty()) path = "/";

  // ---------------------------------------------------------------- who is asking
  // The gate sits here, before every handler, because the raw-body handlers
  // below (OTA, image upload, cloud save) stream straight off the socket and a
  // check inside route() would leave them open. Two states matter: no account
  // exists yet (the device is unconfigured and only the create-admin form is
  // reachable), and an account exists (everything needs a session).
  {
    const bool setupMode = UserService::needsSetup();
    const bool apiPath = path.startsWith("/api/");
    // Public: the login form itself, the endpoints that create or use a session,
    // the CA certificate (clients install it before they have any account here),
    // and the favicon so a browser does not log noise for every page load.
    // A published app is meant to be opened by the phone next to the board, so /a/
    // joins the public list: the workspace behind it stays admin-only, the result
    // of publishing it does not.
    // `/api/appdata` belongs here for the same reason `/a/` does: a published
    // app has no session and cannot get one (the sandbox took the cookie away),
    // so it authenticates with its own per-project token inside the route.
    const bool openPath = path == "/login" || path == "/api/login" || path == "/api/setup" ||
                          path == "/ca.crt" || path == "/favicon.ico" || path == "/favicon.svg" ||
                          path == "/ui.css" || path == "/a" ||
                          path == "/api/appdata" || path == "/api/apps/error" ||
                             path.startsWith("/a/");

    const String cookieToken = cookieValue(request, "sid");
    int user = -1;
    if (!cookieToken.isEmpty()) {
      char why[AUTH_AUDIT_TEXT] = {};
      user = UserService::check(cookieToken, why, sizeof(why));
    }

    if (user < 0 && !openPath) {
      if (setupMode) {
        // Nothing to protect yet, and nothing to show: a page that cannot be
        // unlocked is worse than a redirect to the form that unlocks it.
        if (apiPath) {
          sendResponse(client, 403, "Forbidden", "application/json",
                       "{\"ok\":false,\"need_setup\":true,\"message\":\"还没有管理员账号\"}",
                       "Cache-Control: no-store\r\n");
        } else {
          redirectTo(client, "/login");
        }
        return true;
      }
      if (apiPath) {
        sendResponse(client, 401, "Unauthorized", "application/json",
                     "{\"ok\":false,\"need_login\":true,\"message\":\"请先登录\"}",
                     "Cache-Control: no-store\r\n");
      } else {
        // Carry the destination so a deep link survives the round trip; without
        // it every bookmark would land on the portal home instead of the page.
        String next = path;
        if (!query.isEmpty()) {
          next += '?';
          next += query;
        }
        redirectTo(client, String("/login?next=") + urlEncoded(next));
      }
      return true;
    }

    if (user >= 0 && !openPath && adminOnlyPath(path) &&
        UserService::role(user) != AUTH_ROLE_ADMIN) {
      if (apiPath) {
        sendResponse(client, 403, "Forbidden", "application/json",
                     "{\"ok\":false,\"forbidden\":true,\"message\":\"这个操作需要管理员\"}",
                     "Cache-Control: no-store\r\n");
      } else {
        sendResponse(client, 403, "Forbidden", "text/html; charset=utf-8",
                     "<!doctype html><meta charset=utf-8><title>403</title>"
                     "<body style=\"font-family:system-ui;padding:40px;line-height:1.7\">"
                     "<h2>需要管理员</h2><p>当前账号只能使用聊天、Agent、监控和已发布页面。</p>"
                     "<p><a href=\"/\">回首页</a></p></body>");
      }
      return true;
    }

    // Handed to the layers that charge quota: a run started from an
    // authenticated page can reserve its concurrency slot against that session.
    UserService::setCurrentUser(user);
    UserService::setCurrentToken(cookieToken);
  }

  // Raw-body upload: no form parsing, no String, straight into PSRAM.
  if (path == "/api/ota") {
    if (strcmp(method, "POST") == 0) {
      handleOtaUpload(client, request, static_cast<size_t>(length));
    } else {
      sendResponse(client, 200, "OK", "application/json", Ota::statusJson(),
                   "Cache-Control: no-store\r\n");
    }
    return true;
  }
  if (path == "/api/image" && strcmp(method, "POST") == 0) {
    handleImageUpload(client, request, static_cast<size_t>(length));
    return true;
  }
  if (path == "/api/image" && strcmp(method, "DELETE") == 0) {
    // ?id=img2 drops that one, no id drops the lot: the page clears the strip
    // after a send and lets a thumbnail's × drop the picture it names.
    const String id = formValue(query, "id");
    const bool ok = id.isEmpty() ? (ImageStore::clear(), true) : ImageStore::drop(id);
    sendResponse(client, ok ? 200 : 404, ok ? "OK" : "Not Found", "application/json",
                 String(F("{\"ok\":")) + (ok ? F("true") : F("false")) +
                     F(",\"count\":") + String(ImageStore::count()) + F("}"),
                 "Cache-Control: no-store\r\n");
    return true;
  }
  if (path == "/cloud/save" && strcmp(method, "POST") == 0) {
    handleCloudSave(client, request, static_cast<size_t>(length), query);
    return true;
  }

  if (path == "/api/events") {
    // A stream outlives the request, so it cannot go through the buffered
    // router: the socket is handed to a task that keeps writing until the tab
    // closes. Handled here rather than in route() because Last-Event-ID is a
    // request header and route() only sees the parsed body.
    const String lastId = headerValue(request, "Last-Event-ID");
    WiFiClient* owned = new WiFiClient(client);
    if (!EventServer::streamAsync(owned, lastId)) {
      delete owned;
      sendResponse(client, 503, "Service Unavailable", "application/json",
                   "{\"ok\":false,\"message\":\"事件流已达上限（4 条）\"}");
      return true;
    }
    detached_ = true;
    return true;
  }

  const String agent = headerValue(request, "User-Agent");

  // Host may carry a port suffix ("example.com:8080"), which lwIP will not
  // resolve; the relay needs the bare name.
  String relayHost = host;
  const int hostColon = relayHost.indexOf(':');
  if (hostColon > 0) relayHost = relayHost.substring(0, hostColon);
  relayHost.trim();

#if CAPTURE_PASS_THROUGH
  // Captive-portal probes stay local even when they are aimed at a real host:
  // answering them is what pops the "sign in to network" sheet on a phone.
  const bool passThrough = !isC5UplinkClient(client) && !isProbe(path) &&
                           !isDeviceHost(relayHost, WiFi.softAPIP().toString(), ssid_,
                            net_ != nullptr ? net_->staIp() : String());
#else
  const bool passThrough = false;
#endif

  if (log_ != nullptr && !passThrough && !isAdminPath(path)) {
    const String info = String(method) + " " + path;
    log_->add(CAP_HTTP, host, client.remoteIP().toString(), HTTP_PORT, info,
              static_cast<uint16_t>(length));
  }

  if (passThrough) {
    // Whatever we read to find the Host header is the preload; the rest of the
    // stream is spliced byte for byte.
    gKeepAlive = false;  // the socket belongs to the relay from here on
    if (RelayGateway::pass(client, relayHost, HTTP_PORT, reinterpret_cast<const uint8_t*>(request),
                           static_cast<size_t>(length))) {
      return true;  // ownership moved to the relay worker
    }
    sendResponse(client, 503, "Service Unavailable", "text/plain",
                 "pass-through busy, try again in a moment");
    client.stop();
    return true;
  }

  // The AI call carries a transcript, so it needs a bigger body than the config
  // form (which is capped at 512 bytes).
  const bool aiCall = path == "/api/ai";
  const bool agentCall = path == "/api/agent";
  // A workspace file write carries the file itself, so it needs its own budget:
  // the 512-byte default is the shape of a settings form, not of an app.
  const bool workspaceCall = path.startsWith("/api/workspace");
  size_t bodyCap = 512;
  if (path == "/api/appdata") {
    // A value is capped at 8 KB and arrives as JSON, so the default 512 would
    // truncate every save into a parse failure — and a parse failure looked
    // exactly like "store an empty string".
    // 一条 PATCH 一次改多个键，正文是"好几个值"，所以它要的是两份最大值的预算；
    // 再多也没意义 —— 整个应用一共才 32 KB。
    bodyCap = strcasecmp(method, "PATCH") == 0 ? APPDATA_VALUE_MAX * 2 + 4096
                                               : APPDATA_VALUE_MAX + 1024;
  } else if (path == "/api/kb") {
    // 一篇文档远大于一次聊天：默认的 512 字节会把正文直接截断，
    // 而截断后的 JSON 解析失败和"正文是空的"在页面上长得一模一样。
    bodyCap = KB_HTTP_BODY_MAX;
  } else if (path.startsWith("/api/sync/")) {
    // 导入的包比一次聊天大：截断后 sync_parse 只会说"头字段数不对"，
    // 看不出真正的原因是收的时候少了一半。
    bodyCap = SYNC_HTTP_BODY_MAX;
  } else if (workspaceCall) {
    bodyCap = WS_HTTP_BODY_MAX;
  } else if (path == "/api/backup/upload") {
    // 备份是分段传的，一段就是 48 KB：默认的 512 字节会把包切成碎片，
    // 而碎片拼出来的包只会在解包时表现为"校验对不上"。
    bodyCap = BACKUP_HTTP_BODY_MAX;
  } else if (path.startsWith("/api/skills")) {
    // A skill body is up to SKILL_BODY_MAX bytes plus the JSON around it; the
    // 512-byte default cut it mid-string, and the cut arrived at SkillService as
    // an empty body - the page then said "正文不能是空的" about text it had just
    // typed. Found by tools/board_features_check.py on 2026-12-09.
    bodyCap = static_cast<size_t>(SKILL_BODY_MAX) + 1024;
  } else if (path.startsWith("/api/workflows")) {
    // 一条提示词最多 2 KB，加 JSON 包装也远小于这个数；默认的 512 字节会把
    // 提示词截断成半个 JSON，而截断后的解析失败和"提示词是空的"长得一样。
    bodyCap = WF_HTTP_BODY_MAX;
  } else if (agentCall) {
    // Deliberately smaller than one /api/ai turn: the agent keeps its own turns
    // in PSRAM, so the client echoing a transcript is pure risk. A 6 KB body was
    // enough to wedge the whole portal on 2026-12-10 (healthz stopped answering
    // too, and only a reset brought it back).
    bodyCap = AI_AGENT_BODY_MAX;
  } else if (aiCall) {
    bodyCap = AI_CHAT_BODY_MAX;
  }

  {
    // Refuse *before* reading: truncating a transcript to the cap and handing the
    // fragment to the agent produces a parse failure that looks like the model
    // being confused, which is exactly the wrong story. The same is true of a
    // PATCH with three 8 KB values in it: the cut arrives as "这个字符串没有收尾的
    // 引号", which blames the page's JSON instead of the size of its request.
    const String declared = headerValue(request, "Content-Length");
    const size_t want = declared.isEmpty() ? 0 : static_cast<size_t>(declared.toInt());
    if (agentCall && want > AI_AGENT_BODY_MAX) {
      String why;
      why.reserve(220);
      why += F("{\"ok\":false,\"bytes\":");
      why += String(static_cast<unsigned>(want));
      why += F(",\"limit\":");
      why += String(static_cast<unsigned>(AI_AGENT_BODY_MAX));
      why += F(",\"message\":\"请求太大了：/agent 不再接收整段历史（上限 ");
      why += String(static_cast<unsigned>(AI_AGENT_BODY_MAX / 1024));
      why += F(" KB）。点「新建会话」重开一个，或者只留最近几条\"}");
      sendResponse(client, 413, "Payload Too Large", "application/json", why);
      drainBody(client, want, 800);
      client.stop();
      return true;
    }
    if (!agentCall && want > bodyCap) {
      const bool isBackupUpload = path == "/api/backup/upload";
      String why;
      why.reserve(280);
      why += F("{\"ok\":false,\"bytes\":");
      why += String(static_cast<unsigned>(want));
      why += F(",\"limit\":");
      why += String(static_cast<unsigned>(bodyCap));
      why += F(",\"message\":\"请求太大了：这个地址最多收 ");
      why += String(static_cast<unsigned>(bodyCap));
      why += F(" 字节（这一条 ");
      why += String(static_cast<unsigned>(want));
      // A backup package is routinely bigger than one body (the export budget is
      // 96 KB, this cap is 48 KB), and "分几次发" is a dead end unless the reader
      // knows about ?ofs=. Found on the bench on 2026-12-12: the regression suite
      // PUT the whole 49,380-byte export in one shot and got this message, which
      // named the limit but not the way around it.
      if (isBackupUpload) {
        why += F(" 字节）。备份包请分块：PUT /api/backup/upload?ofs=<已发字节数>，每块不超过这个上限\"}");
      } else {
        why += F(" 字节）。分几次发，或者把值改小\"}");
      }
      sendResponse(client, 413, "Payload Too Large", "application/json", why);
      drainBody(client, want, 800);
      client.stop();
      return true;
    }
  }
  const String body = collectBody(client, request, static_cast<size_t>(length), 1200, bodyCap);
  {
    // Truncated at the cap? Then the rest is still in the socket, and closing
    // over it would turn our answer into a reset.
    const String declaredNow = headerValue(request, "Content-Length");
    const size_t wantNow = declaredNow.isEmpty() ? 0 : static_cast<size_t>(declaredNow.toInt());
    if (wantNow > body.length()) drainBody(client, wantNow - body.length(), 800);
  }

  route(client, String(method), path, query, host, agent, body);
  if (detached_) {
    // The AI task or the event stream owns the socket now; the connection is
    // theirs until they finish, so this loop must not touch it again.
    detached_ = false;
    gKeepAlive = false;
    keepAlive_ = false;
    return true;
  }
  keepAlive_ = gKeepAlive;
  return true;
}

void HttpPortal::route(WiFiClient& client, const String& method, const String& path,
                       const String& query, const String& host, const String& agent,
                       const String& body) {
  const String apIp = WiFi.softAPIP().toString();

  if (isProbe(path)) {
    // Captive-portal probes look for a redirect or a 204; bouncing them to the
    // setup page makes the "sign in to network" sheet appear on phones.
    String headers = "Location: " SITE_ORIGIN "/setup\r\n";
    sendResponse(client, 302, "Found", "text/html", "", headers.c_str());
    return;
  }

  if (path == "/api/agent/stop") {
    // The run lives in its own task, so this request is served while it talks.
    // ?s=<id> stops only that client's run; without it everything stops.
    AgentLoop::requestStop(formValue(query, "s"));
    sendResponse(client, 200, "OK", "application/json", "{\"ok\":true}");
    return;
  }
  if (path == "/api/agent/pause") {
    const bool on = body.indexOf("true") >= 0 || query.indexOf("on=1") >= 0;
    AgentLoop::requestPause(formValue(query, "s"), on);
    sendResponse(client, 200, "OK", "application/json",
                 on ? "{\"ok\":true,\"paused\":true}" : "{\"ok\":true,\"paused\":false}");
    return;
  }
  if (path == "/api/agent/approve") {
    // 3.4 待确认操作. The run is asleep in its own task waiting for this bit, and
    // this task is free to serve it (that is the whole reason the run was moved
    // off the HTTP task in 2.x). ?s=<id> names the run, ?allow=1 or 0 the answer.
    const String answer = formValue(query, "allow");
    const bool allow = answer == "1" || answer == "true" || body.indexOf("\"allow\":true") >= 0;
    if (!AgentLoop::decideConfirmation(formValue(query, "s"), allow)) {
      // Nothing was waiting: the click arrived late, twice, or for another
      // session. Saying 200 here would teach the page to lie to its user.
      sendResponse(client, 409, "Conflict", "application/json",
                   "{\"ok\":false,\"message\":\"现在没有在等确认的操作：可能已经回答过，"
                   "或者那一轮已经结束\"}",
                   "Cache-Control: no-store\r\n");
      return;
    }
    sendResponse(client, 200, "OK", "application/json",
                 allow ? "{\"ok\":true,\"allow\":true}" : "{\"ok\":true,\"allow\":false}",
                 "Cache-Control: no-store\r\n");
    return;
  }
  if (path == "/api/agent/state") {
    // One view per client: the transcript and the live state of the session the
    // page names, so two people can hold two threads and both survive a reload.
    sendResponse(client, 200, "OK", "application/json",
                 HarnessStore::attachCheckpoint(AgentSession::stateJson(formValue(query, "s")),
                                                UserService::currentUser()),
                 "Cache-Control: no-store\r\n");
    return;
  }
  if (path == "/api/agent/reset") {
    AgentSession::clear(formValue(query, "s"));
    sendResponse(client, 200, "OK", "application/json", "{\"ok\":true}",
                 "Cache-Control: no-store\r\n");
    return;
  }

  if (path == "/api/ai" || path == "/api/agent") {
    // Refuse before the socket is handed over: a budget that has run out is not
    // something the queue can wait for, so it must not spend a stream slot
    // telling the browser it is waiting.
    {
      char why[AUTH_AUDIT_TEXT] = {};
      if (!UserService::beginRun(why, sizeof(why))) {
        String json = F("{\"ok\":false,\"message\":\"");
        // The refusals here come from a fixed table in UserService and none of
        // them contains a quote or a backslash, so they go out as they are.
        json += why;
        json += F("\"}");
        sendResponse(client, 429, "Too Many Requests", "application/json", json,
                     "Cache-Control: no-store\r\n");
        return;
      }
    }
    // A second stream is not free even while it waits: it takes another 12 KB of
    // task stack for the parked request, and when its turn comes it needs its own
    // ~38 KB handshake on top of the one the first run is holding. Measured on
    // 2026-12-06: two sessions plus a workflow trigger drove free heap to 17.9 KB
    // and the http task died with InstrFetchProhibited (a smashed return address,
    // not a clean refusal). So the queue only exists when there is room for it.
    if (AiClient::runBusy() && ESP.getFreeHeap() < AI_STREAM_MIN_FREE_HEAP) {
      UserService::endRun();
      sendResponse(client, 429, "Too Many Requests", "application/json",
                   "{\"ok\":false,\"message\":\"模型正在跑，而且内存不够再排一个人：等这一轮结束再发\"}",
                   "Cache-Control: no-store\r\n");
      return;
    }
    // Hand the socket to a task: a long answer must not freeze the portal, and
    // the page's 停止 button needs /api/agent/stop to still be reachable.
    WiFiClient* owned = new WiFiClient(client);
    const int who = UserService::currentUser();
    const String token = UserService::currentToken();
    const bool started = (path == "/api/agent")
                             ? AgentServer::streamAsync(owned, String(method), body, net_, who, token)
                             : AiServer::streamAsync(owned, String(method), body, net_, who, token);
    if (!started) {
      UserService::endRun();
      delete owned;
      sendResponse(client, 503, "Service Unavailable", "application/json",
                   "{\"ok\":false,\"message\":\"同时在跑的对话已经到上限（AI_MAX_RUNS），排队也超时了：等一会儿再发\"}");
      return;
    }
    detached_ = true;
    return;
  }

  PortalRoutes::Response out;
  PortalRoutes::resolve(method, path, query, host, agent, body, net_, log_, apIp, ssid_, false,
                        out);

  // 不写浏览器缓存：这条板子上的页面与接口一律 `no-store`（由 sendResponseData
  // 统一加），没有 ETag、没有 304。以前按路由给 max-age 的那套已经删掉——渲染
  // 出来的页面里嵌着实时计数，缓存下来那一份不是旧，是错。
  String headers = out.extraHeader;
  // A proxied image or font comes back as raw PSRAM bytes instead of a String,
  // so the copy into the response body never happens.
  if (out.rawLen > 0) {
    sendResponseData(client, out.code, out.reason, out.contentType.c_str(), out.raw, out.rawLen,
                     headers.c_str());
    return;
  }
  sendResponseData(client, out.code, out.reason, out.contentType.c_str(), out.body.c_str(),
                   out.body.length(), headers.c_str());
}
