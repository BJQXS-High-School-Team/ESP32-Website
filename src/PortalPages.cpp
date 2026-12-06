#include "PortalPages.h"

#include <stdio.h>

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
    ":root{color-scheme:dark}"
    "*{box-sizing:border-box}"
    "body{margin:0;padding:18px;background:#0b0f14;color:#e6edf3;"
    "font:14px/1.5 -apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,'Helvetica Neue',sans-serif}"
    "h1{font-size:19px;margin:0 0 4px;letter-spacing:.4px}"
    ".sub{color:#8b98a5;font-size:12px;margin-bottom:16px}"
    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(120px,1fr));gap:10px;margin-bottom:16px}"
    ".card{background:#131a23;border:1px solid #1f2a36;border-radius:10px;padding:10px 12px}"
    ".card b{display:block;font-size:22px;font-weight:600}"
    ".card span{color:#8b98a5;font-size:11px;text-transform:uppercase;letter-spacing:.6px}"
    "table{width:100%;border-collapse:collapse;font-size:13px}"
    "th{text-align:left;color:#8b98a5;font-weight:500;font-size:11px;text-transform:uppercase;"
    "letter-spacing:.6px;padding:6px 8px;border-bottom:1px solid #1f2a36}"
    "td{padding:7px 8px;border-bottom:1px solid #151d26;vertical-align:top;font-family:ui-monospace,"
    "SFMono-Regular,Menlo,Consolas,monospace;font-size:12px}"
    "tr.hit td{background:rgba(255,183,77,.07)}"
    ".tag{display:inline-block;padding:1px 6px;border-radius:999px;font-size:10px;letter-spacing:.5px;"
    "font-family:inherit}"
    ".muted{color:#8b98a5}"
    ".warn{background:#2a1d10;border:1px solid #5b4020;color:#ffcc80;padding:10px 12px;"
    "border-radius:10px;font-size:12.5px;margin-bottom:16px}"
    "a{color:#4fc3f7}"
    ".nav{display:flex;flex-wrap:wrap;gap:8px;margin:0 0 16px}"
    ".nav a{display:inline-flex;align-items:baseline;gap:7px;padding:7px 12px;border-radius:10px;"
    "background:#131a23;border:1px solid #1f2a36;color:#e6edf3;text-decoration:none;font-size:13.5px}"
    ".nav a:hover{border-color:#2f6bff}"
    ".nav a.cur{background:rgba(79,195,247,.12);border-color:#4fc3f7;color:#d6f1ff}"
    ".nav small{color:#8b98a5;font-size:11px}"
    // Sub-site index on the board's home page: one card per page the board
    // serves, spaced apart so the tiles never read as one long link soup.
    ".sites{display:flex;flex-wrap:wrap;gap:14px;margin:0 0 18px}"
    ".sites a{flex:1 1 168px;min-width:158px;display:block;text-decoration:none;color:#e6edf3;"
    "background:#131a23;border:1px solid #1f2a36;border-radius:12px;padding:12px 14px}"
    ".sites a:hover{border-color:#2f6bff;background:#16202b}"
    ".sites b{display:block;font-size:15px;font-weight:600;margin:0 0 4px}"
    ".sites span{display:block;color:#8b98a5;font-size:11.5px;line-height:1.45}"
    ".sites em{display:block;margin-top:8px;color:#4fc3f7;font-style:normal;font-size:11px;"
    "font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;word-break:break-all}"
    "</style>";

// Root-site navigation: every page is one tap away, and every entry is written
// against the demo origin (SITE_ORIGIN, i.e. http://www.iflytek.com) instead of
// the AP address, so a link the user copies or reopens still looks like the
// site the DNS hijack pretends to be. The chat/AI entries stay on plain HTTP so
// nothing has to bounce off :443.
String navHtml(int active) {
  struct Item {
    const char* path;
    const char* label;
    const char* note;
  };
  static const Item kItems[] = {
      {"/", "看板", "请求列表"},   {"/chat", "聊天室", "局域网互发"},
      {"/ai", "AI 对话", "Command Code"}, {"/agent", "Agent", "工具调用"},
      {"/p", "网页", "agent 发布"},
  {"/cloud", "仓库", "断电不丢"},
  {"/ota", "固件", "在线升级"},
  {"/play", "街机厅", "离线可玩"},
#if WEB_PROXY_ENABLED
      {"/web", "代理", "抓外站"},
#endif
      {"/setup", "配置", "WiFi"},
  };
  String out;
  out.reserve(480);
  out += F("<div class=\"nav\">");
  const int kCount = sizeof(kItems) / sizeof(kItems[0]);
  for (int i = 0; i < kCount; ++i) {
    out += (i == active) ? F("<a class=\"cur\" href=\"") : F("<a href=\"");
    out += SITE_ORIGIN;
    out += kItems[i].path;
    out += F("\">");
    out += kItems[i].label;
    out += F(" <small>");
    out += kItems[i].note;
    out += F("</small></a>");
  }
  // Sign out is a link, not a form: it is a GET that clears the cookie and
  // redirects, so it works from a bookmark and from a phone with no JS.
  // Accounts sits beside it because it is about the person, not about the
  // device, and it only appears for an admin — the portal would refuse the URL
  // anyway, but a link that always 403s is a link that teaches nothing.
  if (UserService::role(UserService::currentUser()) == AUTH_ROLE_ADMIN) {
    out += F("<a href=\"");
    out += SITE_ORIGIN;
    out += F("/accounts\">账号 <small>成员与审计</small></a>");
    // Skills ride beside accounts because both are admin tools: a switch here
    // changes the prompt every account's agent runs against.
    out += F("<a href=\"");
    out += SITE_ORIGIN;
    out += F("/skills\">技能 <small>提示词开关</small></a>");
    // The studio is the only place a person can edit an app without asking the
    // agent, so it sits with the other admin tools rather than in the tab bar.
    out += F(" &middot; <a href=\"");
    out += SITE_ORIGIN;
    out += F("/studio\">工作台 <small>改应用</small></a>");
    out += F(" &middot; <a href=\"");
    out += SITE_ORIGIN;
    out += F("/workflows\">工作流 <small>定时任务</small></a>");
    out += F(" &middot; <a href=\"");
    out += SITE_ORIGIN;
    out += F("/backup\">备份 <small>导出/恢复</small></a>");
    out += F(" &middot; <a href=\"");
    out += SITE_ORIGIN;
    out += F("/apps\">应用 <small>统计</small></a>");
  }
  out += F("<a href=\"");
  out += SITE_ORIGIN;
  out += F("/api/logout\">账号 <small>退出</small></a>");
  out += F("</div>");
  return out;
}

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
  html += F("</body></html>");
  return html;
}

// 首页和 /api/log 各要一份事件快照：原来两个函数各自持有一块
// CaptureEvent[CAPTURE_LOG_CAPACITY]（每块 15,360 B 静态 RAM，两块就是 30 KB）。
// 它们都只在 HTTP 任务里、渲染自己的那份输出时被调用，不会互相调用，所以共
// 用一块就够——省下的 15 KB 正是 TLS 握手最需要的那种"连续内部内存"。
static CaptureEvent gEvents[CAPTURE_LOG_CAPACITY];

String PortalPages::dashboard(const CaptureLog& log, const String& apIp, const String& ssid) {
  CaptureEvent* events = gEvents;
  const size_t count = log.snapshot(events, CAPTURE_LOG_CAPACITY);
  const CaptureStats stats = log.stats();

  String html;
  html.reserve(8400);
  html += F("<!doctype html><html lang=\"zh\"><head><meta charset=\"utf-8\">");
  html += F("<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">");
  html += F("<meta http-equiv=\"refresh\" content=\"3\">");
  html += F("<title>IFLYTEK TRACE</title>");
  html += kStyle;
  html += F("</head><body><h1>IFLYTEK TRACE</h1><div class=\"sub\">AP ");
  html += escape(ssid);
  html += F(" · DNS ");
  html += apIp;
  html += F(" · 明文/解密请求 ");
  html += String(static_cast<unsigned long>(stats.portal));
  html += F("</div>");
  html += navHtml(0);

  // Sub-site index: every page the board serves, one tile each, spaced by the
  // flex gap so the entries stay visually separate on narrow phone screens.
  static const struct {
    const char* path;
    const char* title;
    const char* note;
  } kSites[] = {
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
    html += F("<a href=\"" SITE_ORIGIN);
    html += kSites[i].path;
    html += F("\"><b>");
    html += kSites[i].title;
    html += F("</b><span>");
    html += kSites[i].note;
    html += F("</span><em>");
    html += SITE_HOST;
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

  html += F("<p style=\"margin-top:18px\"><a href=\"" SITE_ORIGIN "/ca.crt\">下载 CA 证书</a> · ");
  html += F("<a href=\"" SITE_ORIGIN "/api/log\">JSON</a> · <a href=\"" SITE_ORIGIN "/api/clear\">清空</a></p>");
  html += F("</body></html>");
  return html;
}

String PortalPages::logJson(const CaptureLog& log) {
  CaptureEvent* events = gEvents;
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
    json += F("\",\"host\":\"");
    json += escape(String(e.host));
    json += F("\",\"info\":\"");
    json += escape(String(e.info));
    json += F("\",\"peer\":\"");
    json += escape(String(e.peer));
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

String PortalPages::etagOf(const String& body) {
  return etagOf(body.c_str(), body.length());
}

String PortalPages::etagOf(const char* data, size_t length) {
  // FNV-1a, 32 bit: tiny, deterministic, and good enough to notice any byte that
  // changed in a rendered page.
  uint32_t hash = 2166136261u;
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);
  for (size_t i = 0; i < length; ++i) {
    hash ^= bytes[i];
    hash *= 16777619u;
  }
  char tag[16];
  snprintf(tag, sizeof(tag), "\"%08lx\"", static_cast<unsigned long>(hash));
  return String(tag);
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
