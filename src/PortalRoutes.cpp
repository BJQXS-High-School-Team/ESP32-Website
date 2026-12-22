#include "device_routes.h"
#include "MusicApi.h"
#include "MusicPage.h"
#include "native_io.h"
#include "native_stream.h"
#include "SystemMonitor.h"
#include "Cloud.h"
#include "CloudPage.h"
#include "CloudSync.h"
#include "AgentSession.h"
#include "AgentLoop.h"
#include "AiClient.h"
#include "CommandCode.h"
#include "AgentPage.h"
#include "AiProvider.h"
#include "AiKey.h"
#include "AiPage.h"
#include "ConfigPage.h"
#include "MonitorPage.h"
#include "ImageStore.h"
#include "QrJs.h"
#include "lwip/netdb.h"
#include "C5Link.h"
#include "StorageService.h"
#include "CaptureLog.h"
#include "EventBus.h"
#include "PsramJson.h"
#include "PsramString.h"
#include "ChatStore.h"
#include "UserService.h"
#include "SkillService.h"
#include "HarnessStore.h"
#include "SessionStore.h"
#include "AppManager.h"
#include "WorkspaceStore.h"
#include "KnowledgeStore.h"
#include "PageStore.h"
#include "SyncStore.h"
#include "BackupStore.h"
#include "PortalPages.h"
#include "UiKit.h"
#include "UiRuntime.h"
#include "DesktopPage.h"
#include "KnowledgePage.h"
#include "ChatPage.h"
#include "PlayPage.h"
#include "AccountsPage.h"
#include "LoginPage.h"
#include "AppsPage.h"
#include "SkillsPage.h"
#include "StudioPage.h"
#include "WorkflowsPage.h"
#include "BackupPage.h"
#include "DuelRoom.h"
#include "BuiltinGames.h"
#include "PortalRoutes.h"
#include "appdata_core.h"
#include "url_core.h"
#include "esp_wifi.h"
#include "WorkflowStore.h"
#include "link_service.h"
namespace {

void setJson(PortalRoutes::Response& out, const String& json) {
  out.contentType = "application/json";
  out.body = json;
}

String jsonString(const String& text) {
  String out;
  out.reserve(text.length() + 4);
  for (size_t i = 0; i < text.length(); ++i) {
    const char c = text[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += F("\\n");
    } else if (c == '\r') {
      out += F("\\r");
    } else if (c == '\t') {
      out += F("\\t");
    } else if (static_cast<unsigned char>(c) < 0x20) {
      // Anything else below 0x20 has to survive as an escape, not as a space:
      // a file read back through here goes straight into the editor textarea,
      // and "line one line two" is a different file than "line one\nline two".
      char buf[8];
      snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
      out += buf;
    } else {
      out += c;
    }
  }
  return out;
}
}  // namespace

namespace PortalRoutes {

// Reads one string member out of a small JSON object. Deliberately not a parser:
// the only bodies this is used on are the login and user forms, whose shape this
// board writes itself, and a real parser is a lot of code to add for two fields.
// Anything it does not understand comes back empty, which the callers treat as
// "no value supplied" and refuse.
String jsonField(const String& body, const char* key);
// Numbers are not strings: jsonField() above returns empty for {"at":480}, and
// a schedule that silently became midnight is worse than a 400, because nothing
// ever tells the user it is not what they asked for.
long jsonNumber(const String& body, const char* key, long fallback);
// 有小数点的数字（费用上限是元，0.5 不是一个整数）。同上：裸数字和带引号的
// 字符串都认，认不出来回 fallback —— 调用方用负的 fallback 区分"没写"和"看不懂"。
double jsonDecimal(const String& body, const char* key, double fallback);
// Booleans have the same problem as numbers, plus a worse failure mode: the old
// code sniffed the literal `"reset":true`, so a client that pretty-prints
// `{"reset": true}` (Python's json.dumps does exactly that) took the other
// branch without any error being reported. JSON allows whitespace around the
// colon; so does this.
bool jsonFlag(const String& body, const char* key, bool fallback);
String formValue(const String& body, const char* key);
String bodyValue(const String& body, const char* key);
String pickValue(const String& body, const char* first, const char* second);

String jsonQuote(const String& text) { return String(char(34)) + jsonString(text) + char(34); }

// A body can arrive as JSON (/api/* from the page's fetch) or as a form post
// (the older inputs). Accepting both here keeps each route from repeating the
// same two-line fallback, and keeps one place wrong if the shape ever changes.
// 同一个东西有两个叫法时，先认第一个，空了再认第二个。"空的第一个"是常见
// 情况（客户端只认识其中一个名字），所以不能因为缺一个键就整条请求失败。
String pickValue(const String& body, const char* first, const char* second) {
  const String value = bodyValue(body, first);
  if (value.length() > 0) return value;
  return bodyValue(body, second);
}

long jsonNumber(const String& body, const char* key, long fallback) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return fallback;
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return fallback;
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length())) return fallback;
  const char first = body[at];
  if (first != '-' && (first < '0' || first > '9')) {
    // A quoted number ("480") is a different mistake; accept it so a page that
    // sends strings does not need a second code path.
    if (first == '"') {
      const String text = jsonField(body, key);
      if (text.length() == 0) return fallback;
      return text.toInt();
    }
    return fallback;
  }
  long value = 0;
  bool negative = false;
  if (first == '-') {
    negative = true;
    ++at;
  }
  int digits = 0;
  while (at < static_cast<int>(body.length()) && body[at] >= '0' && body[at] <= '9') {
    if (value < 200000000L) value = value * 10 + (body[at] - '0');
    ++at;
    ++digits;
  }
  if (digits == 0) return fallback;
  return negative ? -value : value;
}

double jsonDecimal(const String& body, const char* key, double fallback) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return fallback;
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return fallback;
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length())) return fallback;
  const char first = body[at];
  // A quoted number is a different mistake from a real one, but the same value;
  // accept both. atof() stops at the first byte it cannot read, so the closing
  // quote is harmless here.
  if (first == '"') {
    // Quoted is fine, "abc" is not: atof() reads that as 0, and 0 here means
    // "no money budget" — the same silent widening the numbers above were fixed
    // for. Require at least one digit and nothing but a number inside the quotes.
    const int close = body.indexOf('"', at + 1);
    if (close < 0) return fallback;
    bool digit = false;
    for (int i = at + 1; i < close; ++i) {
      const char c = body[i];
      if (c >= '0' && c <= '9') {
        digit = true;
        continue;
      }
      if (c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E') continue;
      return fallback;
    }
    if (!digit) return fallback;
    return atof(body.c_str() + at + 1);
  }
  if (first == '-' || (first >= '0' && first <= '9')) {
    return atof(body.c_str() + at);
  }
  return fallback;
}

bool jsonFlag(const String& body, const char* key, bool fallback) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return fallback;
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return fallback;
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length())) return fallback;
  // `{"reset": true}` and `{"reset":true}` are the same JSON; so are 1/0, which
  // some of the older pages send.
  if (body.startsWith(F("true"), at)) return true;
  if (body.startsWith(F("false"), at)) return false;
  if (body[at] == '1') return true;
  if (body[at] == '0') return false;
  return fallback;
}

// The project is called `name` in this file and `project` in the agent tools and
// in the workspace routes. Reading only one of them means a caller that guessed wrong
// gets "没有这个项目" about a project that is right there.
String projectValue(const String& body) {
  String value = bodyValue(body, "name");
  if (value.length() == 0) value = bodyValue(body, "project");
  return value;
}

String projectFromQuery(const String& query) {
  String value = formValue(query, "name");
  if (value.length() == 0) value = formValue(query, "project");
  return value;
}

String bodyValue(const String& body, const char* key) {
  String value = jsonField(body, key);
  if (value.length() == 0) value = formValue(body, key);
  return value;
}
String jsonField(const String& body, const char* key) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return String();
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return String();
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length()) || body[at] != '"') return String();
  String out;
  for (int i = at + 1; i < static_cast<int>(body.length()); ++i) {
    const char c = body[i];
    if (c == '\\' && i + 1 < static_cast<int>(body.length())) {
      const char n = body[i + 1];
      if (n == '"' || n == '\\' || n == '/') {
        out += n;
        ++i;
        continue;
      }
      if (n == 'n' || n == 't' || n == 'r' || n == 'b' || n == 'f') {
        // A source file arrives with its tabs escaped. Dropping the backslash and
        // keeping the letter would turn every indent into an "t" and still parse.
        out += n == 'n' ? '\n' : (n == 't' ? '\t' : (n == 'r' ? '\r' : (n == 'b' ? '\b' : '\f')));
        ++i;
        continue;
      }
      if (n == 'u' && i + 5 < static_cast<int>(body.length())) {
        // \uXXXX is what some clients send for every non-ASCII character
        // (Python's json.dumps with ensure_ascii, curl with a hex form). Without
        // this the board stores "u6f14u793a" where the caller wrote 演示.
        unsigned code = 0;
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
          const char h = body[i + 2 + k];
          code <<= 4;
          if (h >= '0' && h <= '9') {
            code |= static_cast<unsigned>(h - '0');
          } else if (h >= 'a' && h <= 'f') {
            code |= static_cast<unsigned>(h - 'a' + 10);
          } else if (h >= 'A' && h <= 'F') {
            code |= static_cast<unsigned>(h - 'A' + 10);
          } else {
            ok = false;
            break;
          }
        }
        if (ok) {
          // A surrogate pair is two escapes; keep the high half and let the low one
          // arrive on its own, then encode the pair once both are known.
          unsigned pair = 0;
          if (code >= 0xD800 && code <= 0xDBFF && i + 11 < static_cast<int>(body.length()) &&
              body[i + 6] == '\\' && body[i + 7] == 'u') {
            unsigned low = 0;
            bool lowOk = true;
            for (int k = 0; k < 4; ++k) {
              const char h = body[i + 8 + k];
              low <<= 4;
              if (h >= '0' && h <= '9') {
                low |= static_cast<unsigned>(h - '0');
              } else if (h >= 'a' && h <= 'f') {
                low |= static_cast<unsigned>(h - 'a' + 10);
              } else if (h >= 'A' && h <= 'F') {
                low |= static_cast<unsigned>(h - 'A' + 10);
              } else {
                lowOk = false;
                break;
              }
            }
            if (lowOk && low >= 0xDC00 && low <= 0xDFFF) {
              pair = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
              code = pair;
              i += 6;
            }
          }
          if (code < 0x80) {
            out += static_cast<char>(code);
          } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
          } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
          } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
          }
          i += 5;
          continue;
        }
      }
      out += n;
      ++i;
      continue;
    }
    if (c == '"') return out;
    out += c;
  }
  return String();
}

String formValue(const String& body, const char* key) {
  const size_t keyLen = strlen(key);
  size_t pos = 0;
  while (pos <= body.length()) {
    const int amp = body.indexOf('&', pos);
    const String field = amp < 0 ? body.substring(pos) : body.substring(pos, amp);
    const int eq = field.indexOf('=');
    const String name = eq < 0 ? field : field.substring(0, eq);
    if (name.length() == keyLen && name.equals(String(key))) {
      String value = eq < 0 ? String() : field.substring(eq + 1);
      value.replace("+", " ");
      // %XX decoding, in place enough for ssid/password fields.
      String decoded;
      decoded.reserve(value.length());
      for (size_t i = 0; i < value.length(); ++i) {
        if (value[i] == '%' && i + 2 < value.length()) {
          char hex[3] = {value[i + 1], value[i + 2], 0};
          char* end = nullptr;
          const long v = strtol(hex, &end, 16);
          if (end != nullptr && *end == '\0') {
            decoded += static_cast<char>(v);
            i += 2;
            continue;
          }
        }
        decoded += value[i];
      }
      return decoded;
    }
    if (amp < 0) break;
    pos = static_cast<size_t>(amp) + 1;
  }
  return String();
}

// Phase 5.3: serve one file out of a published workspace app.
// The URL splits into <project>/<path>; the workspace itself already constrains
// both (lowercase project names, path segments of [A-Za-z0-9._-], no ".."), so
// this function only has to split the string. Anything that is not a real file
// in a real project ends at the store's own refusal.
// A published app or an agent page is MODEL-WRITTEN CODE served from the same
// host as the portal. Without a sandbox it runs with the visitor's session
// cookie in reach, so one bad line in a generated page could POST /api/wipe on
// behalf of whoever opened it. CSP `sandbox` hands the document an opaque
// origin: its own script still runs, but `document.cookie`, `localStorage` and
// same-origin `fetch('/api/...')` no longer address this board. An app that
// needs data gets it through the token'd per-app store, not through the portal.
const char* kSandboxCsp =
    "Content-Security-Policy: sandbox allow-scripts allow-forms allow-popups "
    "allow-modals allow-downloads\r\n";

void serveWorkspaceFile(const String& rest, bool draft, Response& out) {
  const int slash = rest.indexOf('/');
  const String name = slash < 0 ? rest : rest.substring(0, slash);
  String rel = slash < 0 ? String() : rest.substring(slash + 1);
  const int index = name.length() == 0 ? -1 : WorkspaceStore::findProject(name);
  out.contentType = "text/html; charset=utf-8";
  if (index < 0) {
    out.code = 404;
    out.reason = "Not Found";
      // 一个打不开的链接是应用管理最想知道的事：记下谁被请求过、而它已经不在了。
      AppManager::noteError(name.c_str(), APMGR_NOTFOUND, "请求了一个不存在的应用", 33);
    out.body = String(F("<!doctype html><meta charset=utf-8><title>404</title>"
                        "<body style='font:16px/1.6 system-ui;padding:2rem'>"
                        "<h1>没有这个应用</h1><p>工作区里没有 ")) +
               PortalPages::jsonEscape(name) + F("。</p>");
    return;
  }
  if (rel.length() == 0) {
    // "/a/<project>" and "/a/<project>/" both mean the project's start page:
    // one URL shape, one page, so a published link can be shared as-is.
    rel = String(WorkspaceStore::core()->items[index].root);
  }
  PsramString fileBody;
  char why[WS_WHY_MAX] = {0};
  bool drafted = draft;
  const bool served = draft ? WorkspaceStore::readFile(index, rel, &fileBody, why, sizeof(why))
                            : WorkspaceStore::readPublished(index, rel, &fileBody, &drafted, why,
                                                            sizeof(why));
  if (!served) {
    out.code = 404;
    out.reason = "Not Found";
      {
        // 记在项目名下，不记在请求者名下：页面上的“这个应用缺文件”才是能修的描述。
        String what(F("请求的文件不在了："));
        what += rel;
        AppManager::noteError(name.c_str(), APMGR_NOTFOUND, what.c_str(),
                              static_cast<size_t>(what.length()));
      }
    out.body = String(F("<!doctype html><meta charset=utf-8><title>404</title>"
                        "<body style='font:16px/1.6 system-ui;padding:2rem'>"
                        "<h1>没有这个文件</h1><p>")) +
               PortalPages::jsonEscape(rel) +
               F("</p><p>") + jsonQuote(String(why)) +
               F("</p><p>项目 " SITE_ORIGIN "/a/") + PortalPages::jsonEscape(name) +
               F("/ 里只有这些文件，看看是不是路径写错了。</p>");
    return;
  }
  out.contentType = ws_content_type(rel.c_str(), rel.length());
  // A workspace app is editable at any second, exactly like an agent page.
  out.extraHeader = "X-Agent-App: 1\r\n";
  out.extraHeader += kSandboxCsp;
  out.body = String(fileBody.c_str(), static_cast<unsigned int>(fileBody.length()));
  // 应用存不了东西在浏览器里（沙箱是不透明源，localStorage 会被拒），
  // 所以它需要自己的那块存储的令牌。令牌按项目一个，只换给这个应用自己的页面：
  // 打开 A 的访客最多学到 A 的令牌，动不了 B。
  if (out.body.indexOf("__APP_TOKEN__") >= 0) {
    const String token = WorkspaceStore::appToken(index);
    if (token.length() == APPDATA_TOKEN_LEN) out.body.replace("__APP_TOKEN__", token);
  }
}

String monitorJson(const String& query) {
  monitor_t history;
  SystemMonitor::snapshot(&history);
  monitor_sample_t now;
  if (!monitor_at(&history, 0, &now)) monitor_sample_reset(&now);

  String want;
  const int at = query.indexOf("series=");
  if (at >= 0) {
    want = query.substring(at + 7);
    const int amp = want.indexOf('&');
    if (amp >= 0) {
      want = want.substring(0, amp);
    }
  }

  String json;
  json.reserve(1400);
  json += F("{\"period_ms\":");
  json += String((unsigned long)MONITOR_PERIOD_MS);
  json += F(",\"window\":");
  json += String((unsigned)monitor_count(&history));
  json += F(",\"now\":{");
  for (int i = 0; i < MON_FIELD_COUNT; ++i) {
    if (i != 0) {
      json += ',';
    }
    json += '"';
    json += monitor_field_name((monitor_field_t)i);
    json += F("\":");
    json += String(monitor_field(&now, (monitor_field_t)i));
  }
  json += F("},\"range\":{");
  for (int i = 0; i < MON_FIELD_COUNT; ++i) {
    if (i != 0) {
      json += ',';
    }
    int32_t lo = 0, hi = 0, avg = 0;
    json += '"';
    json += monitor_field_name((monitor_field_t)i);
    json += F("\":[");
    if (monitor_range(&history, (monitor_field_t)i, &lo, &hi, &avg) > 0) {
      json += String((long)lo);
      json += ',';
      json += String((long)hi);
      json += ',';
      json += String((long)avg);
    } else {
      json += F("null,null,null");
    }
    json += ']';
  }
  json += '}';

  if (want.length() > 0) {
    int32_t values[MONITOR_SAMPLES];
    json += F(",\"series\":{");
    bool firstField = true;
    int from = 0;
    while (from <= (int)want.length()) {
      int comma = want.indexOf(',', from);
      if (comma < 0) {
        comma = want.length();
      }
      const String name = want.substring(from, comma);
      from = comma + 1;
      monitor_field_t field = MON_FIELD_COUNT;
      for (int i = 0; i < MON_FIELD_COUNT; ++i) {
        if (name == monitor_field_name((monitor_field_t)i)) {
          field = (monitor_field_t)i;
          break;
        }
      }
      if (field == MON_FIELD_COUNT) {
        continue;
      }
      const size_t n = monitor_series(&history, field, values, MONITOR_SAMPLES);
      if (!firstField) {
        json += ',';
      }
      firstField = false;
      json += '"';
      json += name;
      json += F("\":[");
      for (size_t k = 0; k < n; ++k) {
        if (k != 0) {
          json += ',';
        }
        json += String((long)values[k]);
      }
      json += ']';
    }
    json += '}';
  }

  json += F(",\"live\":{\"streams\":");
  EventBus::Stats es{};EventBus::stats(&es);
  json += String(es.subscribers);
  json += F(",\"conns\":");
  json += String(httpLive.load());
  json += F("}}");
  return json;
}

String pingProviderJson(const String& id){
  auto dest=AiProvider::endpoint(AiProvider::find(id));
  addrinfo* addr=nullptr;
  uint32_t start=millis();
  bool dns=getaddrinfo(dest.host.c_str(),nullptr,nullptr,&addr)==0;
  if(addr)freeaddrinfo(addr);
  uint32_t dial=millis();
  TlsStream conn;
  bool ok=dns && dest.tls && conn.connect(dest.host.c_str(),dest.port,8000);
  return String(R"({"ok":)")+(ok?"true":"false")+R"(,"dns_ms":)"+String(dial-start)+
    R"(,"connect_ms":)"+String(millis()-dial)+R"(,"message":)"+jsonQuote(ok?"TLS 验证成功":"连接失败，请检查上行、系统时间和证书")+"}";
}

void resolve(const String& method,const String& path,const String& query,const String& body,
             const String& apIp,const String& apSsid,Response& out){
  const bool post = method.equalsIgnoreCase("POST");
  const bool put = method.equalsIgnoreCase("PUT");
  const bool put_or_delete = put || method.equalsIgnoreCase("DELETE");

  if (path == "/music" || path == "/music/") {
    out.body = MusicPage::html();
    return;
  }
  if (path == "/api/music/status") {
    setJson(out, MusicApi::accountJson());
    return;
  }
  if (path == "/api/music/login" && post) {
    String err;
    if (!MusicApi::loginPhone(jsonField(body, "phone"), jsonField(body, "password"), err)) {
      setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
      return;
    }
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/music/cookie" && post) {
    String err;
    if (!MusicApi::importCookie(jsonField(body, "cookie"), err)) {
      setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
      return;
    }
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/music/logout" && post) {
    String err;
    MusicApi::logout(err);
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/music/search") {
    String json;
    String err;
    bool more = false;
    if (!MusicApi::search(formValue(query, "kw"), formValue(query, "offset").toInt(), more, json, err)) {
      setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
      return;
    }
    setJson(out, String(F("{\"ok\":true,\"songs\":")) + json +
        F(",\"limit\":") + MUSIC_SEARCH_LIMIT + F(",\"more\":") + (more ? "true}" : "false}"));
    return;
  }
  if (path == "/api/music/recommendations") {
    String json, err;
    if (MusicApi::recommendedPlaylists(json, err)) setJson(out, json);
    else setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
    return;
  }
  if (path == "/api/music/playlists" || path == "/api/music/playlist") {
    String json, err;
    const String id = path == "/api/music/playlist" ? formValue(query, "id") : String();
    const String offset = formValue(query, "offset");
    if ((path == "/api/music/playlist" && id.isEmpty()) ||
        (offset.length() && String(offset.toInt()) != offset)) {
      err = F("请检查歌单编号或页码");
    } else if (MusicApi::playlistPage(id, offset.toInt(), json, err)) {
      setJson(out, json);
      return;
    }
    setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
    return;
  }
  if (path == "/api/music/song") {
    PsramString json;
    String err;
    if (!MusicApi::prepare(formValue(query, "id"), json, err)) {
      setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
      return;
    }
    setJson(out, String(json.c_str()));
    return;
  }
  if (path == "/api/music/cache") {
    const String keep = formValue(query, "keep");
    if (!post && !keep.isEmpty()) MusicApi::audioView(keep);
    if (post) {
      String err;
      String trackId = jsonField(body, "id");
      if (trackId.isEmpty()) trackId = String(jsonNumber(body, "id", 0));
      if (!MusicApi::startCache(trackId, jsonField(body, "title"), err)) {
        setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
        return;
      }
    }
    setJson(out, MusicApi::cacheStateJson());
    return;
  }

  if (path == "/api/music/qr") {
    // 不带 key：拿一张新码；带 key：轮询那一张。两件事共用一条路由，页面少记一个地址。
    const String key = formValue(query, "key");
    if (key.isEmpty()) {
      String fresh;
      String err;
      if (!MusicApi::qrCreate(fresh, err)) {
        setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
        return;
      }
      String json = F("{\"ok\":true,\"key\":\"");
      json += fresh;
      json += F("\",\"url\":\"https://music.163.com/login?codekey=");
      json += fresh;
      json += F("\"}");
      setJson(out, json);
      return;
    }
    String cookie;
    String msg;
    String err;
    const int code = MusicApi::qrPoll(key, cookie, msg, err);
    if (code < 0) {
      setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
      return;
    }
    if (code == 803) {
      if (!MusicApi::adoptCookie(cookie, err)) {
        setJson(out, String(F("{\"ok\":false,\"msg\":\"")) + jsonString(err) + F("\"}"));
        return;
      }
      setJson(out, F("{\"ok\":true,\"state\":\"ok\",\"logged_in\":true}"));
      return;
    }
    const char* state = (code == 800) ? "expired" : ((code == 802) ? "scanned" : "waiting");
    String json = F("{\"ok\":true,\"state\":\"");
    json += state;
    json += F("\",\"code\":");
    json += String(code);
    if (!msg.isEmpty()) {
      json += F(",\"msg\":\"");
      json += jsonString(msg);
      json += '"';
    }
    json += "}";
    setJson(out, json);
    return;
  }

  if(deviceRoutes(method,path,query,body,out))return;
  const bool secure=false;
  const String name=formValue(query,"name");
  if(path=="/config" || path=="/setup" || path=="/config/"){
    out.body=ConfigPage::html(apIp,apSsid,factorySsid());return;
  }
  if(path=="/favicon.ico" || path=="/favicon.svg"){out.contentType="image/svg+xml";out.body=ConfigPage::icon();return;}
  if(path=="/qr.js"){out.contentType="application/javascript";out.raw=kQrScript;out.rawLen=strlen(out.raw);return;}
  if(path=="/api/monitor"){setJson(out,monitorJson(query));return;}
  if(path=="/agent" || path=="/agent/"){out.body=AgentPage::html(apIp,apSsid);return;}
  if(path.startsWith("/api/agent/")){
    String id=formValue(query,"s");
    if(path=="/api/agent/state"){
      setJson(out,HarnessStore::attachCheckpoint(AgentSession::stateJson(id, UserService::currentUser()),UserService::currentUser()));return;
    }
    if(!post){out.code=405;setJson(out,"{}");return;}
    const int ownerUser = UserService::currentUser();
    if(path=="/api/agent/stop")AgentLoop::requestStop(id, ownerUser);
    else if(path=="/api/agent/reset")AgentSession::clear(id, ownerUser);
    else if(path=="/api/agent/pause"){
      bool on=jsonFlag(body,"on",false)||jsonFlag(body,"paused",false)||formValue(query,"on")=="1";
      AgentLoop::requestPause(id,on,ownerUser);setJson(out,on?R"({"ok":true,"paused":true})":R"({"ok":true,"paused":false})");return;
    }else if(path=="/api/agent/approve"){
      bool allow=formValue(query,"allow")=="1" || jsonFlag(body,"allow",false);
      if(!AgentLoop::decideConfirmation(id,allow,ownerUser)){out.code=409;setJson(out,R"({"ok":false,"message":"没有等待确认的操作"})");return;}
    }else {out.code=404;setJson(out,"{}");return;}
    setJson(out,R"({"ok":true})");return;
  }
  if(path=="/api/image"){
    if(modelWorkerActive()){out.code=409;setJson(out,R"({"ok":false,"message":"模型正在使用图片"})");return;}
    String id=formValue(query,"id"),err;
    if(method=="DELETE"){
      if(id.isEmpty())ImageStore::clear();else if(!ImageStore::drop(id))out.code=404;
    }else if(post){
      const auto* data=(const uint8_t*)body.c_str();
      if(!ImageStore::put(data,body.length(),data[0]==0x89?"image/png":"image/jpeg",id,err)){
        out.code=400;setJson(out,String(R"({"ok":false,"message":)")+jsonQuote(err)+"}");return;
      }
    }else out.code=405;
    setJson(out,String(R"({"ok":)")+(out.code==200?"true":"false")+R"(,"id":)"+jsonQuote(id)+R"(,"count":)"+String(ImageStore::count())+"}");return;
  }
  if(path=="/api/ap"){
    if(!post){out.code=405;setJson(out,"{}");return;}
    String hidden=formValue(body,"hidden"),pass=formValue(body,"pass"),ssid=formValue(body,"ssid");
    bool reset=formValue(body,"reset")=="1";
    bool ok=false;
    if(formValue(body,"off")=="1"){
      out.code=409;setJson(out,R"({"ok":false,"message":"本机管理仅在热点开放，请保留热点"})");return;
    }else if(hidden=="0" || hidden=="1")ok=saveSetting("hidden",hidden);
    else if(reset)ok=saveSetting("ap_name","");
    else if(ssid.length()>0 && ssid.length()<=31 && !strpbrk(ssid.c_str(),"<>\"'`\\&") && (pass.isEmpty() || (pass.length()>=8 && pass.length()<=63)))
      ok=saveSetting("ap_name",ssid) && (pass.isEmpty() || saveSetting("ap_key",pass));
    if(ok){noteDeviceEvent("保存热点设置");requestApRestart();setJson(out,R"({"ok":true})");}
    else {out.code=400;setJson(out,R"({"ok":false,"message":"检查热点名称、密码和存储空间"})");}return;
  }
  if(path=="/api/credentials"){
    const auto key=formValue(body,"key"),field=formValue(body,"field");
    bool ok=false;
    if(post && key.length()<=512){
      if(field=="keyds"){NvsStrings n;ok=n.begin("aikey",false) && (key.isEmpty()?n.remove("keyds"):n.putString("keyds",key)>0);}
      if(field=="board_key" || field=="cloud_token")ok=saveSetting(field.c_str(),key);
    }
    if(!ok)out.code=400;
    setJson(out,ok?R"({"ok":true})":R"({"ok":false})");return;
  }
  if(path=="/api/scan" || path=="/api/wifi" || path=="/api/wifi/forget"){
    resolve(method,path=="/api/scan"?"/api/c5/scan":path=="/api/wifi"?"/api/c5/connect":"/api/c5/disconnect",query,body,apIp,apSsid,out);return;
  }
  if(path.startsWith("/cloud/") && !name.isEmpty() && !PageStore::validName(name)) {out.code=400;return;}
  if (path == "/temml-0.14.1.js") {
    static const char gzipJs[] =
#include "../vendor/temml/temml.inc"
    ;
    out.contentType = "application/javascript; charset=utf-8";
    out.raw = gzipJs;
    out.rawLen = sizeof(gzipJs) - 1;
    out.extraHeader = F("Content-Encoding: gzip\r\nCache-Control: private, max-age=31536000, immutable\r\n");
    return;
  }
  if (path == "/cloud") {
    out.contentType = "text/html; charset=utf-8";
    out.body = CloudPage::page(secure, String());
    return;
  }
  if (path == "/cloud/load" && !name.isEmpty()) {
    PsramString html;
    String err;
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    if (!Cloud::pull(name, html, err)) {
      out.code = 502;
      out.reason = "Bad Gateway";
      out.body = CloudPage::page(secure, err);
      return;
    }
    String putErr;
    if (!PageStore::put(name, html.c_str(), html.length(), putErr)) {
      out.code = 500;
      out.reason = "Internal Server Error";
      out.body = CloudPage::page(secure, putErr);
      return;
    }
    out.code = 302;
    out.reason = "Found";
    out.contentType = "text/plain; charset=utf-8";
    out.extraHeader = String(F("Location: /p/")) + name + F("\r\nCache-Control: no-store\r\n");
    out.body = String(F("已经载入 ")) + name;
    return;
  }
  if (path == "/cloud/edit") {
    PsramString html;
    Cloud::Item item;
    item.name = name;
    String err;
    const bool fromServer = !name.isEmpty() && Cloud::pull(name, html, err);
    if (!name.isEmpty() && !fromServer && err.indexOf(F("没有这个名字")) < 0 &&
        err.indexOf(F("连不上")) < 0 && err.indexOf(F("没配")) < 0) {
      out.code = 502;
      out.reason = "Bad Gateway";
      out.contentType = "text/html; charset=utf-8";
      out.body = CloudPage::page(secure, err);
      return;
    }
    if (!fromServer) {
      // New page, or one that only exists on the board: start from what PSRAM has.
      String local;
      if (name.isEmpty()) {
        out.code = 302;
        out.reason = "Found";
        out.contentType = "text/plain";
        out.extraHeader = "Location: /cloud\r\n";
        out.body = "";
        return;
      }
      if (PageStore::get(name, local)) html.assign(local.c_str(), local.length());
    }
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    out.body = CloudPage::editor(secure, name, item, html.c_str(), html.length(), fromServer);
    return;
  }
  if (path == "/cloud/save" && !strcmp(method.c_str(), "POST")) {
    const String pageName = formValue(body, "name");
    String src = formValue(body, "html");
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    if (!PageStore::validName(pageName) || pageName.isEmpty()) {
      out.code = 400;
      out.reason = "Bad Request";
      out.body = CloudPage::page(secure, String(F("名字只能用 a-z 0-9 . _ -，最多 24 个字符")));
      return;
    }
    if (src.isEmpty()) {
      src = F("<!doctype html><meta charset=utf-8><title>");
      src += pageName;
      src += F("</title><h1>");
      src += pageName;
      src += F("</h1><p>空页面，去 /cloud 编辑它。</p>");
    }
    String pushErr;
    const bool pushed = Cloud::push(pageName, src.c_str(), src.length(), pushErr);
    String putErr;
    const bool kept = PageStore::put(pageName, src.c_str(), src.length(), putErr);
    if (!pushed) {
      out.code = 502;
      out.reason = "Bad Gateway";
      out.body = CloudPage::page(secure, pushErr);
      return;
    }
    if (!kept) {
      out.code = 500;
      out.reason = "Internal Server Error";
      out.body = CloudPage::page(secure, putErr);
      return;
    }
    out.code = 302;
    out.reason = "Found";
    out.contentType = "text/plain; charset=utf-8";
    out.extraHeader = String(F("Location: /p/")) + pageName + F("\r\nCache-Control: no-store\r\n");
    out.body = String(F("已提交 ")) + pageName;
    return;
  }
  if (path == "/api/cloud" || path.startsWith("/api/cloud/")) {
    out.contentType = "application/json; charset=utf-8";

    if (path == "/api/cloud" && method.equalsIgnoreCase("GET")) {
      out.body = CloudSync::statusJson();
      return;
    }

    if (path == "/api/cloud/sync" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      // 排队而不是当场跑完。一轮实测 40–70 秒（157 条逐条 GET/PUT），而这个
      // 请求要跨着它活着 —— 中间那道 C5 转发器对"收到请求、还没写回一个字节"
      // 的连接只等 40 秒，客户端于是拿到 RemoteDisconnected，而板子还在同步。
      // 结果看 GET /api/cloud 的 last（at/pushed/pulled/conflicts）。
      char why[96] = {0};
      if (!CloudSync::requestRun(why, sizeof(why))) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"running\":");
        out.body += CloudSync::running() ? F("true") : F("false");
        out.body += F(",\"queued\":");
        out.body += CloudSync::queued() ? F("true") : F("false");
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"}");
        return;
      }
      out.code = 202;
      out.body = F("{\"ok\":true,\"queued\":true,\"message\":\"同步排上了：一轮要几十秒，"
                   "结果看 GET /api/cloud 的 last.pushed / last.pulled\"}");
      return;
    }

    if (path == "/api/cloud/auto" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      // 定时同步的开关。0 = 关。上限在 CloudSync 里（一天），这里只负责把 400 说清楚。
      // 这里数的是**数字**而不是字符串：{"minutes":5} 才是人写的形状，
      // jsonNumber 认它，bodyValue 只认带引号的那种。
      const long minutes = jsonNumber(body, "minutes", -1);
      if (minutes < 0) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"要带 minutes（0 表示关掉，上限 1440）\"}");
        return;
      }
      char why[96] = {0};
      if (!CloudSync::setAutoMinutes(static_cast<uint32_t>(minutes), why, sizeof(why))) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"}");
        return;
      }
      out.body = F("{\"ok\":true,\"minutes\":");
      out.body += String(static_cast<unsigned long>(CloudSync::autoMinutes()));
      out.body += F(",\"nextIn\":");
      out.body += String(static_cast<unsigned long>(CloudSync::autoNextInSeconds()));
      out.body += F("}");
      return;
    }

    if (path == "/api/cloud/backup" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      char why[96] = {0};
      size_t bytes = 0;
      int backupId = 0;
      const bool ok = CloudSync::pushBackup(why, sizeof(why), &bytes, &backupId);
      out.code = ok ? 200 : 502;
      out.body = F("{\"ok\":");
      out.body += ok ? F("true") : F("false");
      out.body += F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(bytes));
      out.body += F(",\"backupId\":");
      out.body += String(backupId);
      if (!ok) {
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"");
      }
      out.body += F("}");
      return;
    }

    // 云端有哪几份包。原样转发服务器的 JSON：这一份只有人要看，机器用的是
    // 下面的 restore。
    if (path == "/api/cloud/backups" && method.equalsIgnoreCase("GET")) {
      char why[96] = {0};
      String list;
      if (!CloudSync::listBackups(&list, why, sizeof(why))) {
        out.code = 502;
        out.body = F("{\"ok\":false,\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"}");
        return;
      }
      out.body = list;
      return;
    }

    // 把云端某一份取回来落地。dry=1 只报数：恢复会覆盖整块板子的数据，先看一眼
    // 要比先动手便宜。
    if (path == "/api/cloud/restore" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      const String idText = formValue(query, "id");
      const int backupId = idText.toInt();
      const bool dryRun = formValue(query, "dry") == "1";
      char why[128] = {0};
      CloudSync::Restore result;
      const bool ok = CloudSync::restore(backupId, dryRun, &result, why, sizeof(why));
      out.code = ok ? 200 : 502;
      out.body = F("{\"ok\":");
      out.body += ok ? F("true") : F("false");
      out.body += F(",\"id\":");
      out.body += String(backupId);
      out.body += F(",\"dryRun\":");
      out.body += dryRun ? F("true") : F("false");
      out.body += F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(result.bytes));
      out.body += F(",\"added\":");
      out.body += String(result.added);
      out.body += F(",\"overwritten\":");
      out.body += String(result.overwritten);
      out.body += F(",\"skipped\":");
      out.body += String(result.skipped);
      out.body += F(",\"refused\":");
      out.body += String(result.refused);
      if (!ok) {
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"");
      }
      out.body += F("}");
      return;
    }

    // 等决定的那几条。只列出来，不替人挑：一条可能是别人的新改动，另一条可能是
    // 自己刚写的，同一个按钮盖下去总有一条是错的。
    if (path == "/api/cloud/conflicts" && method.equalsIgnoreCase("GET")) {
      out.body = CloudSync::conflictsJson();
      return;
    }

    // 替人执行一次决定：body {"key":"…","pick":"local"|"remote"}。只动这一条，
    // 所以整轮同步卡在冲突上时也能一条一条解开。
    if (path == "/api/cloud/resolve" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      const String key = bodyValue(body, "key");
      const String pick = bodyValue(body, "pick");
      const bool keepLocal = pick.equalsIgnoreCase("local");
      // all=1（或 "all":true）＝把 /api/cloud/conflicts 此刻列出来的每一条都按
      // 同一个方向解掉。键由服务端现取清单算，客户端点不到没显示过的行。
      const bool all = jsonNumber(body, "all", 0) != 0 || body.indexOf("\"all\":true") >= 0;
      if (!keepLocal && !pick.equalsIgnoreCase("remote")) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"pick 只能是 local 或 remote\"}");
        return;
      }
      if (!all && key.length() == 0) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"要带 key（哪一条冲突），或者 all=1 一次解掉全部\"}");
        return;
      }
      char why[128] = {0};
      if (all) {
        int failed = 0;
        const int done = CloudSync::resolveAll(keepLocal, &failed, why, sizeof(why));
        out.code = done > 0 ? 200 : 502;
        out.body = F("{\"ok\":");
        out.body += done > 0 ? F("true") : F("false");
        out.body += F(",\"kept\":\"");
        out.body += keepLocal ? F("local") : F("remote");
        out.body += F("\",\"resolved\":");
        out.body += String(done);
        out.body += F(",\"failed\":");
        out.body += String(failed);
        if (why[0] != '\0') {
          out.body += F(",\"message\":\"");
          out.body += jsonString(String(why));
          out.body += F("\"");
        }
        out.body += F("}");
        return;
      }
      const bool ok = CloudSync::resolve(key.c_str(), keepLocal, why, sizeof(why));
      out.code = ok ? 200 : 502;
      out.body = F("{\"ok\":");
      out.body += ok ? F("true") : F("false");
      out.body += F(",\"key\":\"");
      out.body += jsonString(key);
      out.body += F("\",\"kept\":\"");
      out.body += keepLocal ? F("local") : F("remote");
      out.body += F("\"");
      if (!ok) {
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"");
      }
      out.body += F("}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/cloud、POST /api/cloud/sync、POST /api/cloud/backup、GET /api/cloud/backups、POST /api/cloud/restore?id=N[&dry=1]、GET /api/cloud/conflicts、POST /api/cloud/resolve、POST /api/cloud/auto\"}");
    return;
  }
  if (path == "/api/ai/base") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    const String providerId = bodyValue(body, "provider");
    const String url = bodyValue(body, "url");
    String err;
    if (!AiProvider::setBaseUrl(providerId, url, &err)) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, String("{\"ok\":false,\"message\":") + jsonQuote(err) + '}');
      return;
    }
    setJson(out, String("{\"ok\":true,\"base\":") +
                    jsonQuote(AiProvider::baseUrl(AiProvider::find(providerId))) + '}');
    return;
  }
  if (path == "/api/ai/verify-key") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, R"({"ok":false,"message":"POST only"})");
      return;
    }
    if (UserService::role(UserService::currentUser()) != AUTH_ROLE_ADMIN) {
      out.code = 403;
      out.reason = "Forbidden";
      setJson(out, R"({"ok":false,"message":"仅管理员可验证密钥"})");
      return;
    }
    if (bodyValue(body, "provider") != "commandcode" || bodyValue(body, "confirm") != "verify") {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, R"({"ok":false,"message":"请确认验证 Command Code 密钥"})");
      return;
    }
    if (!AiClient::runBegin()) {
      out.code = 409;
      out.reason = "Conflict";
      setJson(out, R"({"ok":false,"message":"模型忙，请稍后再试"})");
      return;
    }
    String message;
    int status = 0;
    const bool ok = AiClient::verifyCommandKey(message, status);
    AiClient::runEnd();
    setJson(out, String("{\"ok\":") + (ok ? "true" : "false") +
                 ",\"status\":" + String(status) + ",\"message\":" + jsonQuote(message) + "}");
    return;
  }
  if (path == "/api/ai/ping") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    setJson(out, pingProviderJson(bodyValue(body, "provider")));
    return;
  }
  if (path == "/api/aikey") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    const String key = formValue(body, "key");
    if (key.length() > 200) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, F("{\"ok\":false,\"message\":\"key 太长（上限 200 字节）\"}"));
      return;
    }
    if (!key.isEmpty() && !CommandCode::validKey(key)) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, R"({"ok":false,"message":"请只粘贴完整的 API Key，不含 Bearer 前缀或空格"})");
      return;
    }
    if(!AiKey::save(key)){out.code=500;setJson(out,R"({"ok":false,"message":"NVS 保存失败"})");return;}
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/monitor" || path == "/monitor/") {
    out.body = MonitorPage::html(apIp, apSsid, stationCount());
    return;
  }
  if (path == "/ai" || path == "/ai/") {
    out.body = AiPage::html(apIp, apSsid);
    return;
  }
  if (path == "/openui.js" || path == "/copilot.js") {
    // PlatformIO objcopy keeps the relative path. IDF's embedder uses the basename.
#define IUI_PREFIX "_binary_"
#define IUI_RESOURCE(name) \
    extern const char name##Start[] asm(IUI_PREFIX #name "_js_gz_start"); \
    extern const char name##End[] asm(IUI_PREFIX #name "_js_gz_end")
    IUI_RESOURCE(openui);
    IUI_RESOURCE(copilot);
#undef IUI_RESOURCE
#undef IUI_PREFIX
    const bool ck = path == "/copilot.js";
    out.raw = ck ? copilotStart : openuiStart;
    out.rawLen = (ck ? copilotEnd : openuiEnd) - out.raw;
    out.contentType = "application/javascript; charset=utf-8";
    out.extraHeader = F("Content-Encoding: gzip\r\nCache-Control: private, max-age=86400\r\n");
    return;
  }
  if (path == "/ui.js") {
    out.contentType = "application/javascript; charset=utf-8";
    out.raw = UiRuntime::script();
    out.rawLen = UiRuntime::scriptLength();
    return;
  }
  // 外观：一份 CSS 与一段壳层脚本。两个都是 flash 里的字面量，走 out.raw
  // 直发，不占堆；页面里的 @@UIHEAD@@ / @@SHELL@@ 由 UiKit 在拼接时填好，
  // 所以关掉 JS 也还有完整的侧栏与标题。
  if (path == "/ui.css") {
    out.contentType = "text/css; charset=utf-8";
    out.raw = UiKit::css();
    out.rawLen = UiKit::cssLength();
    // The page links this with ?v=<build>, so a firmware update invalidates it;
    // until then a browser should keep it. `no-store` made every navigation
    // re-fetch 19 KB through a pipe that serves one request at a time.
    out.extraHeader = F("Cache-Control: public, max-age=600\r\n");
    return;
  }
  if (path == "/shell.js") {
    out.contentType = "application/javascript; charset=utf-8";
    out.raw = UiKit::script();
    out.rawLen = UiKit::scriptLength();
    out.extraHeader = F("Cache-Control: public, max-age=600\r\n");
    return;
  }
  if (path == "/p") {
    out.contentType = "text/html; charset=utf-8";
    out.body = PageStore::listHtml();
    return;
  }
  if (path.startsWith("/p/")) {
    String html;
    if (PageStore::get(path.substring(3), html)) {
      out.contentType = "text/html; charset=utf-8";
      out.extraHeader = "X-Agent-Page: 1\r\n";
      out.extraHeader += kSandboxCsp;
      out.body = html;
    } else {
      out.code = 404;
      out.reason = "Not Found";
      out.contentType = "text/html; charset=utf-8";
      out.body = String(F("<!doctype html><meta charset=utf-8><title>404</title>"
                          "<body style='font:16px/1.6 system-ui;padding:2rem'>"
                          "<h1>没有这一页</h1><p>/p/")) + path.substring(3) +
                  F(" 还没发布。让 agent 用 page_write 生成一个，或看 <a href=\"/p\">/p</a> 列表。</p>");
    }
    return;
  }
  // Published workspace apps. /a/<project>/<path> reads straight out of the
  // workspace, so there is no second copy to keep in sync with the first.
  if (path == "/a" || path.startsWith("/a/")) {
    // ?draft=1 发当前文件（工作台的预览框要看到正在改的东西）；要登录，因为
    // 那是还没发布的内容。
    const bool wantDraft = formValue(query, "draft") == "1";
    serveWorkspaceFile(path.startsWith("/a/") ? path.substring(3) : String(),
                       wantDraft && UserService::currentUser() >= 0, out);
    return;
  }
  if (path == "/play" || path == "/play/") {
    // The arcade hub baked into flash. Its links point at /play/<name>, which is
    // why the generated copy has /p/ rewritten; the cloud copies keep /p/ and are
    // served by the relay host instead. Hub chrome comes from UiKit; only the
    // intro + cards are taken from the baked document.
    const BuiltinGame* hub = BuiltinGames::find("arcade");
    if (hub != nullptr) {
      out.contentType = "text/html; charset=utf-8";
      out.body = PlayPage::hub(*hub);
      return;
    }
  }
  if (path.startsWith("/play/")) {
    String wanted = path.substring(6);
    const bool raw = wanted.endsWith("/raw");
    if (raw) wanted = wanted.substring(0, wanted.length() - 4);
    const BuiltinGame* game = BuiltinGames::find(wanted);
    if (game != nullptr) {
      if (raw) {
        // The original single-file game, isolated in the frame below. Keeping
        // its own CSS/JS untouched preserves fullscreen layout and game input.
        out.contentType = "text/html; charset=utf-8";
        out.raw = game->html;
        out.rawLen = game->length;
        if (game->gzip) out.extraHeader += F("Content-Encoding: gzip\r\n");
        if (wanted == "archers") {
          out.extraHeader += F("Content-Security-Policy: sandbox allow-scripts; default-src 'none'; "
                               "script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                               "img-src data:; base-uri 'none'; form-action 'none'\r\n");
        }
      } else if (strcmp(wanted.c_str(), "arcade") == 0) {
        out.contentType = "text/html; charset=utf-8";
        out.body = PlayPage::hub(*game);
      } else {
        out.contentType = "text/html; charset=utf-8";
        out.body = PlayPage::frame(*game);
      }
      return;
    }
    out.code = 404;
    out.reason = "Not Found";
    out.body = PlayPage::notFound(wanted);
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/ota" || path == "/api/ota" || path == "/api/ota/pull") {
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    if (path == "/ota" && method == "GET") {
      out.contentType = "text/html; charset=utf-8";
      out.body = R"OTA(<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>固件升级</title><link rel=stylesheet href=/ui.css><main style="max-width:38rem;margin:8vh auto;padding:1rem"><a href=/setup>返回设置</a><h1>更新 S3 固件</h1><p>选择 A/B 镜像和配套签名文件。更新期间请保持供电。</p><p>固件 <input type=file id=image accept=.bin></p><p>签名 <input type=file id=signature accept=.json></p><button id=upload>验证并更新</button><p role=status id=msg></p></main><script>
const byId=id=>document.getElementById(id);
byId('upload').onclick=async function(){
 this.disabled=true;
 try {
  const file=byId('image').files[0],meta=byId('signature').files[0];
  if(!file||!meta||meta.size>1024)throw Error('请选择镜像和签名文件');
  const sig=JSON.parse(await meta.text());byId('msg').textContent='正在上传并校验…';
  const r=await fetch('/api/ota',{method:'POST',headers:{'X-Image-SHA256':sig.sha256,'X-Image-Signature':sig.signature},body:file});
  if(!r.ok)throw Error('更新失败 '+r.status+' '+await r.text());
  byId('msg').textContent='已通过校验，设备即将重启。';
 } catch(e){byId('msg').textContent=e.message;this.disabled=false;}
};</script></html>)OTA";
      return;
    }
    if(path=="/api/ota" && method=="GET"){
      setJson(out, String(R"({"layout":"ab","signed":true,"provisioned":)") + (deviceSetting("ota_pub").isEmpty()?"false}":"true}"));return;
    }
#endif
    out.code=410;out.reason="Gone";
    setJson(out, R"({"ok":false,"message":"此更新方式不可用，请通过 USB 更新"})");
    return;
  }
  if (path == "/api/duel/join") {
    // Two phones, one board: whoever asks first becomes player 1, the second one
    // player 2, and anything after that is a spectator. Nothing here is stored
    // in flash, so a reboot just resets the round.
    if (method != "POST") {
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.body = F("{\"ok\":false,\"message\":\"join 要 POST\"}");
    } else {
      out.body = DuelRoom::joinJson();
    }
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/duel/state") {
    if (method == "POST") {
      String err;
      if (!DuelRoom::putState(body, err)) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":\"")) + PortalPages::jsonEscape(err) +
                   F("\"}");
      } else {
        out.body = String(F("{\"ok\":true,\"seq\":")) + String(DuelRoom::seq()) + '}';
      }
    } else {
      const String since = formValue(query, "since");
      out.body = DuelRoom::stateJson(since.length() > 0 ? static_cast<uint32_t>(since.toInt()) : 0);
    }
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/duel/blob") {
    // Turn based games (pool, boards) keep their whole world in this one blob.
    // The revision check is what stops the losing phone from undoing a move it
    // never saw.
    if (method == "POST") {
      String err;
      int code = 200;
      if (!DuelRoom::putBlob(body, err, code)) {
        out.code = code;
        out.reason = code == 409 ? "Conflict" : (code == 413 ? "Payload Too Large" : "Bad Request");
        out.body = String(F("{\"ok\":false,\"seq\":")) + err + F("}");
      } else {
        out.body = String(F("{\"ok\":true,\"seq\":")) + String(DuelRoom::blobSeq()) + '}';
      }
    } else {
      const String since = formValue(query, "since");
      out.body = DuelRoom::blobJson(since.length() > 0 ? static_cast<uint32_t>(since.toInt()) : 0);
    }
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/login") {
    out.contentType = "text/html; charset=utf-8";
    out.body = LoginPage::html(apIp, UserService::needsSetup(), String());
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }

  if (path == "/api/session") {
    const int who = UserService::currentUser();
    String json;
    json.reserve(160);
    json += F("{\"ok\":true,\"setup\":");
    json += UserService::needsSetup() ? F("true") : F("false");
    json += F(",\"user\":");
    if (who >= 0) {
      json += F("{\"name\":\"");
      json += jsonString(UserService::nameOf(who));
      json += F("\",\"role\":\"");
      json += UserService::role(who) == AUTH_ROLE_ADMIN ? F("admin") : F("user");
      json += F("\",\"tokens_today\":");
      const auth_t* a = UserService::core();
      json += String(static_cast<unsigned long>(a != nullptr ? a->users[who].day_tokens : 0));
      json += F(",\"tokens_max\":");
      json += String(static_cast<unsigned long>(a != nullptr ? a->users[who].day_tokens_max : 0));
      json += '}';
    } else {
      json += F("null");
    }
    json += '}';
    setJson(out, json);
    return;
  }

  if (path == "/api/login" || path == "/api/setup") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"请用 POST\"}"));
      return;
    }
    const bool setup = path == "/api/setup";
    if (setup && !UserService::needsSetup()) {
      // The create-admin form must not be a second way in once an account exists.
      out.code = 409;
      out.reason = "Conflict";
      setJson(out, F("{\"ok\":false,\"message\":\"已经存在管理员账号\"}"));
      return;
    }
    const String name = jsonField(body, "user");
    const String pass = jsonField(body, "pass");
    char why[AUTH_AUDIT_TEXT] = {};
    String token;
    bool ok = setup ? UserService::createFirstAdmin(name, pass, why, sizeof(why))
                    : UserService::login(name, pass, &token, why, sizeof(why));
    if (ok && setup) {
      // Creating the account signs you in: making the visitor type the same
      // password twice to prove they remember something they set four
      // milliseconds ago is ceremony, not security.
      ok = UserService::login(name, pass, &token, why, sizeof(why));
    }
    if (!ok) {
      out.code = 401;
      out.reason = "Unauthorized";
      String json = F("{\"ok\":false,\"message\":\"");
      json += jsonString(why[0] != '\0' ? why : "登录失败");
      json += F("\"}");
      setJson(out, json);
      return;
    }
    // The cookie is HttpOnly: the pages have no reason to read the token, and a
    // script that cannot read it cannot leak it to a page the agent published.
    out.extraHeader = String(F("Set-Cookie: sid=")) + token +
                      F("; Path=/; HttpOnly; SameSite=Lax; Max-Age=43200\r\n");
    out.extraHeader += F("Cache-Control: no-store\r\n");
    setJson(out, F("{\"ok\":true}"));
    return;
  }

  if (path == "/api/logout") {
    if(!UserService::logout(UserService::currentToken())){
      out.code=503;out.reason="Storage unavailable";
      setJson(out,F("{\"ok\":false,\"message\":\"会话注销写入失败，请重试\"}"));return;
    }
    if (!post) {
      // The nav bar links here, so a plain click has to land somewhere
      // readable: JSON in a browser tab looks like a bug.
      out.code = 303;
      out.reason = "See Other";
      out.contentType = "text/plain; charset=utf-8";
      out.extraHeader = F("Location: /login\r\nSet-Cookie: sid=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0\r\n");
      out.extraHeader += F("Cache-Control: no-store\r\n");
      out.body = "已退出登录。";
      return;
    }
    out.extraHeader = F("Set-Cookie: sid=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0\r\n");
    out.extraHeader += F("Cache-Control: no-store\r\n");
    setJson(out, F("{\"ok\":true}"));
    return;
  }

  if (path == "/api/users") {
    if (put_or_delete) {
      const String name = formValue(query, "name");
      char why[AUTH_AUDIT_TEXT] = {};
      // PUT with a body changes today's ceilings; without one it removes the
      // account. A DELETE always removes. "Change the budget" and "delete the
      // account" must not be one keystroke apart on a page where both are
      // buttons next to a name.
      if (put && body.length() > 0) {
        // Both fields are read as JSON — bare numbers and quoted strings alike.
        // The page happens to send strings (prompt() gives it strings), so for a
        // long time this route only worked for that one client: sending
        // {"tokens":2000000,"cost":0.5} silently fell back to the default token
        // quota and to milli 0, and **0 means "no money budget"** — a client that
        // asked for a *smaller* ceiling removed the ceiling.
        const bool hasTokens = body.indexOf(F("\"tokens\"")) >= 0;
        const bool hasCost = body.indexOf(F("\"cost\"")) >= 0;
        const long tokensIn = jsonNumber(body, "tokens", -1);
        const double yuanIn = jsonDecimal(body, "cost", -1.0);
        // Written but unreadable is a 400, not a silent default: the whole point
        // of accepting numbers is that the caller means a number.
        if ((hasTokens && tokensIn <= 0) || (hasCost && yuanIn < 0.0)) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, F("{\"ok\":false,\"message\":\"上限要写成数字：{\\\"tokens\\\":2000000,"
                         "\\\"cost\\\":0.5}（元，0 表示不限）\"}"));
          return;
        }
        const uint32_t tokens = tokensIn > 0 ? (uint32_t)tokensIn : (uint32_t)AUTH_DEFAULT_TOKEN_QUOTA;
        // The page speaks yuan because that is the unit on a bill; the ledger
        // keeps thousandths so no rounding happens twice.
        const double yuan = yuanIn >= 0.0 ? yuanIn : 0.0;
        const uint32_t milli = (uint32_t)(yuan * 1000.0 + 0.5);
        if (!UserService::setBudget(name, tokens, milli, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, String(F("{\"ok\":true,\"tokens\":")) + String((unsigned long)tokens) +
                            F(",\"cost_milli\":") + String((unsigned long)milli) + '}');
        return;
      }
      if (!UserService::removeUser(name, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
        return;
      }
      setJson(out, F("{\"ok\":true}"));
      return;
    }
    if (!post) {
      setJson(out, UserService::usersJson());
      return;
    }
    const String name = jsonField(body, "user");
    const String pass = jsonField(body, "pass");
    const bool admin = body.indexOf("\"admin\":true") >= 0;
    char why[AUTH_AUDIT_TEXT] = {};
    // Two writes on one endpoint: creating an account and changing a password
    // are both "POST a user with a password", and a separate path would only
    // duplicate the body parse and the error mapping.
    const bool changePassword = jsonField(body, "action") == "pass";
    const bool done = changePassword ? UserService::setPassword(name, pass, why, sizeof(why))
                                     : UserService::addUser(name, pass, admin, why, sizeof(why));
    if (!done) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
      return;
    }
    setJson(out, F("{\"ok\":true}"));
    return;
  }

  if (path == "/accounts" || path == "/accounts/") {
    out.body = AccountsPage::html(apIp, UserService::nameOf(UserService::currentUser()));
    return;
  }

  // ---- skills (Phase 3.7) ----
  // The catalog with its on/off bits, plus a preview: `?q=<question>` returns the
  // exact index block the agent would inject, which is the only way to see the
  // ranking without reading a transcript.
  // 工作台是唯一一个"改文件"的界面，所以它自己也要在管理门内（见 adminOnlyPath）。
  if (path == "/backup" || path == "/backup/") {
    out.body = BackupPage::html(apIp);
    return;
  }

  if (path == "/apps" || path == "/apps/") {
    out.body = AppsPage::html(apIp);
    return;
  }
  if (path == "/workflows" || path == "/workflows/") {
      out.body = WorkflowsPage::html(apIp);
      return;
    }
    if (path == "/studio" || path == "/studio/") {
    out.body = StudioPage::html(apIp);
    return;
  }
    if (path == "/skills" || path == "/skills/") {
    out.body = SkillsPage::html(apIp);
    return;
  }
  if (path == "/api/skills") {
    if (put_or_delete || post) {
      const String id = body.length() > 0 ? jsonField(body, "id") : formValue(query, "id");
      bool on = true;
      if (body.length() > 0) {
        on = jsonFlag(body, "enabled", true);
      } else {
        on = formValue(query, "enabled") != "0";
      }
      char why[96] = {0};
      if (!SkillService::setEnabled(id, on, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
        return;
      }
      setJson(out, String(F("{\"ok\":true,\"id\":")) + jsonQuote(id) +
                          F(",\"enabled\":") + (on ? F("true") : F("false")) + F("}"));
      return;
    }
    if (path == "/api/skills") {
      String json = F("{\"ok\":true,\"persistent\":");
      json += SkillService::persistent() ? F("true") : F("false");
      json += F(",\"skills\":");
      json += SkillService::listJson();
      const String question = formValue(query, "q");
      if (question.length() > 0) {
        const String block = SkillService::promptBlock(question);
        json += F(",\"block\":");
        json += jsonQuote(block);
        json += F(",\"matched\":");
        json += block.length() > 0 ? F("true") : F("false");
      }
      json += F("}");
      setJson(out, json);
      return;
    }
  }

  // ---- skill bodies (GOAL §12 的"在线编辑", 2026-12-09) ----
  // 改的是注入系统提示的那几段话，不是脚本：存下来的是文本，下一条消息生效，
  // 不用重启。改过的存在 LittleFS 的 skb<index> 里，恢复内置就是把这个值删掉。
  // 写这一段是管理员级的：它改的是每个账号的 Agent 都照着做的指令（见
  // src/HttpPortal.cpp 的 adminOnlyPath），只读留在这里只是为了别把页面拆成两条路。
  if (path == "/api/skills/body") {
    if (post || put_or_delete) {
      const String id = body.length() > 0 ? jsonField(body, "id") : formValue(query, "id");
      const bool reset = jsonFlag(body, "reset", false) || formValue(query, "reset") == "1";
      char why[128] = {0};
      const bool saved = reset ? SkillService::resetBody(id, why, sizeof(why))
                               : SkillService::setBody(id, jsonField(body, "text"), why, sizeof(why));
      if (!saved) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
        return;
      }
      setJson(out, SkillService::bodyTextJson(id));
      return;
    }
    const String json = SkillService::bodyTextJson(formValue(query, "id"));
    if (json.startsWith(F("{\"ok\":false"))) {
      out.code = 400;
      out.reason = "Bad Request";
    }
    setJson(out, json);
    return;
  }

  // ---- conversations (Phase 3.2) ----
  // The store is per account: every call carries the user from the gate, so a
  // second login on the same device cannot list or delete the first one's
  // threads.
  if (path == "/api/sessions") {
    const int user = UserService::currentUser();
    if (user < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      setJson(out, F("{\"ok\":false,\"need_login\":true}"));
      return;
    }
    if (put_or_delete) {
      // One endpoint for the three mutations that name a session, because they
      // all take an id in the query and a short `action`; splitting them would
      // triplicate the argument parsing.
      const String action = formValue(query, "action");
      const String id = formValue(query, "id");
      char why[96] = {};
      if (method.equalsIgnoreCase("DELETE")) {
        const bool sweep = formValue(query, "sweep") == "1";
        const int gone = SessionStore::remove(user, id, sweep, why, sizeof(why));
        if (gone < 0) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, String(F("{\"ok\":true,\"removed\":")) + String(gone) + '}');
        return;
      }
      if (action == "rename") {
        if (!SessionStore::rename(user, id, jsonField(body, "title"), why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, F("{\"ok\":true}"));
        return;
      }
      if (action == "archive" || action == "unarchive") {
        if (!SessionStore::setArchived(user, id, action == "archive", why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, F("{\"ok\":true}"));
        return;
      }
      if (action == "branch") {
        const uint16_t at = (uint16_t)formValue(query, "at").toInt();
        String fresh;
        if (!SessionStore::branch(user, id, at, &fresh, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, String(F("{\"ok\":true,\"id\":\"")) + fresh + F("\"}"));
        return;
      }
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, F("{\"ok\":false,\"message\":\"action 只能是 rename / archive / unarchive / branch\"}"));
      return;
    }
    if (!post) {
      setJson(out, SessionStore::listJson(user, query));
      return;
    }
    const String title = jsonField(body, "title");
    String fresh;
    char why[96] = {};
    if (!SessionStore::create(user, title, &fresh, why, sizeof(why))) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
      return;
    }
    setJson(out, String(F("{\"ok\":true,\"id\":\"")) + fresh + F("\"}"));
    return;
  }
  if (path == "/api/sessions/turns") {
    const int user = UserService::currentUser();
    if (user < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      setJson(out, F("{\"ok\":false,\"need_login\":true}"));
      return;
    }
    setJson(out, SessionStore::turnsJson(user, formValue(query, "id")));
    return;
  }

  // Phase 5.3: the workspace over HTTP. Every branch answers with the store's own
  // Chinese refusal instead of a bare status: "没有这个文件" and "这段原文在文件里出现
  // 了 2 处" are the two things a caller can act on, and a 400 alone is not.
  if (path == "/api/workspace" || path.startsWith("/api/workspace/")) {
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    char why[WS_WHY_MAX] = {0};
    const bool del = method.equalsIgnoreCase("DELETE");

    if (path == "/api/workspace") {
      if (method.equalsIgnoreCase("GET")) {
        if (WorkspaceStore::persistent() && !WorkspaceStore::ensureLoaded()) {
          out.code = 503;
          out.reason = "Service Unavailable";
          out.body = F("{\"ok\":false,\"message\":\"工作区索引不可用\"}");
          return;
        }
        out.body = String(F("{\"ok\":true,\"persistent\":")) +
                   (WorkspaceStore::persistent() ? "true" : "false") +
                   F(",\"projects\":") + WorkspaceStore::projectsJson() + F("}");
        return;
      }
      if (post) {
        // `name` is the field every caller here uses, but the agent tools and the
        // file route call the same thing `project`; accepting both is cheaper than
        // making people read the source to find out which one this route picked.
        String wanted = bodyValue(body, "name");
        if (wanted.length() == 0) wanted = bodyValue(body, "project");
        const int index = WorkspaceStore::create(wanted, bodyValue(body, "title"),
                                                 bodyValue(body, "root"), why, sizeof(why));
        if (index < 0) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
          return;
        }
        out.body = String(F("{\"ok\":true,\"project\":")) + WorkspaceStore::projectJson(index) +
                   F("}");
        return;
      }
      if (del) {
        const int index = WorkspaceStore::findProject(projectFromQuery(query));
        if (index < 0) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote("没有这个项目") + F("}");
          return;
        }
        if (!WorkspaceStore::remove(index, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
          return;
        }
        out.body = F("{\"ok\":true}");
        return;
      }
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.body = F("{\"ok\":false,\"message\":\"工作区只支持 GET/POST/DELETE\"}");
      return;
    }

    if (path == "/api/workspace/files") {
      const int index = WorkspaceStore::findProject(projectFromQuery(query));
      String json;
      if (index < 0 || !WorkspaceStore::listFiles(index, &json, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = json;
      return;
    }

    if (path == "/api/workspace/file") {
      // PUT carries the file in the body, so its project/path come from there too;
      // GET and DELETE address it in the query, where a URL can name it.
      // 项目在 body 里叫 name（和 /api/workspace 一致），Agent 工具里叫 project；
      // 两种都收，不然只有读过源码的人知道该传哪个。
      const String name = put ? projectValue(body) : projectFromQuery(query);
      const String filePath = put ? pickValue(body, "path", "file") : formValue(query, "path");
      const int index = WorkspaceStore::findProject(name);
      if (index < 0) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote("没有这个项目") + F("}");
        return;
      }
      if (del) {
        if (!WorkspaceStore::removeFile(index, filePath, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
          return;
        }
        out.body = F("{\"ok\":true}");
        return;
      }
      if (put) {
        bool changed = false;
        const String mode = bodyValue(body, "mode");
        if (mode == "patch") {
          unsigned hits = 0;
          const bool ok = WorkspaceStore::patchFile(index, filePath, bodyValue(body, "find"),
                                                    bodyValue(body, "replace"), &hits, &changed,
                                                    why, sizeof(why));
          if (ok) {
            out.body = String(F("{\"ok\":true,\"changed\":")) + (changed ? "true" : "false") +
                       F(",\"hits\":") + String(hits) + F("}");
            return;
          }
        } else {
          const String text = bodyValue(body, "text");
          const bool ok = WorkspaceStore::writeFile(index, filePath, text.c_str(), text.length(),
                                                    &changed, why, sizeof(why), mode == "create");
          if (ok) {
            out.body = String(F("{\"ok\":true,\"changed\":")) + (changed ? "true" : "false") +
                       F(",\"bytes\":") + String(static_cast<unsigned long>(text.length())) +
                       F("}");
            return;
          }
        }
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      // GET: the file itself as text. A binary file would need out.raw plus a buffer
      // that outlives this call, and nothing on this board writes one yet.
      PsramString fileBody;
      if (!WorkspaceStore::readFile(index, filePath, &fileBody, why, sizeof(why))) {
        out.code = 404;
        out.reason = "Not Found";
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      const char* type = ws_content_type(filePath.c_str(), filePath.length());
      out.body = String(F("{\"ok\":true,\"path\":")) + jsonQuote(filePath) + F(",\"type\":") +
                 jsonQuote(String(type)) + F(",\"bytes\":") +
                 String(static_cast<unsigned long>(fileBody.length())) + F(",\"text\":") +
                 jsonQuote(String(fileBody.c_str())) + F("}");
      return;
    }

    if (path == "/api/workspace/snapshot" && post) {
      const int index = WorkspaceStore::findProject(bodyValue(body, "name"));
      String id;
      if (index < 0 ||
          !WorkspaceStore::snapshot(index, bodyValue(body, "label"), &id, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"id\":")) + jsonQuote(id) + F("}");
      return;
    }

    if (path == "/api/workspace/publish" && (post || del)) {
      const int index = WorkspaceStore::findProject(bodyValue(body, "name"));
      const String version = bodyValue(body, "version");
      // An empty version means UNPUBLISH in ws_publish, and a POST that forgot the
      // field must not take an app offline while answering ok. Unpublishing has its
      // own verb for that reason.
      if (post && version.length() == 0) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote("上线要指定一个版本号（先 snapshot）；下线请用 DELETE") + F("}");
        return;
      }
      if (index < 0 ||
          !WorkspaceStore::publish(index, del ? String() : version, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = F("{\"ok\":true}");
      return;
    }

    // Roll the working copy back to a snapshot. The files of a version are
    // content-addressed blobs that never left the flash, so this only rewrites the
    // index - and it is the same call the agent's workspace_rollback tool makes, so
    // the route existing is what makes that tool testable without an LLM in the loop.
    if (path == "/api/workspace/restore" && post) {
      const int index = WorkspaceStore::findProject(bodyValue(body, "name"));
      const String version = bodyValue(body, "version");
      if (index < 0 ||
          !WorkspaceStore::restoreVersion(index, version, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"version\":")) + jsonQuote(version) + F("}");
      return;
    }

    out.code = 404;
    out.reason = "Not Found";
    out.body = F("{\"ok\":false,\"message\":\"工作区没有这个接口\"}");
    return;
  }
  // ---------------------- 应用数据（5.5） ----------------------
  //
  // 沙箱把应用变成不透明源，所以它发过来的是跨源请求：应答必须带 CORS 头，
  // 否则浏览器拿到了也会把响应体锁起来。这个接口在登录门之外，认的是应用自己的
  // 令牌——应用是公开的，它的数据也就和它的页面一样公开，但不能跨应用。
  if (path == "/api/appdata") {
    // A GET or a DELETE has no body, so the same three values may arrive in the
    // query string. Reading only the body made every GET answer "没有这个应用"
    // while the PUT beside it worked — the request was fine, the reader was not.
    const String app = pickValue(body, "app", "name").length() > 0
                           ? pickValue(body, "app", "name")
                           : formValue(query, "app");
    const String key = pickValue(body, "key", "k").length() > 0 ? pickValue(body, "key", "k")
                                                                : formValue(query, "key");
    const String token = pickValue(body, "token", "t").length() > 0
                             ? pickValue(body, "token", "t")
                             : formValue(query, "token");
    // `rev` 只从 query 读：PATCH 的正文本身就是一个键值对象，在正文里找 "rev"
    // 会和"某个应用真的存了一个叫 rev 的键"撞车。GET 没有正文，PUT/DELETE 的正文
    // 只有一个 value，统一走 query 就不会有歧义。
    const String revText = formValue(query, "rev");
    const bool hasRev = revText.length() > 0;
    const bool options = method.equalsIgnoreCase("OPTIONS");
    out.extraHeader = "Access-Control-Allow-Origin: *\r\n"
                      "Access-Control-Allow-Methods: GET, PUT, POST, PATCH, DELETE, OPTIONS\r\n"
                      "Access-Control-Allow-Headers: Content-Type\r\n"
                      "Access-Control-Max-Age: 600\r\n";
    if (options) {
      out.code = 204;
      out.reason = "No Content";
      out.contentType = "text/plain; charset=utf-8";
      return;
    }

    const int index = WorkspaceStore::findProject(app);
    char why[APPDATA_STATUS_MAX];
    why[0] = '\0';
    if (index < 0) {
      out.code = 404;
      out.reason = "Not Found";
      out.body = String(F("{\"ok\":false,\"error\":\"app\",\"message\":")) +
                 jsonQuote(appdata_status_text(APPDATA_ERR_APP)) + F("}");
      return;
    }
    const String expected = WorkspaceStore::appToken(index);
    if (expected.length() != APPDATA_TOKEN_LEN || token != expected) {
      out.code = 403;
      out.reason = "Forbidden";
      // 令牌不对说明有别的页面在试这块数据：这条错误比一次 403 更值得留在页面上。
      AppManager::noteError(app.c_str(), APMGR_AUTH, "应用数据令牌不对", 24);
      out.body = String(F("{\"ok\":false,\"error\":\"token\",\"message\":")) +
                 jsonQuote(appdata_status_text(APPDATA_ERR_TOKEN)) + F("}");
      return;
    }

    if (path == "/api/appdata" && method.equalsIgnoreCase("GET")) {
      if (key.length() == 0) {
        out.body = WorkspaceStore::appDataJson(index);
        return;
      }
      PsramString value;
      if (!WorkspaceStore::appDataGet(index, key, &value, why, sizeof(why))) {
        out.code = 404;
        out.reason = "Not Found";
        out.body = String(F("{\"ok\":false,\"error\":\"key\",\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("这个键还没有值")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"key\":")) + jsonQuote(key) + F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(value.length()));
      // 读一个键就要能拿到版本号，否则"读到再条件写"这条协议的第一步无处落脚。
      out.body += F(",\"rev\":");
      out.body += String(static_cast<unsigned long>(WorkspaceStore::appDataRev(index)));
      out.body += F(",\"value\":");
      out.body += jsonQuote(String(value.c_str(), static_cast<unsigned int>(value.length())));
      out.body += '}';
      return;
    }

    if (path == "/api/appdata" && (method.equalsIgnoreCase("PUT") || method.equalsIgnoreCase("POST"))) {
      // An empty value is a legal thing to store, so "no value at all" has to be
      // told apart from "an empty one"; otherwise a truncated body silently
      // overwrites a key with nothing.
      if (body.indexOf("\"value\"") < 0 && body.indexOf("\"v\"") < 0) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"error\":\"value\",\"message\":")) +
                   jsonQuote(String("要带 value 字段（存空字符串就写两对引号）")) + F("}");
        return;
      }
      const String value = pickValue(body, "value", "v");
      uint32_t revOut = 0;
      const appdata_status_t st = WorkspaceStore::appDataSetRev(
          index, key, value.c_str(), value.length(), hasRev, revText.c_str(), revText.length(),
          &revOut, why, sizeof(why));
      if (st != APPDATA_OK) {
        if (st == APPDATA_ERR_CONFLICT) {
          // 409 不是错误日志：两个人同时改同一块数据是正常的事，页面拿到当前版本号
          // 重读一遍就能继续。留在应用错误列表里只会把真正的问题挤掉。
          out.code = 409;
          out.reason = "Conflict";
          out.body = String(F("{\"ok\":false,\"error\":\"conflict\",\"rev\":")) +
                     String(static_cast<unsigned long>(revOut)) + F(",\"message\":") +
                     jsonQuote(why[0] != '\0' ? String(why)
                                                : String(appdata_status_text(st))) +
                     F("}");
        } else {
          // 配额写满是应用自己的问题（它在漏存东西），不是攻击，所以单独一类。
          if (st == APPDATA_ERR_QUOTA) {
            AppManager::noteError(app.c_str(), APMGR_QUOTA, why, strlen(why));
          }
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"error\":")) +
                     jsonQuote(String(appdata_status_name(st))) + F(",\"message\":") +
                     jsonQuote(why[0] != '\0' ? String(why) : String("写不进去")) + F("}");
        }
        return;
      }
      out.body = String(F("{\"ok\":true,\"key\":")) + jsonQuote(key) + F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(value.length()));
      out.body += F(",\"rev\":");
      out.body += String(static_cast<unsigned long>(revOut));
      out.body += '}';
      return;
    }

    if (path == "/api/appdata" && method.equalsIgnoreCase("DELETE")) {
      uint32_t revOut = 0;
      const appdata_status_t st = WorkspaceStore::appDataRemoveRev(
          index, key, hasRev, revText.c_str(), revText.length(), &revOut, why, sizeof(why));
      if (st == APPDATA_ERR_CONFLICT) {
        out.code = 409;
        out.reason = "Conflict";
        out.body = String(F("{\"ok\":false,\"error\":\"conflict\",\"rev\":")) +
                   String(static_cast<unsigned long>(revOut)) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why)
                                              : String(appdata_status_text(st))) +
                   F("}");
        return;
      }
      if (st != APPDATA_OK) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"error\":")) +
                   jsonQuote(String(appdata_status_name(st))) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why) : String("删不掉")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"removed\":")) + jsonQuote(key) + F(",\"rev\":");
      out.body += String(static_cast<unsigned long>(revOut));
      out.body += '}';
      return;
    }

    if (path == "/api/appdata" && method.equalsIgnoreCase("PATCH")) {
      // 一次请求改多个键：要么全成，要么一个都不动（存储层先把整份请求算完再动 flash）。
      // 正文就是一层的键值对象 —— 不是 {"value": ...}，也不是数组。
      const String dels = formValue(query, "del");
      size_t written = 0;
      size_t removed = 0;
      uint32_t revOut = 0;
      const appdata_status_t st = WorkspaceStore::appDataPatch(
          index, body.c_str(), body.length(), dels, hasRev, revText.c_str(), revText.length(),
          &written, &removed, &revOut, why, sizeof(why));
      if (st == APPDATA_ERR_CONFLICT) {
        out.code = 409;
        out.reason = "Conflict";
        out.body = String(F("{\"ok\":false,\"error\":\"conflict\",\"rev\":")) +
                   String(static_cast<unsigned long>(revOut)) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why)
                                              : String(appdata_status_text(st))) +
                   F("}");
        return;
      }
      if (st != APPDATA_OK) {
        if (st == APPDATA_ERR_QUOTA) {
          AppManager::noteError(app.c_str(), APMGR_QUOTA, why, strlen(why));
        }
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"error\":")) +
                   jsonQuote(String(appdata_status_name(st))) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why) : String("改不进去")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"rev\":")) +
                 String(static_cast<unsigned long>(revOut)) + F(",\"set\":") +
                 String(static_cast<unsigned long>(written)) + F(",\"del\":") +
                 String(static_cast<unsigned long>(removed)) + F("}");
      return;
    }

    out.code = 405;
    out.reason = "Method Not Allowed";
    out.body = F("{\"ok\":false,\"message\":\"用法：GET / PUT / PATCH / DELETE /api/appdata"
                  "（PATCH 的正文是一层键值对象，?del=a,b 删键，?rev=N 做条件写）\"}");
    return;
  }

  if (path == "/knowledge") {
    const int user = UserService::currentUser();
    if (user < 0 || UserService::role(user) != AUTH_ROLE_ADMIN) {
      out.code = 403;
      out.reason = "Forbidden";
      out.body = F("<!doctype html><meta charset=utf-8><title>知识库</title>"
                   "<h1>需要管理员</h1><a href=\"/\">回到工作台</a>");
      return;
    }
    out.body = KnowledgePage::html();
    return;
  }
  if (path == "/api/kb") {
    const int kbUser = UserService::currentUser();
    if (kbUser < 0) {
      out.contentType = "application/json; charset=utf-8";
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    if (method.equalsIgnoreCase("GET")) {
      const String kbQuery = formValue(query, "q");
      out.contentType = "application/json; charset=utf-8";
      if (kbQuery.length() > 0) {
        out.body = KnowledgeStore::searchJson(kbUser, kbQuery, 12000);
      } else {
        out.body = KnowledgeStore::listJson(kbUser);
      }
      return;
    }
    if (method.equalsIgnoreCase("PUT") || method.equalsIgnoreCase("POST")) {
      const String id = bodyValue(body, "id");
      const String title = bodyValue(body, "title");
      const String typeName = bodyValue(body, "type");
      const String text = bodyValue(body, "text");
      String docId(id);
      if (docId.length() == 0) {
        char made[16];
        snprintf(made, sizeof(made), "kb%08lx",
                 static_cast<unsigned long>(esp_random() & 0xFFFFFFFFul));
        docId = made;
      }
      char why[KB_WHY_MAX] = {0};
      const kb_type_t type =
          typeName.length() > 0 ? kb_type_from_name(typeName.c_str(), typeName.length()) : KB_TYPE_TEXT;
      const bool ok = KnowledgeStore::addText(kbUser, docId, title, type, text.c_str(),
                                              text.length(), why, sizeof(why));
      out.contentType = "application/json; charset=utf-8";
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
      } else {
        out.body = String(F("{\"ok\":true,\"id\":")) + jsonQuote(docId) + F("}");
      }
      return;
    }
    if (method.equalsIgnoreCase("DELETE")) {
      char why[KB_WHY_MAX] = {0};
      const bool ok = KnowledgeStore::removeDoc(kbUser, formValue(query, "id"), why, sizeof(why));
      out.contentType = "application/json; charset=utf-8";
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
      } else {
        out.body = F("{\"ok\":true}");
      }
      return;
    }
    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"只支持 GET/PUT/DELETE\"}");
    return;
  }

  // 备份：导出走 GET，恢复分两步（先分段上传，再 apply）。
  // 分段不是花样：一次 96 KB 的 POST 要一整块连续内部堆，这块板子上没有。
  if (path == "/api/backup" || path.startsWith("/api/backup/")) {
    out.contentType = "application/json; charset=utf-8";
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }

    if (path == "/api/backup" && method.equalsIgnoreCase("GET")) {
      out.body = BackupStore::statusJson();
      return;
    }

    if (path == "/api/backup/export" && method.equalsIgnoreCase("GET")) {
      size_t len = 0;
      size_t entries = 0;
      size_t leftOut = 0;
      char why[BK_WHY_MAX] = {0};
      const char* bundle = BackupStore::exportBundle(&len, &entries, &leftOut, why, sizeof(why));
      if (bundle == nullptr || len == 0) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      // 正文直接从 PSRAM 缓冲发出去，不再复制一份到 String：
      // 内部堆只剩几十 KB，复制一次等于把一份备份变成两次内存开销。
      out.contentType = "application/octet-stream";
      out.extraHeader = F("Content-Disposition: attachment; filename=\"board-backup.bin\"\r\n");
      out.extraHeader += F("X-Backup-Entries: ");
      out.extraHeader += static_cast<unsigned>(entries);
      out.extraHeader += F("\r\nX-Backup-Left-Out: ");
      out.extraHeader += static_cast<unsigned>(leftOut);
      out.extraHeader += F("\r\n");
      out.raw = bundle;
      out.rawLen = len;
      return;
    }

    if (path == "/api/backup/upload" &&
        (method.equalsIgnoreCase("PUT") || method.equalsIgnoreCase("POST"))) {
      const long ofs = formValue(query, "ofs").toInt();
      size_t filled = 0;
      char why[BK_WHY_MAX] = {0};
      if (!BackupStore::uploadAppend(body.c_str(), body.length(),
                                    static_cast<size_t>(ofs < 0 ? 0 : ofs), &filled, why,
                                    sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"bytes\":")) + static_cast<unsigned>(filled) + F("}");
      return;
    }

    if (path == "/api/backup/upload" && method.equalsIgnoreCase("DELETE")) {
      BackupStore::uploadCancel();
      out.body = F("{\"ok\":true,\"cancelled\":true}");
      return;
    }

    if (path == "/api/backup/apply" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      const bool dryRun = formValue(query, "dry") == "1";
      size_t added = 0;
      size_t overwritten = 0;
      size_t skipped = 0;
      size_t refused = 0;
      char why[BK_WHY_MAX] = {0};
      const bool ok = BackupStore::apply(dryRun, &added, &overwritten, &skipped, &refused, why,
                                        sizeof(why));
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"dry\":")) + (dryRun ? "true" : "false") +
                 F(",\"added\":") + static_cast<unsigned>(added) + F(",\"overwritten\":") +
                 static_cast<unsigned>(overwritten) + F(",\"skipped\":") +
                 static_cast<unsigned>(skipped) + F(",\"refused\":") +
                 static_cast<unsigned>(refused) + F("}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/backup、GET /api/backup/export、PUT /api/backup/upload?ofs=、POST /api/backup/apply[?dry=1]、DELETE /api/backup/upload\"}");
    return;
  }
  if (path == "/api/sync" || path.startsWith("/api/sync/")) {
    out.contentType = "application/json; charset=utf-8";

    if (path == "/api/sync" && method.equalsIgnoreCase("GET")) {
      // ???????? 47 ??????? 6.5 ?????"???????"
      // ??????scan=1 ?????/??????????? scanned ???
      out.body = SyncStore::statusJson(formValue(query, "scan") == "1");
      return;
    }

    if (path == "/api/sync/export" && method.equalsIgnoreCase("GET")) {
      PsramString bundle;
      size_t records = 0;
      size_t leftOut = 0;
      char why[SYNC_WHY_MAX] = {0};
      if (!SyncStore::exportBundle(&bundle, &records, &leftOut, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      // 包本身是文本（状态头 + #BODIES + 正文），Content-Type 说清楚，
      // 下载名固定，用户拿到的就是一个能再喂回来的文件。
      out.contentType = "text/plain; charset=utf-8";
      out.extraHeader = F("Content-Disposition: attachment; filename=\"board-sync.txt\"\r\n");
      out.extraHeader += F("X-Sync-Records: ");
      out.extraHeader += static_cast<unsigned>(records);
      out.extraHeader += F("\r\nX-Sync-Left-Out: ");
      out.extraHeader += static_cast<unsigned>(leftOut);
      out.extraHeader += F("\r\n");
      out.body = String(bundle.c_str(), static_cast<unsigned>(bundle.length()));
      return;
    }

    if (path == "/api/sync/import" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      size_t applied = 0;
      size_t conflicts = 0;
      size_t queued = 0;
      size_t skipped = 0;
      char why[SYNC_WHY_MAX] = {0};
      const bool ok = SyncStore::importBundle(body.c_str(), body.length(), &applied, &conflicts,
                                             &queued, &skipped, why, sizeof(why));
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"applied\":")) + static_cast<unsigned>(applied) +
                 F(",\"conflicts\":") + static_cast<unsigned>(conflicts) + F(",\"queued\":") +
                 static_cast<unsigned>(queued) + F(",\"skipped\":") +
                 static_cast<unsigned>(skipped) + F("}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/sync、GET /api/sync/export、POST /api/sync/import\"}");
    return;
  }

  if (path == "/api/workflows" || path.startsWith("/api/workflows/")) {
    out.contentType = "application/json; charset=utf-8";
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }

    if (path == "/api/workflows" && method.equalsIgnoreCase("GET")) {
      out.body = WorkflowStore::listJson();
      return;
    }

    // Create. A trigger the board does not implement is refused here rather than
    // stored as "manual": a schedule that quietly became manual is worse than an
    // error, because nothing will ever tell the user it never ran.
    if (path == "/api/workflows" && (post || method.equalsIgnoreCase("PUT"))) {
      const String name = pickValue(body, "name", "wf");
      const String title = bodyValue(body, "title");
      String triggerText = pickValue(body, "trigger", "when");
      if (triggerText.length() == 0) triggerText = "manual";
      const wf_trigger_t trigger = wf_trigger_from(triggerText.c_str(), triggerText.length());
      char why[WF_WHY_MAX] = {0};
      if (trigger == WF_TRIGGER_COUNT) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"trigger 只能是 manual、every 或 daily\"}");
        return;
      }
      const uint16_t every = static_cast<uint16_t>(
          jsonNumber(body, "every", jsonNumber(body, "minutes", 0)));
      const uint16_t at = static_cast<uint16_t>(
          jsonNumber(body, "at", jsonNumber(body, "minute", 0)));
      const String prompt = bodyValue(body, "prompt");
      if (!WorkflowStore::create(name, title, static_cast<uint8_t>(trigger), every, at, prompt, why,
                                 sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"name\":")) + jsonQuote(name) + F(",\"page\":") +
                 jsonQuote(WorkflowStore::pageName(name)) + F("}");
      return;
    }

    if (path == "/api/workflows/run" && post) {
      const String name = pickValue(body, "name", "wf");
      char why[WF_WHY_MAX] = {0};
      if (!WorkflowStore::runNow(name, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = F("{\"ok\":true,\"queued\":true,\"note\":\"一秒内开始跑，结果写成页面\"}");
      return;
    }

    if ((method.equalsIgnoreCase("PATCH") || method.equalsIgnoreCase("PUT") || post) &&
        path != "/api/workflows") {
      out.code = 405;
      out.body = F("{\"ok\":false,\"message\":\"只有 /api/workflows 和 /api/workflows/run\"}");
      return;
    }

    // Enable/disable rides on PUT with a body: the name is in the body, not the
    // path, because a workflow name is user text and does not belong in a URL
    // segment that the router would have to unescape.
    if (path == "/api/workflows" && method.equalsIgnoreCase("PATCH")) {
      const String name = pickValue(body, "name", "wf");
      const String on = pickValue(body, "enabled", "on");
      const bool enabled = on == "true" || on == "1" || on == "on";
      char why[WF_WHY_MAX] = {0};
      if (!WorkflowStore::setEnabled(name, enabled, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"enabled\":")) + (enabled ? "true" : "false") + F("}");
      return;
    }

    if (path == "/api/workflows" && method.equalsIgnoreCase("DELETE")) {
      String name = formValue(query, "name");
      if (name.length() == 0) name = pickValue(body, "name", "wf");
      char why[WF_WHY_MAX] = {0};
      if (!WorkflowStore::remove(name, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = F("{\"ok\":true}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET/POST/PATCH/DELETE /api/workflows、POST /api/workflows/run\"}");
    return;
  }

  if(path.startsWith("/api/c5/")) {
    std::unique_lock lock(linkMutex, std::try_to_lock);
    // The pump holds the lock for a burst of SDIO transactions. Wait briefly
    // for those, but not for a full multi-second enumeration ladder.
    for(int i=0;!lock && i<40;++i){delay(2);if(lock.try_lock())break;}
    if(!lock){out.code=503;setJson(out,R"({"ok":false,"message":"C5 正在初始化，请稍后重试"})");return;}
  if (path == "/api/c5/wifi" || path == "/api/c5/scan" || path == "/api/c5/connect" ||
      path == "/api/c5/reconnect" || path == "/api/c5/disconnect") {
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    out.contentType = "application/json; charset=utf-8";
    C5Link& link = C5Link::instance();
    // IPv4 在线上是网络字节序，JSON 里要人看得懂的点分十进制。
    auto ipText = [](uint32_t v) {
      char buf[16];
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", (unsigned)(v & 0xFF),
               (unsigned)((v >> 8) & 0xFF), (unsigned)((v >> 16) & 0xFF),
               (unsigned)((v >> 24) & 0xFF));
      return String(buf);
    };

    if (path == "/api/c5/scan" && !post) {
      proto_scan_entry_t list[C5Link::kScanMax];
      const int n = link.scanEntries(list, C5Link::kScanMax);
      String json = F("{\"ok\":true,\"state\":\"");
      json += link.scanState();
      json += F("\",\"seq\":");
      json += String(link.scanSeq());
      json += F(",\"partial\":");
      json += link.scanPartial() ? "true" : "false";
      json += F(",\"error_code\":");
      json += String(link.scanError());
      json += F(",\"count\":");
      json += String(n);
      json += F(",\"at_ms\":");
      json += String(link.scanAtMs());
      json += F(",\"items\":[");
      for (int i = 0; i < n; ++i) {
        const proto_scan_entry_t& e = list[i];
        if (i > 0) json += ',';
        String ssid;
        const size_t slen = e.ssid_len < sizeof(e.ssid) ? e.ssid_len : sizeof(e.ssid);
        for (size_t k = 0; k < slen; ++k) ssid += static_cast<char>(e.ssid[k]);
        json += F("{\"ssid\":\"");
        json += jsonString(ssid);
        json += F("\",\"rssi\":");
        json += String(static_cast<int>(e.rssi));
        json += F(",\"channel\":");
        json += String(static_cast<int>(e.channel));
        json += F(",\"band\":\"");
        json += e.band == 1 ? "5" : "2.4";
        json += F("\",\"auth\":");
        json += String(static_cast<int>(e.authmode));
        json += '}';
      }
      json += F("]}");
      out.body = json;
      return;
    }

    if (path == "/api/c5/scan") {
      if (!link.ready()) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"message\":\"上行链路还没到 READY：先看 /api/status 的 c5link\"}");
        return;
      }
      const bool sent = link.scan();
      out.code = sent ? 200 : 502;
      out.body = sent ? String(F("{\"ok\":true,\"sent\":true,\"seq\":")) + String(link.scanSeq()) + "}"
                      : String(F("{\"ok\":false,\"message\":\"扫描命令没发出去\"}"));
      return;
    }

    if (path == "/api/c5/connect") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST：{\\\"ssid\\\":\\\"…\\\",\\\"pass\\\":\\\"…\\\"}\"}");
        return;
      }
      const String ssid = pickValue(body, "ssid", "name");
      const String pass = pickValue(body, "pass", "password");
      if (ssid.length() == 0) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"要带 ssid\"}");
        return;
      }
      // The limits come from protocol/proto_codec.h and are checked on all three
      // sides. Saying which one broke here beats a 502 from the radio later: the
      // wire field carries 63 bytes, so a 64-hex raw PSK cannot travel at all.
      if (ssid.length() > PROTO_SSID_MAX) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":\"SSID 最多 32 字节，这个有 ")) +
                   String((unsigned)ssid.length()) + F(" 字节\"}");
        return;
      }
      if (pass.length() > PROTO_PASS_MAX || (pass.length() > 0 && pass.length() < PROTO_PASS_MIN)) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":\"密码要么留空（开放网络），要么 8 到 63 字节；"
                            "64 位十六进制 PSK 协议里放不下，按口令填。这个有 ")) +
                   String((unsigned)pass.length()) + F(" 字节\"}");
        return;
      }
      if (!link.ready()) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"message\":\"上行链路还没到 READY：先看 /api/status 的 c5link\"}");
        return;
      }
      const bool sent = link.connect(ssid.c_str(), ssid.length(), pass.c_str(), pass.length());
      if (!sent) {
        out.code = 502;
        out.body = F("{\"ok\":false,\"message\":\"连接命令没发出去\"}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"sent\":true,\"ssid\":\"")) + jsonString(ssid) + '"' + '}';
      return;
    }

    // 重连：不带凭据，让 C5 用它自己 NVS 里存着的那一组。有人把密码填错（网页上的
    // "换网络"）或者某个测试故意把关联弄断之后，这条是唯一不需要口令就能把上行接回来
    // 的路——而这正是 UPLINK_VIA_C5 为 1 时最要紧的一条（板子的唯一地址就在 C5 的租约上）。
    if (path == "/api/c5/reconnect") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST（空 body）：用 C5 里存着的那一组凭据重新连\"}");
        return;
      }
      if (!link.ready()) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"message\":\"上行链路还没到 READY：先看 /api/status 的 c5link\"}");
        return;
      }
      if (!link.reconnect()) {
        out.code = 502;
        out.body = F("{\"ok\":false,\"message\":\"重连命令没发出去\"}");
        return;
      }
      out.body = F("{\"ok\":true,\"sent\":true,\"from\":\"nvs\"}");
      return;
    }

    if (path == "/api/c5/disconnect") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST\"}");
        return;
      }
      const bool sent = link.disconnect();
      out.code = sent ? 200 : 502;
      out.body = sent ? String(F("{\"ok\":true,\"sent\":true}"))
                      : String(F("{\"ok\":false,\"message\":\"断开命令没发出去\"}"));
      return;
    }

    // GET /api/c5/wifi：C5 眼里的世界。四个快照都是"到了就存"，没有一个"看到过
    // 没有"的区分时，界面分不清"没连"和"还没问过"——所以每块都带 seen。
    proto_sta_state_t sta{};
    proto_ipinfo_t ip{};
    proto_link_stats_t remote{};
    const bool sta_seen = link.staState(&sta);
    const bool ip_seen = link.ipInfo(&ip);
    const bool stats_seen = link.remoteStats(&remote);
    // 这三块都是"C5 主动推、到了就存"，而 C5 并不会主动报 IP（连上之后也不自动
    // 推 STA 状态）。没人问过就直接读，界面永远看到 seen:false——分不清"没连上"
    // 和"还没问过"。所以缺什么就在这次请求里补问一次：发命令不阻塞，下一次读
    // 就有答案，而这一拍仍然如实回答 seen:false。
    // 还有第二种"看到过但没用"：连上之前问过一次，C5 老实回了 0.0.0.0，快照就
    // 从此记得"IP 是零"。所以已连上却读到零时要再问一遍——否则界面会一直说
    // "连上了，没有 IP"，而真实情况是"它拿到 IP 了，我们没再问"。没连上时不再
    // 反复问：C5 在没连上时只会回零，问了也白问，还白占一次 CMD53。
    const bool want_ip = !ip_seen || (ip.ip == 0 && sta_seen && sta.state == PROTO_STA_PHASE_CONNECTED);
    if (link.ready() && (!sta_seen || want_ip || !stats_seen)) {
      if (!sta_seen) link.requestState();
      if (want_ip) link.requestIpInfo();
      if (!stats_seen) link.requestStats();
    }
    String json = F("{\"ok\":true,\"ready\":");
    json += link.ready() ? "true" : "false";
    json += F(",\"state\":\"");
    json += link.stateName();
    json += F("\",\"khz\":");
    json += String(link.sdioKhz());
    json += F(",\"width\":");
    json += String(link.sdioWidth());

    json += F(",\"sta\":{\"seen\":");
    json += sta_seen ? "true" : "false";
    if (sta_seen) {
      json += F(",\"phase\":");
      json += String(static_cast<int>(sta.state));
      json += F(",\"connected\":");
      json += sta.state == PROTO_STA_PHASE_CONNECTED ? "true" : "false";
      json += F(",\"rssi\":");
      json += String(static_cast<int>(sta.rssi));
      json += F(",\"channel\":");
      json += String(static_cast<int>(sta.channel));
      json += F(",\"band\":\"");
      json += sta.band == 1 ? "5" : "2.4";
      json += F("\",\"ssid\":\"");
      String ssid;
      const size_t slen = sta.ssid_len < sizeof(sta.ssid) ? sta.ssid_len : sizeof(sta.ssid);
      for (size_t k = 0; k < slen; ++k) ssid += static_cast<char>(sta.ssid[k]);
      json += jsonString(ssid);
      json += '"';
    }
    json += '}';

    json += F(",\"ip\":{\"seen\":");
    json += ip_seen ? "true" : "false";
    if (ip_seen) {
      json += F(",\"ip\":\"");
      json += ipText(ip.ip);
      json += F("\",\"netmask\":\"");
      json += ipText(ip.netmask);
      json += F("\",\"gateway\":\"");
      json += ipText(ip.gateway);
      json += F("\",\"dns\":\"");
      json += ipText(ip.dns_primary);
      json += '"';
    }
    json += '}';

    json += F(",\"remote\":{\"seen\":");
    json += stats_seen ? "true" : "false";
    if (stats_seen) {
      json += F(",\"tx_frames\":");
      json += String(static_cast<unsigned>(remote.tx_frames));
      json += F(",\"rx_frames\":");
      json += String(static_cast<unsigned>(remote.rx_frames));
      json += F(",\"link_errors\":");
      json += String(static_cast<unsigned>(remote.link_errors));
    }
    json += '}';

    json += F(",\"scan\":{\"count\":");
    json += String(link.scanCount());
    json += F(",\"at_ms\":");
    json += String(link.scanAtMs());
    json += F("}}");
    out.body = json;
    return;
  }
  }
  if (path == "/api/apps" || path == "/api/apps/errors" || path == "/api/apps/error") {
    out.contentType = "application/json; charset=utf-8";

    if (path == "/api/apps/error") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST\"}");
        return;
      }
      const String app = pickValue(body, "app", "name");
      const String token = pickValue(body, "token", "t");
      const int index = WorkspaceStore::findProject(app);
      if (index < 0) {
        out.code = 404;
        out.reason = "Not Found";
        out.body = F("{\"ok\":false,\"message\":\"没有这个应用\"}");
        return;
      }
      if (token.length() != APPDATA_TOKEN_LEN || token != WorkspaceStore::appToken(index)) {
        out.code = 403;
        out.reason = "Forbidden";
        out.body = F("{\"ok\":false,\"message\":\"应用的令牌不对\"}");
        return;
      }
      const String text = pickValue(body, "text", "message");
      const String kind = pickValue(body, "kind", "k");
      AppManager::noteError(app.c_str(), apmgr_kind_from(kind.c_str(), kind.length()),
                            text.c_str(), static_cast<size_t>(text.length()));
      out.body = F("{\"ok\":true}");
      return;
    }

    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    if (path == "/api/apps/errors") {
      const String app = formValue(query, "app").length() > 0 ? formValue(query, "app")
                                                                : pickValue(body, "app", "name");
      out.body = AppManager::errorsJson(app.c_str());
      return;
    }
    // 删掉一条应用记录（项目还在也删）。自检脚本用完就把工作区项目删了，但“有过
    // 错误”的记录会故意留着，于是表里一直挂着一条打不开的应用、还占着
    // APMGR_MAX_APPS 的一个槽。这是唯一一条不动 flash 的清理路径。
    if (put_or_delete) {
      const String name = formValue(query, "name").length() > 0
                              ? formValue(query, "name")
                              : pickValue(body, "name", "app");
      const bool stale = formValue(query, "stale") == "1" || jsonNumber(body, "stale", 0) != 0;
      if (name.length() > 0) {
        if (!AppManager::forget(name.c_str())) {
          out.code = 404;
          out.reason = "Not Found";
          out.body = F("{\"ok\":false,\"dropped\":0,\"message\":\"没有这条记录\"}");
          return;
        }
        out.body = F("{\"ok\":true,\"dropped\":1}");
        return;
      }
      if (stale) {
        out.body = String("{\"ok\":true,\"dropped\":") + String(AppManager::forgetStale()) + "}";
        return;
      }
      out.code = 400;
      out.reason = "Bad Request";
      out.body = F("{\"ok\":false,\"message\":\"用法：DELETE /api/apps?name=<应用>、DELETE /api/apps?stale=1\"}");
      return;
    }
    if (!method.equalsIgnoreCase("GET")) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/apps、GET /api/apps/errors?app=、POST /api/apps/error、DELETE /api/apps?name=|?stale=1\"}");
      return;
    }
    out.body = AppManager::appsJson();
    return;
  }

if (path == "/api/audit") {
    setJson(out, UserService::auditJson());
    return;
  }
  if (path.startsWith("/api/chat")) {
    // GET /api/chat/<lastId> returns everything newer than that id;
    // POST /api/chat appends {name,text}. Path-style keeps the query string out
    // of the parser (HttpPortal strips it).
    if (path == "/api/chat/clear") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
        return;
      }
      gChat.clear();
      setJson(out, F("{\"ok\":true}"));
      return;
    }
    if (path.startsWith("/api/chat/")) {
      const uint32_t since = static_cast<uint32_t>(path.substring(10).toInt());
      setJson(out, gChat.json(since));
      return;
    }
    if (path == "/api/chat") {
      if (!post) {
        setJson(out, gChat.json(0));
        return;
      }
      const String name = formValue(body, "name");
      const String text = formValue(body, "text");
      const uint32_t id = gChat.add(name, text);
      if (id == 0) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, F("{\"ok\":false,\"message\":\"消息不能为空，且不超过 240 字节\"}"));
        return;
      }
      String json = F("{\"ok\":true,\"id\":");
      json += String(static_cast<unsigned long>(id));
      json += '}';
      setJson(out, json);
      return;
    }
  }
  if (path.startsWith("/api/")) {
    out.code = 404;
    out.reason = "Not Found";
    setJson(out, F("{\"error\":\"not found\"}"));
    return;
  }

  if (path == "/chat" || path == "/chat/" || path == "/chat.html") {
    out.body = ChatPage::html(apIp, apSsid, stationCount());
    return;
  }

  if(path=="/" || path=="/dashboard" || path=="/index.html") {
    out.body=DesktopPage::html(UserService::role(UserService::currentUser())==AUTH_ROLE_ADMIN);
    return;
  }
  out.code=404;out.body="Not found";out.contentType="text/plain";
}
} // namespace PortalRoutes
