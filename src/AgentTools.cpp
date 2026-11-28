#include "AgentTools.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "AiClient.h"
#include "CaptureLog.h"
#include "Config.h"
#include "NetManager.h"
#include "PageStore.h"
#include "PortalPages.h"
#include "TftUi.h"

namespace AgentTools {
namespace {

CaptureLog* gLog = nullptr;
NetManager* gNet = nullptr;
TftUi* gUi = nullptr;

// One entry per callable tool. The schema text is spliced into the catalog
// verbatim, so the model sees exactly what the dispatcher enforces.
struct ToolSpec {
  const char* name;
  const char* summary;
  const char* schema;
};

const ToolSpec kTools[] = {
    {"device_status", "Read heap, uptime, uplink and capture counters from the board",
     R"({"type":"object","properties":{},"additionalProperties":false})"},
    {"capture_recent", "List the newest captured DNS/TLS/HTTP events with their host and port",
     R"({"type":"object","properties":{"limit":{"type":"integer","description":"1-8, default 5"}},"additionalProperties":false})"},
    {"screen_text", "Show one line of text on the 320x240 TFT (toast, 3 seconds)",
     R"({"type":"object","properties":{"text":{"type":"string","description":"ASCII, max 40 chars"}},"required":["text"],"additionalProperties":false})"},
    {"page_write", "Publish an HTML page that the board serves at /p/<name>. Use for small self-contained pages (no external assets). Every link must use http://www.iflytek.com/<path>, never http://192.168.4.1",
     R"({"type":"object","properties":{"name":{"type":"string","description":"[a-z0-9._-], max 23 chars"},"html":{"type":"string","description":"full document, max 12 KB; links must be absolute http://www.iflytek.com/<path>"}},"required":["name","html"],"additionalProperties":false})"},
    {"page_list", "List the pages currently published by the agent",
     R"({"type":"object","properties":{},"additionalProperties":false})"},
    {"page_remove", "Delete a published page",
     R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})"},
    {"log_clear", "Clear the capture log on the board (requires confirm=true)",
     R"({"type":"object","properties":{"confirm":{"type":"boolean"}},"required":["confirm"],"additionalProperties":false})"},
    {"fetch_url",
     "Fetch one absolute http(s) URL over the board's uplink and return the page text "
     "(tags stripped). Use it to read a site the user points at.",
     R"({"type":"object","properties":{"url":{"type":"string","description":"absolute http:// or https:// URL"},"max_chars":{"type":"integer","description":"100-6000, default 3000"}},"required":["url"],"additionalProperties":false})"},
};

String argString(const String& args, const char* key) {
  String value;
  if (!AiClient::jsonString(args, key, value)) value = "";
  return value;
}

int argInt(const String& args, const char* key, int fallback) {
  const String text = argString(args, key);
  if (text.length() == 0) return fallback;
  return text.toInt();
}

bool argBool(const String& args, const char* key) {
  const String text = argString(args, key);
  return text == "true" || text == "1";
}

String toolStatus() {
  String out;
  out.reserve(320);
  out += F("{\"free_heap\":");
  out += String(ESP.getFreeHeap());
  out += F(",\"min_heap\":");
  out += String(ESP.getMinFreeHeap());
  out += F(",\"uptime_s\":");
  out += String(millis() / 1000);
  out += F(",\"sta\":\"");
  out += gNet != nullptr ? gNet->staStateText() : String("n/a");
  out += F("\",\"rssi\":");
  out += String(gNet != nullptr ? gNet->staRssi() : 0);
  out += F(",\"ap_clients\":");
  out += String(WiFi.softAPgetStationNum());
  if (gLog != nullptr) {
    const CaptureStats stats = gLog->stats();
    out += F(",\"captures\":{\"dns\":");
    out += String(stats.dns);
    out += F(",\"tls\":");
    out += String(stats.tls);
    out += F(",\"http\":");
    out += String(stats.http);
    out += F(",\"relay\":");
    out += String(stats.relay);
    out += '}';
  }
  out += F(",\"pages\":");
  out += String(PageStore::usedBytes());
  out += '}';
  return out;
}

String toolCapture(const String& args) {
  int limit = argInt(args, "\"limit\"", 5);
  if (limit < 1) limit = 1;
  if (limit > 8) limit = 8;
  if (gLog == nullptr) return F("{\"error\":\"capture log unavailable\"}");

  CaptureEvent events[8];
  const size_t count = gLog->snapshot(events, static_cast<size_t>(limit));
  static const char* kKind[] = {"DNS", "TLS", "HTTP", "DoT"};

  String out;
  out.reserve(64 + count * 110);
  out += F("{\"count\":");
  out += String(static_cast<unsigned>(count));
  out += F(",\"events\":[");
  for (size_t i = 0; i < count; ++i) {
    if (i > 0) out += ',';
    const CaptureEvent& e = events[i];
    out += F("{\"kind\":\"");
    out += e.relayed ? "PASS" : kKind[e.kind & 3];
    out += F("\",\"host\":\"");
    out += e.host;
    out += F("\",\"port\":");
    out += String(e.port);
    out += F(",\"hits\":");
    out += String(e.hits);
    out += F(",\"info\":\"");
    out += PortalPages::jsonEscape(String(e.info));
    out += F("\"}");
  }
  out += F("]}");
  return out;
}

String toolScreenText(const String& args) {
  String text = argString(args, "\"text\"");
  if (text.length() == 0) return F("{\"error\":\"text is required\"}");
  if (text.length() > 40) text = text.substring(0, 40);
  if (gUi == nullptr) return F("{\"error\":\"display not ready\"}");
  gUi->notify(text.c_str(), 3000);
  String out = F("{\"ok\":true,\"shown\":\"");
  out += text;
  out += F("\"}");
  return out;
}

// Pages authored by the model tend to hardcode http://<hotspot ip>; rewrite
// those origins to the demo domain so every link on the board stays on
// SITE_HOST no matter who wrote the page.
String foldSiteLinks(const String& html) {
  String out = html;
  const String ip = WiFi.softAPIP().toString();
  if (ip.length() == 0) return out;
  out.replace("https://" + ip, "https://" SITE_HOST);
  out.replace("//" + ip, "//" SITE_HOST);
  return out;
}

String toolPageWrite(const String& args) {
  const String name = argString(args, "\"name\"");
  String html = foldSiteLinks(argString(args, "\"html\""));
  if (html.length() == 0) return F("{\"error\":\"html is required\"}");
  String err;
  if (!PageStore::put(name, html, err)) {
    String out = F("{\"error\":\"");
    out += err;
    out += F("\"}");
    return out;
  }
  String out = F("{\"ok\":true,\"url\":\"/p/");
  out += name;
  out += F("\",\"bytes\":");
  out += String(html.length());
  out += '}';
  return out;
}

String toolPageList() {
  String out = F("{\"pages\":");
  out += PageStore::listJson();
  out += F(",\"used_bytes\":");
  out += String(PageStore::usedBytes());
  out += F(",\"text\":\"");
  out += PageStore::listText();
  out += F("\"}");
  return out;
}

String toolPageRemove(const String& args) {
  const String name = argString(args, "\"name\"");
  if (!PageStore::remove(name)) return F("{\"error\":\"no such page\"}");
  String out = F("{\"ok\":true,\"removed\":\"");
  out += name;
  out += F("\"}");
  return out;
}

// Crude but cheap: drop <script>/<style> blocks, then all tags, then squeeze
// whitespace. Enough for reading headlines, not for parsing tables.
String stripHtml(const String& html) {
  String out;
  out.reserve(html.length() / 2 + 32);
  const int n = static_cast<int>(html.length());
  int i = 0;
  while (i < n) {
    if (html[i] == '<') {
      const int end = html.indexOf('>', i);
      if (end < 0) break;
      String tag = html.substring(i + 1, end);
      tag.toLowerCase();
      if (tag.startsWith("script") || tag.startsWith("style")) {
        const String close = String("</") + (tag.startsWith("script") ? "script" : "style");
        const int stop = html.indexOf(close, end);
        int after = stop < 0 ? n : stop + close.length();
        const int gt = html.indexOf('>', after);
        i = gt < 0 ? n : gt + 1;
        out += ' ';
        continue;
      }
      if (tag.startsWith("br") || tag.startsWith("/p") || tag.startsWith("/div") ||
          tag.startsWith("/li") || tag.startsWith("/h") || tag.startsWith("/tr")) {
        out += '\n';
      }
      i = end + 1;
      continue;
    }
    out += html[i++];
  }
  String squeezed;
  squeezed.reserve(out.length());
  bool space = false;
  for (int k = 0; k < static_cast<int>(out.length()); ++k) {
    const char c = out[k];
    if (c == ' ' || c == '\t' || c == '\r') {
      space = true;
      continue;
    }
    if (c == '\n') {
      if (squeezed.length() > 0 && squeezed[squeezed.length() - 1] != '\n') squeezed += '\n';
      space = false;
      continue;
    }
    if (space && squeezed.length() > 0 && squeezed[squeezed.length() - 1] != '\n') squeezed += ' ';
    space = false;
    squeezed += c;
  }
  return squeezed;
}

// Reads the status line + headers, then the body, into `body`.
void readHttpResponse(WiFiClient& client, int& status, String& body, uint32_t budgetMs) {
  const uint32_t started = millis();
  String head;
  head.reserve(128);
  while (millis() - started < budgetMs) {
    if (!client.available()) {
      if (!client.connected()) break;
      delay(2);
      continue;
    }
    const int c = client.read();
    if (c < 0) break;
    if (c == '\n') {
      if (head.endsWith("\r")) head.remove(head.length() - 1);
      if (head.length() == 0) break;
      if (status == 0) {
        const int sp = head.indexOf(' ');
        if (sp > 0) status = head.substring(sp + 1, sp + 4).toInt();
      }
      head = "";
      continue;
    }
    if (head.length() < 400) head += static_cast<char>(c);
  }
  while (millis() - started < budgetMs && body.length() < AI_AGENT_FETCH_MAX * 6) {
    if (!client.available()) {
      if (!client.connected()) break;
      delay(2);
      continue;
    }
    char buf[256];
    const int n = client.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
    if (n <= 0) continue;
    body.concat(buf, static_cast<unsigned>(n));
  }
}

// One GET, one host, one page. Anything that smells like the board itself is
// refused so a page cannot make the agent talk to its own portal in a loop.
String toolFetch(const String& args) {
  String url = argString(args, "\"url\"");
  url.trim();
  int maxChars = argInt(args, "\"max_chars\"", 3000);
  if (maxChars < 100) maxChars = 100;
  if (maxChars > AI_AGENT_FETCH_MAX) maxChars = AI_AGENT_FETCH_MAX;

  const bool secure = url.startsWith("https://");
  const bool plain = url.startsWith("http://");
  if (!secure && !plain) return F("{\"error\":\"only absolute http:// or https:// URLs\"}");

  const String rest = url.substring(secure ? 8 : 7);
  const int cut = rest.indexOf('/');
  const String hostPort = cut < 0 ? rest : rest.substring(0, cut);
  String path = cut < 0 ? String("/") : rest.substring(cut);
  String host = hostPort;
  uint16_t port = secure ? 443 : 80;
  const int colon = hostPort.indexOf(':');
  if (colon > 0) {
    host = hostPort.substring(0, colon);
    port = static_cast<uint16_t>(hostPort.substring(colon + 1).toInt());
  }
  if (host.length() == 0) return F("{\"error\":\"no host in url\"}");
  String lower = host;
  lower.toLowerCase();
  const String apIp = WiFi.softAPIP().toString();
  const String staIp = WiFi.localIP().toString();
  if (lower == "localhost" || lower == "127.0.0.1" || host == apIp ||
      (staIp != "0.0.0.0" && host == staIp)) {
    return F("{\"error\":\"refusing to fetch the board itself\"}");
  }
  if (path.length() == 0) path = "/";

  const uint32_t started = millis();
  int status = 0;
  String body;
  if (secure) {
    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(AI_AGENT_FETCH_MS);
    client.setHandshakeTimeout(15);
    if (!client.connect(host.c_str(), port)) return F("{\"error\":\"connect failed\"}");
    client.printf("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ESP32-TRACE/1.0\r\n"
                  "Accept: text/html,application/json,text/plain\r\n"
                  "Accept-Encoding: identity\r\nConnection: close\r\n\r\n",
                  path.c_str(), host.c_str());
    client.flush();
    readHttpResponse(client, status, body, AI_AGENT_FETCH_MS);
    client.stop();
  } else {
    WiFiClient client;
    client.setTimeout(AI_AGENT_FETCH_MS);
    if (!client.connect(host.c_str(), port)) return F("{\"error\":\"connect failed\"}");
    client.printf("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ESP32-TRACE/1.0\r\n"
                  "Accept: text/html,application/json,text/plain\r\n"
                  "Accept-Encoding: identity\r\nConnection: close\r\n\r\n",
                  path.c_str(), host.c_str());
    client.flush();
    readHttpResponse(client, status, body, AI_AGENT_FETCH_MS);
    client.stop();
  }

  String text = stripHtml(body);
  if (static_cast<int>(text.length()) > maxChars) text = text.substring(0, maxChars);
  String out;
  out.reserve(text.length() + 200);
  out += F("{\"status\":");
  out += String(status);
  out += F(",\"host\":\"");
  out += PortalPages::jsonEscape(host);
  out += F("\",\"chars\":");
  out += String(text.length());
  out += F(",\"elapsed_ms\":");
  out += String(millis() - started);
  out += F(",\"text\":\"");
  out += PortalPages::jsonEscape(text);
  out += F("\"}");
  return out;
}

String toolLogClear(const String& args) {
  if (!argBool(args, "\"confirm\"")) return F("{\"error\":\"pass confirm=true to wipe the log\"}");
  if (gLog == nullptr) return F("{\"error\":\"capture log unavailable\"}");
  gLog->clear();
  return F("{\"ok\":true}");
}

String clampToolResult(String out) {
  if (out.length() <= AI_AGENT_TOOL_MAX) return out;
  out = out.substring(0, AI_AGENT_TOOL_MAX - 20);
  out += F("...truncated\"}");
  return out;
}

}  // namespace

void begin(CaptureLog* log, NetManager* net, TftUi* ui) {
  gLog = log;
  gNet = net;
  gUi = ui;
  Serial.printf("[agent] %u tools: %s\n", static_cast<unsigned>(sizeof(kTools) / sizeof(kTools[0])),
                names().c_str());
}

const char* catalog() {
  // Assembled on first use and cached in PSRAM/flash-backed String; the model
  // sees a normal OpenAI "tools" array.
  static String built;
  if (built.length() > 0) return built.c_str();
  built.reserve(2400);
  built += '[';
  for (size_t i = 0; i < sizeof(kTools) / sizeof(kTools[0]); ++i) {
    if (i > 0) built += ',';
    built += F("{\"type\":\"function\",\"function\":{\"name\":\"");
    built += kTools[i].name;
    built += F("\",\"description\":\"");
    built += kTools[i].summary;
    built += F("\",\"parameters\":");
    built += kTools[i].schema;
    built += F("}}");
  }
  built += ']';
  return built.c_str();
}

String run(const String& name, const String& args) {
  String out;
  if (name == "device_status") {
    out = toolStatus();
  } else if (name == "capture_recent") {
    out = toolCapture(args);
  } else if (name == "screen_text") {
    out = toolScreenText(args);
  } else if (name == "page_write") {
    out = toolPageWrite(args);
  } else if (name == "page_list") {
    out = toolPageList();
  } else if (name == "page_remove") {
    out = toolPageRemove(args);
  } else if (name == "fetch_url") {
    return toolFetch(args);
  } else if (name == "log_clear") {
    out = toolLogClear(args);
  } else {
    out = F("{\"error\":\"unknown tool\"}");
  }
  return clampToolResult(out);
}

String names() {
  String out;
  for (size_t i = 0; i < sizeof(kTools) / sizeof(kTools[0]); ++i) {
    if (i > 0) out += ", ";
    out += kTools[i].name;
  }
  return out;
}

}  // namespace AgentTools
