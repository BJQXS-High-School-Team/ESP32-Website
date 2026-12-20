#include "UiKit.h"
#include "PortalPages.h"

#include <stdio.h>
#include <memory>

#include "Config.h"
#include "UserService.h"

namespace {

const char* kindLabel(CaptureKind kind) {
  switch (kind) {
    case CAP_DNS: return "DNS";
    case CAP_TLS: return "TLS";
    case CAP_HTTP: return "HTTP";
    case CAP_DOT: return "DOT";
    default: return "?";
  }
}

const char* kindColor(CaptureKind kind) {
  switch (kind) {
    case CAP_DNS: return "#4fc3f7";
    case CAP_TLS: return "#ffb74d";
    case CAP_HTTP: return "#81c784";
    case CAP_DOT: return "#ba68c8";
    default: return "#90a4ae";
  }
}

String ago(uint32_t ms) {
  const uint32_t seconds = ms / 1000UL;
  char buf[24];
  if (seconds < 60) {
    snprintf(buf, sizeof(buf), "%lus", static_cast<unsigned long>(seconds));
  } else if (seconds < 3600) {
    snprintf(buf, sizeof(buf), "%lum%02lus", static_cast<unsigned long>(seconds / 60),
             static_cast<unsigned long>(seconds % 60));
  } else {
    snprintf(buf, sizeof(buf), "%luh%02lum", static_cast<unsigned long>(seconds / 3600),
             static_cast<unsigned long>((seconds % 3600) / 60));
  }
  return String(buf);
}

const char* kStyle =
    "<style>"
    /* 全部挂在 #dash 下面：tokens、表格、按钮都由 /ui.css 提供，这里只剩这一页
       自己的看板排版（统计卡片、请求表、站点索引）。 */
    "#dash .sub{color:var(--dim);font-size:12px;margin:0 0 14px}"
    "#dash .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(120px,1fr));gap:10px;margin:0 0 16px}"
    "#dash .card{background:var(--surface);border:1px solid var(--line);border-radius:10px;padding:10px 12px}"
    "#dash .card b{display:block;font-size:22px;font-weight:600;font-variant-numeric:tabular-nums}"
    "#dash .card span{color:var(--dim);font-size:11px;text-transform:uppercase;letter-spacing:.6em}"
    "#dash table{width:100%;border-collapse:collapse;font-size:13px}"
    "#dash th{text-align:left;color:var(--dim);font-weight:500;font-size:11px;text-transform:uppercase;"
    "letter-spacing:.06em;padding:6px 8px;border-bottom:1px solid var(--line)}"
    "#dash td{padding:7px 8px;border-bottom:1px solid var(--line);vertical-align:top;font-family:ui-monospace,"
    "SFMono-Regular,Menlo,Consolas,monospace;font-size:12px}"
    "#dash tr.hit td{background:rgba(255,183,77,.07)}"
    "#dash .tag{display:inline-block;padding:1px 6px;border-radius:999px;font-size:10px;letter-spacing:.5px;"
    "font-family:inherit}"
    "#dash .muted{color:var(--dim)}"
    "#dash .warn{background:#2a1d10;border:1px solid #5b4020;color:#ffcc80;padding:10px 12px;"
    "border-radius:10px;font-size:12.5px;margin:0 0 16px}"
    "#dash .sites{display:flex;flex-wrap:wrap;gap:14px;margin:0 0 18px}"
    "#dash .sites a{flex:1 1 168px;min-width:158px;display:block;text-decoration:none;color:var(--text);"
    "background:var(--surface);border:1px solid var(--line);border-radius:12px;padding:12px 14px}"
    "#dash .sites a:hover{border-color:var(--accent);background:var(--surface-2)}"
    "#dash .sites b{display:block;font-size:15px;font-weight:600;margin:0 0 4px}"
    "#dash .sites span{display:block;color:var(--dim);font-size:11.5px;line-height:1.45}"
    "#dash .sites em{display:block;margin-top:8px;color:var(--accent);font-style:normal;font-size:11px;"
    "font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;word-break:break-all}"
    "</style>";

// Root-site navigation: every page is one tap away, and every entry is written
// against the demo origin (SITE_ORIGIN, i.e. http://www.iflytek.com) instead of
// the AP address, so a link the user copies or reopens still looks like the
// site the DNS hijack pretends to be. The chat/AI entries stay on plain HTTP so
// nothing has to bounce off :443.

}  // namespace

String PortalPages::escape(const String& text) {
  String out;
  out.reserve(text.length() + 8);
  for (size_t i = 0; i < text.length(); ++i) {
    const char c = text[i];
    switch (c) {
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '&': out += "&amp;"; break;
      case '"': out += "&quot;"; break;
      default: out += c; break;
    }
  }
  return out;
}

String PortalPages::jsonEscape(const String& text) {
  String out;
  out.reserve(text.length() + 16);
  for (size_t i = 0; i < text.length(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    switch (c) {
      case '"': out += F("\\\""); break;
      case '\\': out += F("\\\\"); break;
      case '\n': out += F("\\n"); break;
      case '\r': break;
      case '\t': out += F("\\t"); break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
        break;
    }
  }
  return out;
}

String PortalPages::capture(const String& host, const String& path, const String& agent) {
  String html;
  html.reserve(2200);
  html += F("<!doctype html><html lang=\"zh\"><head><meta charset=\"utf-8\">");
  html += F("<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">");
  html += F("<title>请求已被 ESP32 捕获</title>");
  html += kStyle;
  html += F("</head><body><h1>请求已被捕获</h1>");
  html += F("<div class=\"sub\">这台 ESP32-S3 接管了 DNS，正在把你访问的站点画在它的 2.8 寸屏上。</div>");
  html += F("<div class=\"warn\">你看到的不是真实站点。DNS 已指向 <b>192.168.4.1</b>，");
  html += F("证书由板载 CA 签发，用来演示 HTTPS 请求同样可见。</div>");
  html += F("<div class=\"grid\">");
  html += F("<div class=\"card\"><span>Host</span><b style=\"font-size:15px\">");
  html += escape(host);
  html += F("</b></div><div class=\"card\"><span>Path</span><b style=\"font-size:15px\">");
  html += escape(path);
  html += F("</b></div></div>");
  if (agent.length() > 0) {
    html += F("<p class=\"muted\" style=\"font-family:ui-monospace,monospace;font-size:11.5px\">");
    html += escape(agent);
    html += F("</p>");
  }
  html += F("<p><a href=\"" SITE_ORIGIN "/\">查看板载看板</a> · <a href=\"" SITE_ORIGIN
            "/ca.crt\">下载 CA 证书</a> · ");
  html += F("<a href=\"" SITE_ORIGIN "/api/log\">JSON</a></p>");
  html += F("</div>\n</main></div></div>\n<script src=\"/shell.js\"></script>\n</body></html>");
  return html;
}

// Request-owned snapshots live in PSRAM; asynchronous handlers may overlap.
String PortalPages::dashboard(const CaptureLog& log, const String& apIp, const String& ssid) {
  std::unique_ptr<CaptureEvent, decltype(&free)> snapshot(
      static_cast<CaptureEvent*>(ps_malloc(sizeof(CaptureEvent) * CAPTURE_LOG_CAPACITY)), &free);
  CaptureEvent* events = snapshot.get();
  const size_t count = log.snapshot(events, CAPTURE_LOG_CAPACITY);
  const CaptureStats stats = log.stats();

  String html;
  html.reserve(8400);
  html += F("<!doctype html><html lang=\"zh\"><head><meta charset=\"utf-8\">");
  html += F("<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">");
  html += F("<meta http-equiv=\"refresh\" content=\"3\">");
  html += F("<title>IFLYTEK TRACE</title>");
  html += UiKit::head();
  html += kStyle;
  html += F("</head><body>");
  html += UiKit::shell("/dashboard", "看板", "");
  html += F("<div id=\"dash\"><p class=\"sub\">AP ");
  html += escape(ssid);
  html += F(" · DNS ");
  html += apIp;
  html += F(" · 明文/解密请求 ");
  html += String(static_cast<unsigned long>(stats.portal));
  html += F("</p>");

  // Sub-site index: every page the board serves, one tile each, spaced by the
  // flex gap so the entries stay visually separate on narrow phone screens.
  static const struct {
    const char* path;
    const char* title;
    const char* note;
  } kSites[] = {
      {"/music", "音乐", "网易云搜索、我的歌单与连续播放"},
      {"/chat", "聊天室", "同一热点下互发消息，只存在板子 RAM"},
      {"/ai", "AI 对话", "板载 TLS 转发 Command Code 的 SSE 流"},
      {"/agent", "Agent", "工具调用面板：状态、抓包、发布网页"},
      {"/p", "网页列表", "agent 用 page_write 发布过的页面"},
#if WEB_PROXY_ENABLED
      {"/web", "网页代理", "板子替你去抓外站，图片进 PSRAM 缓存"},
#endif
      {"/setup", "配置", "配网 / Wi-Fi 扫描 / 状态 / API key"},
  };
  html += F("<div class=\"sites\">");
  for (size_t i = 0; i < sizeof(kSites) / sizeof(kSites[0]); ++i) {
    html += F("<a href=\"");
    html += kSites[i].path;
    html += F("\"><b>");
    html += kSites[i].title;
    html += F("</b><span>");
    html += kSites[i].note;
    html += F("</span><em>");
    html += kSites[i].path;
    html += F("</em></a>");
  }
  html += F("</div>");

  html += F("<div class=\"grid\">");

  auto card = [&html](const char* label, uint32_t value) {
    html += F("<div class=\"card\"><span>");
    html += label;
    html += F("</span><b>");
    html += String(static_cast<unsigned long>(value));
    html += F("</b></div>");
  };
  card("DNS", stats.dns);
  card("TLS", stats.tls);
  card("HTTP", stats.http);
  card("DoT", stats.dot);
  card("bytes", stats.bytes);
  html += F("</div>");

  if (count == 0) {
    html += F("<p class=\"muted\">还没有请求。把设备的 DNS 指向这里，然后访问任意站点。</p>");
  } else {
    html += F("<table><thead><tr><th>类型</th><th>主机 / 请求</th><th>来源</th>");
    html += F("<th>次数</th><th>最近</th></tr></thead><tbody>");
    for (size_t i = 0; i < count; ++i) {
      const CaptureEvent& e = events[i];
      html += e.iflytek ? F("<tr class=\"hit\">") : F("<tr>");
      html += F("<td><span class=\"tag\" style=\"color:");
      html += kindColor(e.kind);
      html += F(";background:rgba(255,255,255,.05)\">");
      html += kindLabel(e.kind);
      html += F("</span></td><td>");
      html += escape(String(e.host));
      if (e.info[0] != '\0') {
        html += F("<br><span class=\"muted\">");
        html += escape(String(e.info));
        html += F("</span>");
      }
      html += F("</td><td class=\"muted\">");
      html += escape(String(e.peer));
      html += F(":");
      html += String(e.port);
      html += F("</td><td>");
      html += String(e.hits);
      html += F("</td><td class=\"muted\">");
      html += ago(millis() - e.lastMs);
      html += F("</td></tr>");
    }
    html += F("</tbody></table>");
  }

  html += F("<p style=\"margin-top:18px\"><a href=\"/ca.crt\">下载 CA 证书</a> · ");
  html += F("<a href=\"/api/log\">JSON</a> · <a href=\"/api/clear\">清空</a></p>");
  html += F("</body></html>");
  return html;
}

String PortalPages::logJson(const CaptureLog& log) {
  std::unique_ptr<CaptureEvent, decltype(&free)> snapshot(
      static_cast<CaptureEvent*>(ps_malloc(sizeof(CaptureEvent) * CAPTURE_LOG_CAPACITY)), &free);
  CaptureEvent* events = snapshot.get();
  const size_t count = log.snapshot(events, CAPTURE_LOG_CAPACITY);
  const CaptureStats stats = log.stats();

  String json;
  json.reserve(2000 + count * 160);
  json += F("{\"stats\":{\"dns\":");
  json += String(static_cast<unsigned long>(stats.dns));
  json += F(",\"tls\":");
  json += String(static_cast<unsigned long>(stats.tls));
  json += F(",\"http\":");
  json += String(static_cast<unsigned long>(stats.http));
  json += F(",\"dot\":");
  json += String(static_cast<unsigned long>(stats.dot));
  json += F(",\"portal\":");
  json += String(static_cast<unsigned long>(stats.portal));
  json += F(",\"bytes\":");
  json += String(static_cast<unsigned long>(stats.bytes));
  json += F("},\"events\":[");
  for (size_t i = 0; i < count; ++i) {
    const CaptureEvent& e = events[i];
    if (i > 0) json += ',';
    json += F("{\"kind\":\"");
    json += kindLabel(e.kind);
    // jsonEscape, not escape: the latter is the HTML escaper and turns `->` into
    // `-&gt;` and lets control bytes through, which made the whole document
    // unparseable the moment a C5 log line carried a stray 0x01.
    json += F("\",\"host\":\"");
    json += jsonEscape(String(e.host));
    json += F("\",\"info\":\"");
    json += jsonEscape(String(e.info));
    json += F("\",\"peer\":\"");
    json += jsonEscape(String(e.peer));
    json += F("\",\"port\":");
    json += String(e.port);
    json += F(",\"hits\":");
    json += String(e.hits);
    json += F(",\"decrypted\":");
    json += e.decrypted ? F("true") : F("false");
    json += F(",\"iflytek\":");
    json += e.iflytek ? F("true") : F("false");
    json += F(",\"age_ms\":");
    json += String(static_cast<unsigned long>(millis() - e.lastMs));
    json += F("}");
  }
  json += F("]}");
  return json;
}

String PortalPages::notFound() {
  return String(F("<!doctype html><meta charset=\"utf-8\"><title>404</title>"
                  "<body style=\"background:#0b0f14;color:#e6edf3;font:14px sans-serif;padding:24px\">"
                  "<h1 style=\"font-size:18px\">404</h1><p>没有这个资源。</p>"
                  "<p><a style=\"color:#4fc3f7\" href=\"" SITE_ORIGIN "/\">返回看板</a></p>"));
}

bool PortalPages::isIflytekHost(const String& host) {
  if (host.length() == 0) return false;
  String name = host;
  name.toLowerCase();
  const int colon = name.indexOf(':');
  if (colon >= 0) name = name.substring(0, colon);
  while (name.endsWith(".")) name.remove(name.length() - 1);  // "www.iflytek.com."
  // Exactly one name is hijacked. Other iflytek names (mail./sso./apex/…) keep
  // their real address and are pass-through, so the demo stays out of their way.
  return name == F("www.iflytek.com");
}
