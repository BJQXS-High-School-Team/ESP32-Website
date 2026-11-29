#include "WebProxy.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "Config.h"
#include "PortalPages.h"

// The board borrows its uplink to fetch one page at a time, then hands the
// markup back rewritten: every href/src/action points at /web/r?u=<encoded>,
// a <base> keeps the page's own idea of "current directory", and a small script
// catches anchors that the page's JS adds after load. A floating bar makes it
// obvious that you are reading through the hotspot, not from the origin.
namespace {

// Which scheme the client used to reach us. Only the proxy's own pages care:
// a browser that loaded https://www.iflytek.com/web must keep its links on
// https, or the next hop is a mixed-content downgrade.
bool gSecure = false;

String siteOrigin() { return gSecure ? String("https://" SITE_HOST) : String(SITE_ORIGIN); }

struct Url {
  bool tls = false;
  String host;
  uint16_t port = 80;
  String path = "/";
};

bool isSpaceChar(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

char lowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

// `lit` must already be lowercase.
bool startsWithNoCase(const String& s, size_t pos, const char* lit) {
  for (size_t i = 0; lit[i] != '\0'; ++i) {
    if (pos + i >= s.length()) return false;
    if (lowerAscii(s[pos + i]) != lit[i]) return false;
  }
  return true;
}

int indexOfNoCase(const String& s, size_t from, const char* lit) {
  const size_t len = strlen(lit);
  for (size_t i = from; i + len <= s.length(); ++i) {
    if (startsWithNoCase(s, i, lit)) return static_cast<int>(i);
  }
  return -1;
}

const char* schemeOf(bool tls) { return tls ? "https" : "http"; }

String hostHeader(const Url& url) {
  String h = url.host;
  const bool defaultPort = (url.tls && url.port == 443) || (!url.tls && url.port == 80);
  if (!defaultPort) {
    h += ':';
    h += String(url.port);
  }
  return h;
}

String originOf(const Url& url) {
  String o = schemeOf(url.tls);
  o += F("://");
  o += hostHeader(url);
  return o;
}

bool parseUrl(const String& in, Url& url) {
  String s = in;
  s.trim();
  if (!s.startsWith("http://") && !s.startsWith("https://")) return false;
  url.tls = s.startsWith("https://");
  const int schemeEnd = s.indexOf("://");
  const String rest = s.substring(schemeEnd + 3);
  const int slash = rest.indexOf('/');
  String authority = slash < 0 ? rest : rest.substring(0, slash);
  url.path = slash < 0 ? String("/") : rest.substring(slash);
  if (url.path.isEmpty()) url.path = "/";
  const int colon = authority.lastIndexOf(':');
  if (colon > 0 && authority.indexOf(']') < colon) {
    url.host = authority.substring(0, colon);
    url.port = static_cast<uint16_t>(authority.substring(colon + 1).toInt());
  } else {
    url.host = authority;
    url.port = url.tls ? 443 : 80;
  }
  return !url.host.isEmpty() && url.port != 0;
}

// The board must not proxy itself: it would resolve to the captive portal and
// either loop or eat the heap the DNS/relay tasks still need.
bool isSelfHost(const String& host) {
  String h = host;
  h.toLowerCase();
  if (h.isEmpty() || h == "localhost" || h == "127.0.0.1" || h == "::1" || h == "0.0.0.0") {
    return true;
  }
  if (h == SITE_HOST) return true;
  String ap = WiFi.softAPIP().toString();
  ap.toLowerCase();
  String sta = WiFi.localIP().toString();
  sta.toLowerCase();
  return h == ap || h == sta;
}

// Collapses ./ and ../ segments. A query or fragment stays on the last segment,
// which is fine for the shapes we rewrite (the URL is escaped anyway).
String normalizePath(const String& path) {
  String out;
  int i = 0;
  const int n = static_cast<int>(path.length());
  while (i < n) {
    int j = path.indexOf('/', i + 1);
    if (j < 0) j = n;
    const String seg = path.substring(i + 1, j);
    if (seg == "..") {
      const int last = out.lastIndexOf('/');
      out = last > 0 ? out.substring(0, last) : String("");
    } else if (seg.length() > 0 && seg != ".") {
      out += '/';
      out += seg;
    }
    i = j;
  }
  if (out.isEmpty()) out = "/";
  return out;
}

String joinUrl(const Url& base, const String& ref) {
  if (ref.startsWith("//")) return String(schemeOf(base.tls)) + ':' + ref;
  if (startsWithNoCase(ref, 0, "http://") || startsWithNoCase(ref, 0, "https://")) return ref;
  const String origin = originOf(base);
  const int hash = ref.indexOf('#');
  String target = hash >= 0 ? ref.substring(0, hash) : ref;
  const String fragment = hash >= 0 ? ref.substring(hash) : String();
  if (target.isEmpty()) return origin + base.path + fragment;
  const int q = target.indexOf('?');
  const String queryPart = q >= 0 ? target.substring(q) : String();
  String pathPart = q >= 0 ? target.substring(0, q) : target;
  if (!pathPart.startsWith("/")) {
    String dir = base.path;
    const int bq = dir.indexOf('?');
    if (bq >= 0) dir = dir.substring(0, bq);
    const int slash = dir.lastIndexOf('/');
    dir = slash >= 0 ? dir.substring(0, slash + 1) : String("/");
    pathPart = dir + pathPart;
  }
  return origin + normalizePath(pathPart) + queryPart + fragment;
}

String percentEncode(const String& s) {
  static const char* kHex = "0123456789ABCDEF";
  String out;
  out.reserve(s.length() + s.length() / 2 + 8);
  for (size_t i = 0; i < s.length(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                       c == '-' || c == '_' || c == '.' || c == '~';
    if (plain) {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += kHex[c >> 4];
      out += kHex[c & 0x0F];
    }
  }
  return out;
}

String proxyLink(const String& absolute) {
  String s = F("/web/r?u=");
  s += percentEncode(absolute);
  return s;
}

// --- socket helpers --------------------------------------------------------

int readByte(Client& client, uint32_t deadline) {
  for (;;) {
    if (client.available() > 0) return client.read();
    if (!client.connected()) return client.available() > 0 ? client.read() : -1;
    if (static_cast<int32_t>(millis() - deadline) >= 0) return -1;
    delay(2);
  }
}

// Bulk read: one byte at a time through mbedTLS is slow enough to corrupt the
// body when a record spans packets, so pull whole buffers instead.
size_t readSome(Client& client, uint8_t* buf, size_t want, uint32_t deadline) {
  if (want == 0) return 0;
  for (;;) {
    const int avail = client.available();
    if (avail > 0) {
      const size_t n = static_cast<size_t>(avail) < want ? static_cast<size_t>(avail) : want;
      const int got = client.read(buf, n);
      if (got <= 0) return 0;
      // mbedTLS reports the full requested length but only fills what it has and
      // leaves NULs behind. HTML never contains one, so cut at the first NUL and
      // treat a block that starts with one as the end of the body.
      for (int i = 0; i < got; ++i) {
        if (buf[i] == 0) return i == 0 ? 0 : static_cast<size_t>(i);
      }
      return static_cast<size_t>(got);
    }
    if (!client.connected()) return 0;
    if (static_cast<int32_t>(millis() - deadline) >= 0) return 0;
    delay(2);
  }
}

String readLine(Client& client, uint32_t deadline) {  String line;
  line.reserve(64);
  for (;;) {
    const int b = readByte(client, deadline);
    if (b < 0 || b == '\n') break;
    if (b != '\r') line += static_cast<char>(b);
    if (line.length() > 1024) break;
  }
  return line;
}

struct Fetched {
  int status = 0;
  String contentType;
  String location;
  String body;
  bool truncated = false;
};

bool fetchOnce(const Url& url, const String& method, const String& body, const String& referer,
               uint32_t deadline, Fetched& out, String& err) {
  WiFiClient plain;
  WiFiClientSecure tls;
  Client* client = nullptr;
  const int32_t left = static_cast<int32_t>(deadline - millis());
  const int connectMs = left > 0 ? left : 1;
  bool connected = false;
  if (url.tls) {
    // No RTC on the board, so there is no clock to check a certificate
    // against; the same reason AiClient talks to its provider this way.
    tls.setInsecure();
    tls.setHandshakeTimeout(10);
    connected = tls.connect(url.host.c_str(), url.port, connectMs) == 1;
    client = &tls;
  } else {
    connected = plain.connect(url.host.c_str(), url.port, connectMs) == 1;
    client = &plain;
  }
  if (!connected) {
    err = String(F("连不上 ")) + hostHeader(url);
    return false;
  }

  String request;
  request.reserve(400 + body.length());
  const bool isPost = method == "POST" && body.length() > 0;
  request += isPost ? F("POST ") : F("GET ");
  request += url.path;
  request += F(" HTTP/1.1\r\nHost: ");
  request += hostHeader(url);
  // A trace-only UA gets served bot pages by half the sites out there; this one
  // is the shape a desktop browser sends.
  request += F("\r\nUser-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
               "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36\r\n");
  request += F("Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,"
               "image/webp,*/*;q=0.8\r\n");
  request += F("Accept-Language: zh-CN,zh;q=0.9,en;q=0.8\r\n");
  if (referer.length() > 0) {
    request += F("Referer: ");
    request += referer;
    request += F("\r\n");
  }
  if (isPost) {
    request += F("Content-Type: application/x-www-form-urlencoded\r\nContent-Length: ");
    request += String(body.length());
    request += F("\r\n");
  }
  request += F("Accept-Encoding: identity\r\nConnection: close\r\n\r\n");
  if (isPost) request += body;
  if (client->print(request) != request.length()) {
    err = F("把请求发给上游时断了");
    client->stop();
    return false;
  }

  const String statusLine = readLine(*client, deadline);
  if (!statusLine.startsWith("HTTP/")) {
    err = F("上游回的不是 HTTP");
    client->stop();
    return false;
  }
  const int firstSpace = statusLine.indexOf(' ');
  out.status = firstSpace > 0 ? statusLine.substring(firstSpace + 1).toInt() : 0;
  if (out.status == 0) {
    err = F("上游状态行看不懂");
    client->stop();
    return false;
  }

  bool chunked = false;
  size_t declared = 0;
  String encoding;
  for (;;) {
    const String line = readLine(*client, deadline);
    if (line.isEmpty()) break;
    const int colon = line.indexOf(':');
    if (colon <= 0) continue;
    const String name = line.substring(0, colon);
    String value = line.substring(colon + 1);
    value.trim();
    if (name.equalsIgnoreCase("content-type")) {
      out.contentType = value;
    } else if (name.equalsIgnoreCase("location")) {
      out.location = value;
    } else if (name.equalsIgnoreCase("content-encoding")) {
      encoding = value;
      encoding.toLowerCase();
    } else if (name.equalsIgnoreCase("content-length")) {
      declared = static_cast<size_t>(value.toInt());
    } else if (name.equalsIgnoreCase("transfer-encoding")) {
      value.toLowerCase();
      chunked = value.indexOf("chunked") >= 0;
    }
  }

  if (encoding.length() > 0 && encoding != "identity") {
    err = String(F("上游用了 ")) + encoding + F("，这一页只能原样在浏览器里打开");
    client->stop();
    return false;
  }

  const size_t cap = WEB_PROXY_MAX_BYTES;
  out.body = "";
  out.body.reserve(4096);
  uint8_t buf[512];
  size_t chunkLeft = 0;
  while (out.body.length() < cap) {
    if (chunked && chunkLeft == 0) {
      String sizeLine = readLine(*client, deadline);
      if (sizeLine.isEmpty()) break;
      const int semi = sizeLine.indexOf(';');
      if (semi >= 0) sizeLine = sizeLine.substring(0, semi);
      sizeLine.trim();
      const long chunk = strtol(sizeLine.c_str(), nullptr, 16);
      if (chunk <= 0) break;
      chunkLeft = static_cast<size_t>(chunk);
    }
    size_t want = sizeof(buf);
    if (chunked && chunkLeft < want) want = chunkLeft;
    const size_t room = cap - out.body.length();
    if (want > room) want = room;
    if (!chunked && declared > 0) {
      const size_t left = declared - out.body.length();
      if (left == 0) break;
      if (want > left) want = left;
    }
    const size_t got = readSome(*client, buf, want, deadline);
    if (got == 0) break;
    out.body.concat(reinterpret_cast<const char*>(buf), got);
    if (chunked) {
      chunkLeft -= got;
      if (chunkLeft == 0) readLine(*client, deadline);  // CRLF that closes the chunk
    }
  }
  if (out.body.length() >= cap) out.truncated = true;
  if (declared > 0 && out.body.length() < declared) out.truncated = true;

  client->stop();
  return true;
}

// --- markup rewriting ------------------------------------------------------

// A remote <base href> would fight ours, so drop it and put our own in charge.
String stripBaseTags(const String& html) {
  String out;
  out.reserve(html.length());
  size_t i = 0;
  while (i < html.length()) {
    if (html[i] == '<' && startsWithNoCase(html, i, "<base") && i + 5 < html.length() &&
        (isSpaceChar(html[i + 5]) || html[i + 5] == '>' || html[i + 5] == '/')) {
      const int close = html.indexOf('>', static_cast<unsigned>(i));
      if (close < 0) break;
      i = static_cast<size_t>(close) + 1;
      continue;
    }
    out += html[i];
    ++i;
  }
  return out;
}

// Longest names first so "data-src" wins over "src".
const char* const kAttrNames[] = {"formaction", "xlink:href", "data-href", "data-src",
                                  "poster",     "action",     "href",      "src",
                                  "srcset",     "data"};

size_t matchAttrName(const String& s, size_t i) {
  for (const char* name : kAttrNames) {
    const size_t len = strlen(name);
    if (i + len > s.length()) continue;
    if (!startsWithNoCase(s, i, name)) continue;
    if (i + len < s.length()) {
      const char after = s[i + len];
      if (!isSpaceChar(after) && after != '=') continue;
    }
    return len;
  }
  return 0;
}

bool skipRef(const String& value) {
  if (value.isEmpty() || value[0] == '#') return true;
  static const char* const kSchemes[] = {"javascript:", "data:",   "mailto:", "tel:",
                                         "about:",      "blob:",   "file:",   "ftp:",
                                         "whatsapp:",   "sms:",    "cid:"};
  for (const char* scheme : kSchemes) {
    if (startsWithNoCase(value, 0, scheme)) return true;
  }
  // Already ours (a page that copied our markup) - do not wrap it twice.
  return value.startsWith("/web/r?u=");
}

String rewriteRef(const String& raw, const Url& base) {
  String value = raw;
  value.trim();
  if (skipRef(value)) return raw;
  const String absolute = joinUrl(base, value);
  if (absolute.isEmpty()) return raw;
  return proxyLink(absolute);
}

// "a.png 1x, b.png 2x" -> both URLs proxied, descriptors untouched.
String rewriteSrcset(const String& raw, const Url& base) {
  String out;
  out.reserve(raw.length());
  int i = 0;
  const int n = static_cast<int>(raw.length());
  while (i < n) {
    int comma = raw.indexOf(',', i);
    if (comma < 0) comma = n;
    String piece = raw.substring(i, comma);
    piece.trim();
    if (piece.length() > 0) {
      const int space = piece.indexOf(' ');
      String url = space < 0 ? piece : piece.substring(0, space);
      const String rest = space < 0 ? String("") : piece.substring(space);
      if (out.length() > 0) out += F(", ");
      out += rewriteRef(url, base);
      out += rest;
    }
    i = comma + 1;
  }
  return out;
}

// CSS is the other half of the whitelist problem: a stylesheet comes through
// us, but the urls inside it resolve against the stylesheet's own address,
// which the browser is not allowed to reach. Rewrite url(...) and @import so
// backgrounds, sprites and fonts also come back through /web/r.
String rewriteCss(const String& css, const Url& base, bool* cut) {
  String out;
  out.reserve(css.length() + css.length() / 2 + 64);
  size_t i = 0;
  const size_t n = css.length();
  while (i < n) {
    if (out.length() >= WEB_PROXY_MAX_BYTES) {
      if (cut != nullptr) *cut = true;
      break;
    }
    if (startsWithNoCase(css, i, "url(")) {
      const int close = css.indexOf(')', static_cast<unsigned>(i));
      if (close < 0) {
        out += css.substring(i);
        break;
      }
      String inner = css.substring(i + 4, static_cast<unsigned>(close));
      inner.trim();
      if (inner.length() >= 2 && (inner[0] == '"' || inner[0] == '\'') &&
          inner[inner.length() - 1] == inner[0]) {
        inner = inner.substring(1, inner.length() - 1);
      }
      out += F("url(");
      // Same budget guard as in markup: a monster value is a data blob.
      out += inner.length() > 400 ? inner : rewriteRef(inner, base);
      out += ')';
      i = static_cast<size_t>(close) + 1;
      continue;
    }
    if (startsWithNoCase(css, i, "@import")) {
      out += css.substring(i, i + 7);
      size_t j = i + 7;
      while (j < n && isSpaceChar(css[j])) {
        out += css[j];
        ++j;
      }
      // The url(...) form is handled above; this is the bare quoted one.
      if (j < n && (css[j] == '"' || css[j] == '\'')) {
        const char quote = css[j];
        const int end = css.indexOf(quote, static_cast<unsigned>(j + 1));
        if (end > 0) {
          const String ref = css.substring(j + 1, static_cast<unsigned>(end));
          out += quote;
          out += ref.length() > 400 ? ref : rewriteRef(ref, base);
          out += quote;
          i = static_cast<size_t>(end) + 1;
          continue;
        }
      }
      i = j;
      continue;
    }
    out += css[i];
    ++i;
  }
  return out;
}

String rewriteHtml(const String& html, const Url& base, bool truncated);

String injectBase(const String& html, const String& href) {
  const String tag = String(F("<base href=\"")) + href + F("\">");
  const int head = indexOfNoCase(html, 0, "<head");
  if (head >= 0) {
    const int close = html.indexOf('>', static_cast<unsigned>(head));
    if (close >= 0) {
      return html.substring(0, close + 1) + tag + html.substring(close + 1);
    }
  }
  const int htmlTag = indexOfNoCase(html, 0, "<html");
  if (htmlTag >= 0) {
    const int close = html.indexOf('>', static_cast<unsigned>(htmlTag));
    if (close >= 0) {
      return html.substring(0, close + 1) + String(F("<head>")) + tag + F("</head>") +
             html.substring(close + 1);
    }
  }
  return tag + html;
}

String barHtml(const Url& base, bool truncated) {
  String bar;
  bar.reserve(700);
  bar += F("<div style=\"position:fixed;left:0;right:0;bottom:0;z-index:2147483647;"
           "display:flex;gap:10px;align-items:center;padding:8px 14px;"
           "font:13px/1.4 system-ui,-apple-system,'Segoe UI',sans-serif;"
           "background:rgba(11,18,32,.95);color:#dbe6f5;border-top:1px solid #22304a\">"
           "<a href=\"/web\" style=\"color:#7cc4ff;text-decoration:none;"
           "white-space:nowrap\">&#8592; 代理首页</a>");
  bar += F("<span style=\"opacity:.75;overflow:hidden;text-overflow:ellipsis;"
           "white-space:nowrap;font-family:ui-monospace,monospace\">");
  bar += PortalPages::escape(originOf(base) + base.path);
  bar += F("</span>");
  if (truncated) {
    bar += F("<span style=\"color:#ffc861;white-space:nowrap\">已截断到 ");
    bar += String(WEB_PROXY_MAX_BYTES / 1024);
    bar += F(" KB</span>");
  }
  bar += F("<span style=\"margin-left:auto;opacity:.6;white-space:nowrap\">ESP32 转发</span>"
           "</div>");
  return bar;
}

// Runs after load: rewrites links the page's own scripts insert later, and
// catches a click before the browser can leave the hotspot.
const char* const kLinkFixer =
    "<script>(function(){"
    "function px(h){try{if(!h)return null;"
    "if(/^(#|javascript:|data:|mailto:|tel:|about:|blob:)/i.test(h))return null;"
    "var u=new URL(h,document.baseURI);"
    "if(u.protocol!=='http:'&&u.protocol!=='https:')return null;"
    "if(u.host===location.host&&u.pathname.indexOf('/web')===0)return null;"
    "return '/web/r?u='+encodeURIComponent(u.href);}catch(e){return null;}}"
    "function fix(a){var n=px(a.getAttribute('href'));if(n)a.setAttribute('href',n);}"
    "var l=document.querySelectorAll('a[href]');"
    "for(var i=0;i<l.length;i++)fix(l[i]);"
    // <meta http-equiv=refresh content="5;url=..."> jumps out just like a link.
    "var m=document.querySelectorAll('meta[http-equiv]');"
    "for(var k=0;k<m.length;k++){var q=String(m[k].getAttribute('http-equiv')).toLowerCase();"
    "if(q!=='refresh')continue;var v=m[k].getAttribute('content')||'';"
    "var g=v.split(/url\\s*=/i);if(g.length<2)continue;"
    "var n=px(g[1].replace(/^[\\s'\"]+|[\\s'\"]+$/g,''));if(n)m[k].setAttribute('content',g[0]+'url='+n);}"
    "document.addEventListener('click',function(e){"
    "var a=e.target&&e.target.closest?e.target.closest('a[href]'):null;"
    "if(a)fix(a);},true);"
    "})();</script>";

// The whitelist device may only talk to www.iflytek.com, so every request the
// page makes after load has to be pulled back through /web/r as well: nodes the
// page's own scripts insert, plus fetch/XHR/beacon calls. Anything that is not
// a plain GET is refused loudly instead of hanging on a blocked host.
const char* const kResourceGuard =
    "<script>(function(){var O=location.origin;"
    "function P(h){try{if(!h)return null;"
    "if(/^(#|javascript:|data:|mailto:|tel:|about:|blob:|cid:)/i.test(h))return null;"
    "var u=new URL(h,document.baseURI);"
    "if(u.protocol!=='http:'&&u.protocol!=='https:')return null;"
    "if(u.origin===O)return null;"
    "return '/web/r?u='+encodeURIComponent(u.href);}catch(e){return null;}}"
    "function A(e,a){var v=e.getAttribute&&e.getAttribute(a);if(!v)return;"
    "var n=P(v);if(n)e.setAttribute(a,n);}"
    "function S(e){if(!e||e.nodeType!==1)return;"
    "A(e,'src');A(e,'href');A(e,'data');A(e,'poster');"
    "var s=e.getAttribute&&e.getAttribute('srcset');if(!s)return;"
    "var o='',p=s.split(',');for(var i=0;i<p.length;i++){"
    "var t=p[i].replace(/^\\s+|\\s+$/g,'').split(/\\s+/);"
    "var n=P(t[0]);if(n)t[0]=n;o+=(i?', ':'')+t.join(' ');}"
    "e.setAttribute('srcset',o);}"
    "function W(r){if(!r||!r.querySelectorAll)return;"
    "var l=r.querySelectorAll('img,script,link,iframe,source,video,audio,embed,object,input');"
    "for(var i=0;i<l.length;i++)S(l[i]);}"
    "W(document);"
    "if(window.MutationObserver)new MutationObserver(function(ms){"
    "for(var i=0;i<ms.length;i++){var m=ms[i];"
    "if(m.type==='attributes'){S(m.target);continue;}"
    "for(var j=0;j<m.addedNodes.length;j++){var n=m.addedNodes[j];"
    "if(n.nodeType===1){S(n);W(n);}}}}).observe(document.documentElement,"
    "{childList:true,subtree:true,attributes:true,"
    "attributeFilter:['src','href','data','poster','srcset']});"
    "if(window.fetch){var F=window.fetch;window.fetch=function(i,n){"
    "try{var u=typeof i==='string'?i:(i&&i.url);"
    "var m=String((n&&n.method)||'GET').toUpperCase();"
    "if(u&&/^https?:/i.test(u)){if(m!=='GET'){"
    "console.warn('ESP32 代理只做 GET：',u);"
    "return Promise.reject(new Error('proxy: GET only'));}"
    "i=P(u)||i;}}catch(e){}return F.call(this,i,n);};}"
    "if(window.XMLHttpRequest){var X=XMLHttpRequest.prototype,B=X.open;"
    "X.open=function(m,u){try{if(u&&/^https?:/i.test(u)){"
    "if(String(m||'GET').toUpperCase()!=='GET')console.warn('ESP32 代理只做 GET：',u);"
    "else u=P(u)||u;}}catch(e){}return B.call(this,m,u,true);};}"
    "if(navigator.sendBeacon)navigator.sendBeacon=function(){"
    "console.warn('ESP32 代理不转发 beacon');return false;};"
    "})();</script>";

// <script> holds JS, not markup: a '<' in there is not a tag and rewriting it
// corrupts the code, so the body is copied verbatim. <style> is a different
// story - the urls inside it are real requests, so rewriteCss() handles it.
size_t skipScriptBlock(const String& src, size_t at) {
  if (!startsWithNoCase(src, at + 1, "script")) return at;
  const int close = indexOfNoCase(src, at, "</script");
  if (close < 0) return src.length();
  const int gt = src.indexOf('>', static_cast<unsigned>(close));
  return gt < 0 ? src.length() : static_cast<size_t>(gt) + 1;
}

String rewriteHtml(const String& html, const Url& base, bool truncated) {
  const String src = stripBaseTags(html);
  String out;
  out.reserve(src.length() + src.length() / 2 + 1400);
  bool inTag = false;
  bool inScriptTag = false;
  bool cut = truncated;
  size_t i = 0;
  const size_t n = src.length();
  while (i < n) {
    // Every rewritten attribute grows (percent-encoding triples most bytes), so
    // a page that arrived at the cap can leave here at twice the cap. Stop there.
    if (out.length() >= WEB_PROXY_MAX_BYTES) {
      cut = true;
      break;
    }
    const char c = src[i];
    if (c == '<') {
      // <style>…</style>: rewrite the CSS in place instead of copying it whole,
      // otherwise every url() inside it points at a host the device cannot reach.
      if (startsWithNoCase(src, i, "<style") &&
          (i + 6 >= n || isSpaceChar(src[i + 6]) || src[i + 6] == '>' || src[i + 6] == '/')) {
        const int openEnd = src.indexOf('>', static_cast<unsigned>(i));
        const int close = indexOfNoCase(src, i, "</style");
        if (openEnd > 0 && close > openEnd) {
          const int closeEnd = src.indexOf('>', static_cast<unsigned>(close));
          out += src.substring(i, static_cast<unsigned>(openEnd) + 1);
          out += rewriteCss(src.substring(static_cast<unsigned>(openEnd) + 1,
                                          static_cast<unsigned>(close)),
                            base, &cut);
          if (closeEnd < 0) {
            i = n;
          } else {
            out += src.substring(static_cast<unsigned>(close),
                                 static_cast<unsigned>(closeEnd) + 1);
            i = static_cast<size_t>(closeEnd) + 1;
          }
          inTag = false;
          continue;
        }
      }
      // <script …> keeps its own opening tag (the src still needs rewriting) but
      // the JS body is copied verbatim: a '<' inside a string literal would
      // otherwise be taken for a tag and its text rewritten into nonsense.
      const bool scriptTag =
          startsWithNoCase(src, i, "<script") &&
          (i + 7 >= n || isSpaceChar(src[i + 7]) || src[i + 7] == '>' || src[i + 7] == '/');
      inTag = true;
      inScriptTag = scriptTag;
      out += c;
      ++i;
      continue;
    }
    if (inTag && c == '>') {
      out += c;
      ++i;
      inTag = false;
      if (inScriptTag) {
        inScriptTag = false;
        const int close = indexOfNoCase(src, i, "</script");
        if (close < 0) {
          out += src.substring(i);
          i = n;
        } else {
          out += src.substring(i, static_cast<unsigned>(close));
          i = static_cast<size_t>(close);
        }
      }
      continue;
    }
    if (inTag) {
      const bool boundary = src[i - 1] == '<' || isSpaceChar(src[i - 1]);
      if (boundary) {
        // style="" carries url(...) too; it is not a URL attribute, so it needs
        // its own branch rather than an entry in kAttrNames.
        const bool isStyleAttr =
            startsWithNoCase(src, i, "style") &&
            (i + 5 >= n || isSpaceChar(src[i + 5]) || src[i + 5] == '=');
        const size_t nameLen = isStyleAttr ? 5 : matchAttrName(src, i);
        if (nameLen > 0) {
          size_t j = i + nameLen;
          while (j < n && isSpaceChar(src[j])) ++j;
          if (j < n && src[j] == '=') {
            ++j;
            while (j < n && isSpaceChar(src[j])) ++j;
            char quote = 0;
            if (j < n && (src[j] == '"' || src[j] == '\'')) {
              quote = src[j];
              ++j;
            }
            const size_t valueStart = j;
            size_t valueEnd = j;
            if (quote != 0) {
              const int found = src.indexOf(quote, static_cast<unsigned>(j));
              valueEnd = found < 0 ? n : static_cast<size_t>(found);
            } else {
              while (valueEnd < n && !isSpaceChar(src[valueEnd]) && src[valueEnd] != '>') ++valueEnd;
            }
            const String value = src.substring(valueStart, valueEnd);
            const bool isSrcset = startsWithNoCase(src, i, "srcset");
            out += src.substring(i, valueStart);
            // Anything this long is a data blob or stray markup, not a URL:
            // percent-encoding it would triple it and eat the whole budget.
            if (isStyleAttr) {
              if (value.length() > 1200) {
                out += value;
              } else {
                out += rewriteCss(value, base, &cut);
              }
            } else if (value.length() > 400) {
              out += value;
            } else {
              out += isSrcset ? rewriteSrcset(value, base) : rewriteRef(value, base);
            }
            if (quote != 0) out += quote;
            i = valueEnd + (quote != 0 ? 1 : 0);
            continue;
          }
        }
      }
    }
    out += c;
    ++i;
  }

  String page = injectBase(out, originOf(base) + base.path);
  if (page.length() > WEB_PROXY_MAX_BYTES) {
    page = page.substring(0, WEB_PROXY_MAX_BYTES);
    cut = true;
  }
  const String tail = String(barHtml(base, cut)) + kLinkFixer + kResourceGuard;
  const int bodyEnd = indexOfNoCase(page, 0, "</body>");
  if (bodyEnd >= 0) {
    page = page.substring(0, bodyEnd) + tail + page.substring(bodyEnd);
  } else {
    page += tail;
  }
  return page;
}

String stripToText(const String& html) {
  String text;
  text.reserve(html.length() / 2 + 64);
  bool inTag = false;
  size_t i = 0;
  while (i < html.length()) {
    if (!inTag && startsWithNoCase(html, i, "<script")) {
      const int close = indexOfNoCase(html, i, "</script>");
      if (close < 0) break;
      i = static_cast<size_t>(close) + 9;
      continue;
    }
    if (!inTag && startsWithNoCase(html, i, "<style")) {
      const int close = indexOfNoCase(html, i, "</style>");
      if (close < 0) break;
      i = static_cast<size_t>(close) + 8;
      continue;
    }
    const char c = html[i];
    if (c == '<') {
      inTag = true;
      ++i;
      continue;
    }
    if (c == '>') {
      inTag = false;
      text += ' ';
      ++i;
      continue;
    }
    if (!inTag) text += c;
    ++i;
  }

  String tidy;
  tidy.reserve(text.length());
  bool pendingSpace = false;
  for (size_t k = 0; k < text.length(); ++k) {
    const char c = text[k];
    if (c == ' ' || c == '\t' || c == '\r') {
      pendingSpace = true;
      continue;
    }
    if (c == '\n') {
      tidy += '\n';
      pendingSpace = false;
      continue;
    }
    if (pendingSpace && tidy.length() > 0 && tidy[tidy.length() - 1] != '\n') tidy += ' ';
    pendingSpace = false;
    tidy += c;
  }
  tidy.trim();
  return tidy;
}

// --- pages -----------------------------------------------------------------

const char* const kPageStyle =
    "<style>"
    ":root{--bg:#0b1220;--line:#1e2b45;--txt:#e8eef8;--dim:#93a6c4;--acc:#2f6bff;"
    "--acc2:#4dd6c1;--bad:#ff6b6b;--warn:#ffc861}"
    "html{background:var(--bg)}"
    "body{margin:0 auto;max-width:760px;padding:26px 18px 60px;color:var(--txt);"
    "background:var(--bg);font:15px/1.65 system-ui,-apple-system,'Segoe UI',sans-serif}"
    "h1{font-size:20px;margin:0 0 6px}"
    "p.lead{margin:0 0 22px;color:var(--dim);font-size:13px}"
    ".bar{display:flex;gap:8px;flex-wrap:wrap;align-items:center}"
    ".bar input[type=text]{flex:1 1 320px;min-width:0;padding:11px 13px;border-radius:11px;"
    "border:1px solid var(--line);background:#0d1526;color:var(--txt);font-size:14px;"
    "font-family:ui-monospace,monospace}"
    ".bar input[type=text]:focus{outline:none;border-color:var(--acc)}"
    ".bar button{padding:11px 18px;border-radius:11px;border:1px solid #2a5bd7;"
    "background:var(--acc);color:#fff;font-size:14px;cursor:pointer}"
    ".txt{display:flex;align-items:center;gap:6px;color:var(--dim);font-size:13px}"
    "h2{font-size:12px;color:var(--dim);font-weight:600;letter-spacing:.8px;margin:30px 0 10px;"
    "text-transform:uppercase}"
    ".chips{display:flex;flex-wrap:wrap;gap:8px}"
    ".chip{padding:7px 12px;border-radius:9px;border:1px solid var(--line);background:#0d1526;"
    "color:#bcd2f5;font-size:12px;text-decoration:none;font-family:ui-monospace,monospace}"
    ".chip:hover{border-color:var(--line2,#2b3b5c);color:#fff}"
    "ul.limits{margin:0;padding-left:18px;color:var(--dim);font-size:13px}"
    "ul.limits li{margin:4px 0}"
    "a.back{color:#7cc4ff;text-decoration:none;font-size:13px}"
    "pre{white-space:pre-wrap;word-break:break-word;font:13px/1.6 ui-monospace,monospace;"
    "background:#0d1526;border:1px solid var(--line);border-radius:12px;padding:14px}"
    ".err{color:var(--bad);font-weight:600}"
    "code{font-family:ui-monospace,monospace;color:#9fc7ff}"
    "</style>";

String shell(const String& title, const String& body) {
  String html;
  html.reserve(body.length() + 900);
  html += F("<!doctype html><meta charset=\"utf-8\">"
            "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
            "<title>");
  html += PortalPages::escape(title);
  html += F("</title>");
  html += kPageStyle;
  html += F("<h1>");
  html += PortalPages::escape(title);
  html += F("</h1>");
  html += body;
  html += F("<p style=\"margin-top:28px\"><a class=\"back\" href=\"");
  html += siteOrigin();
  html += F("/web\">&#8592; 回到代理首页</a></p>");
  return html;
}

void errorPage(PortalRoutes::Response& out, int code, const char* reason, const String& title,
               const String& detail) {
  out.code = code;
  out.reason = reason;
  out.contentType = "text/html; charset=utf-8";
  out.body = shell(title, String(F("<p class=\"lead\">")) + detail + F("</p>"));
}

String textPage(const String& html, const Url& base, bool truncated) {
  String body;
  body.reserve(html.length());
  body += F("<p class=\"lead\">纯文本视图 · ");
  body += PortalPages::escape(originOf(base) + base.path);
  if (truncated) {
    body += F(" · 已截断到 ");
    body += String(WEB_PROXY_MAX_BYTES / 1024);
    body += F(" KB");
  }
  body += F("</p><pre>");
  body += PortalPages::escape(stripToText(html));
  body += F("</pre>");
  return shell(F("网页代理 · 纯文本"), body);
}

String chip(const char* label, const char* url) {
  String s = F("<a class=\"chip\" href=\"/web/r?u=");
  s += percentEncode(String(url));
  s += F("\">");
  s += label;
  s += F("</a>");
  return s;
}

}  // namespace

String WebProxy::page(bool secure) {
  gSecure = secure;
  String html;
  html.reserve(4800);
  html += F(
      "<!doctype html><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>网页代理 · IFLYTEK TRACE</title>");
  html += kPageStyle;
  html += F(
      "<h1>网页代理</h1>"
      "<p class=\"lead\">板子用自己的上行去取一页，再把内容改写后交给你：链接、图片、样式表、表单都会继续走 "
      "www.iflytek.com/web/r，浏览器不会离开这个域名。</p>"
      "<form class=\"bar\" action=\"/web/r\" method=\"get\">"
      "<input type=\"text\" name=\"u\" placeholder=\"https://example.com\" "
      "autocomplete=\"off\" spellcheck=\"false\" inputmode=\"url\">"
      "<button type=\"submit\">代理打开</button>"
      "<label class=\"txt\"><input type=\"checkbox\" name=\"text\" value=\"1\">纯文本</label>"
      "</form>"
      "<h2>试一下</h2><div class=\"chips\">");
  html += chip("example.com", "https://example.com");
  html += chip("neverssl.com（纯 HTTP）", "http://neverssl.com");
  html += chip("www.baidu.com", "https://www.baidu.com");
  html += chip("www.qq.com", "https://www.qq.com");
  html += chip("info.cern.ch（第一个网站）", "https://info.cern.ch/hypertext/WWW/TheProject.html");
  html += F(
      "</div>"
      "<h2>给只放行 www.iflytek.com 的设备</h2>"
      "<ul class=\"limits\">"
      "<li>白名单设备只认 <code>www.iflytek.com</code>，所以被代理页面里的每个请求都得回到这里："
      "<code>href</code>/<code>src</code>/<code>action</code>/<code>poster</code>/<code>srcset</code>"
      " 在服务端改写，样式表里的 <code>url()</code> 与 <code>@import</code> 也改写。</li>"
      "<li>页面自己的 JS 后插的节点、以及 <code>fetch</code>/<code>XHR</code> 请求，由注入的一小段脚本"
      "接到 <code>/web/r</code>；非 GET 会被拒绝（控制台会写明）。</li>"
      "<li>点页面上的任何外链，地址栏都是 "
      "<code>www.iflytek.com/web/r?u=&lt;urlencode&gt;</code>，不会跳到外站。</li>"
      "</ul>"
      "<h2>这一版做不到哪儿</h2>"
      "<ul class=\"limits\">"
      "<li>一次一页，正文上限 48 KB，超了会截断并在底部标出来；纯文本视图更省。</li>"
      "<li>不保存 Cookie，登录态带不过来 —— 要登录的站点请直接用原站。</li>"
      "<li>证书不校验（板子没有实时时钟，跟 AI 那边同一个原因）。</li>"
      "<li>只转发表单的 POST；WebSocket、<code>EventSource</code>、<code>sendBeacon</code> 不走代理。</li>"
      "<li>上游已经 gzip 的响应会被拒绝，那种页面只能原样在浏览器打开。</li>"
      "</ul>"
      "<p style=\"margin-top:26px\"><a class=\"back\" href=\"");
  html += siteOrigin();
  html += F("/\">&#8592; 回到板载首页</a> · <a class=\"back\" href=\"");
  html += siteOrigin();
  html += F("/p\">agent 发布的页面</a></p>");
  return html;
}

void WebProxy::handle(const String& method, const String& target, bool textMode,
                      const String& body, bool secure, PortalRoutes::Response& out) {
  gSecure = secure;

  if (target.isEmpty()) {
    errorPage(out, 400, "Bad Request", F("没有给网址"),
              F("用法：<code>/web/r?u=&lt;urlencode 后的网址&gt;</code>，例如 "
                "<code>/web/r?u=https%3A%2F%2Fexample.com</code>。也可以直接在 "
                "<a class=\"back\" href=\"/web\">代理首页</a> 里输入。"));
    return;
  }

  if (target.length() > 512) {
    errorPage(out, 414, "URI Too Long", F("网址太长"),
              F("这一版把整个网址塞进 <code>?u=</code>，超过 512 字符就塞不进请求行里了。"));
    return;
  }

  Url url;
  if (!parseUrl(target, url)) {
    errorPage(out, 400, "Bad Request", F("只接受绝对地址"),
              String(F("拿到的是 <code>")) + PortalPages::escape(target) +
                  F("</code>，需要 <code>http://</code> 或 <code>https://</code> 开头。"));
    return;
  }
  if (isSelfHost(url.host)) {
    errorPage(out, 400, "Bad Request", F("不代理板子自己"),
              String(F("<code>")) + PortalPages::escape(url.host) +
                  F("</code> 就是这块板子，绕回去只会打转。"));
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    String detail = F("板子现在没有外网。先去 <a class=\"back\" href=\"");
    detail += siteOrigin();
    detail += F("/setup\">/setup</a> 连一个能上网的 WiFi，再回来。");
    errorPage(out, 503, "Service Unavailable", F("上游还没连上"), detail);
    return;
  }
  if (ESP.getFreeHeap() < WEB_PROXY_MIN_FREE_HEAP) {
    errorPage(out, 503, "Service Unavailable", F("板子内存不够"),
              F("这一页要的缓冲比现在还空着的堆大，等别的事情忙完再试。"));
    return;
  }

  const uint32_t deadline = millis() + WEB_PROXY_TIMEOUT_MS;
  Fetched page;
  String err;
  int hops = 0;
  String referer;
  for (;;) {
    page = Fetched();
    // Only the first hop carries the browser's method and body; a 3xx is always
    // followed with a plain GET, the way browsers do it.
    if (!fetchOnce(url, hops == 0 ? method : String("GET"),
                   hops == 0 ? body : String(""), referer, deadline, page, err)) {
      errorPage(out, 502, "Bad Gateway", F("没抓到这一页"),
                String(F("目标是 <code>")) + PortalPages::escape(originOf(url) + url.path) +
                    F("</code>：") + PortalPages::escape(err));
      return;
    }
    if (page.status >= 300 && page.status < 400 && page.location.length() > 0) {
      if (++hops > WEB_PROXY_MAX_REDIRECTS) {
        errorPage(out, 502, "Bad Gateway", F("重定向太多"),
                  F("跟着 3xx 走了三轮还没落地，可能是循环。"));
        return;
      }
      const String next = joinUrl(url, page.location);
      Url hop;
      if (!parseUrl(next, hop) || isSelfHost(hop.host)) {
        errorPage(out, 502, "Bad Gateway", F("重定向到了不能去的地方"),
                  String(F("上游想跳到 <code>")) + PortalPages::escape(next) + F("</code>。"));
        return;
      }
      url = hop;
      referer = originOf(url) + url.path;
      continue;
    }
    break;
  }

  if (page.status >= 400) {
    errorPage(out, page.status, page.status == 404 ? "Not Found" : "Bad Gateway",
              String(F("上游回了 ")) + String(page.status),
              String(F("<code>")) + PortalPages::escape(originOf(url) + url.path) +
                  F("</code> 这一页拿不到。"));
    return;
  }

  out.extraHeader += String(F("X-Proxy-Host: ")) + hostHeader(url) + F("\r\n");

  String type = page.contentType;
  type.toLowerCase();
  const bool isHtml = type.isEmpty() || type.indexOf("html") >= 0 || type.indexOf("xml") >= 0;
  if (!isHtml) {
    out.contentType = page.contentType.isEmpty() ? String("application/octet-stream")
                                                 : page.contentType;
    // A stylesheet is markup for the renderer: its url()/@import would send the
    // browser straight to a host the whitelist blocks.
    out.body = type.indexOf("css") >= 0 ? rewriteCss(page.body, url, nullptr) : page.body;
    return;
  }
  out.contentType = "text/html; charset=utf-8";
  out.body = textMode ? textPage(page.body, url, page.truncated)
                      : rewriteHtml(page.body, url, page.truncated);
}
