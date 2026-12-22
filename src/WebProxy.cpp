#include "WebProxy.h"

#include "WiFi.h"
#include "WiFiClientSecure.h"
#include <esp_heap_caps.h>

#include "Config.h"
#include "GatewayCookies.h"
#include "PortalPages.h"
#include "Prefetch.h"
#include "ProxyCache.h"
#include "sta_egress.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include <netdb.h>
#include <mutex>

// The proxy is a translator, not a tunnel. The board fetches one resource on its
// own uplink and hands it back in a shape the browser can use while it is only
// allowed to talk to www.iflytek.com:
//
//   /https://host/dir/page?q      a page, rewritten and slimmed
//   /raw/https://host/dir/page    the same page, nothing dropped
//   /text/https://host/dir/page   its text, stripped
//   /fresh/https://host/dir/x.png bypass the PSRAM cache for one request
//
// Every reference inside the page is rewritten into that same path form, and a
// <base> pointing at the page's own directory covers whatever we did not touch,
// so relative links keep working without a byte of rewriting. The scheme lives
// in the path (the ghproxy shape) instead of in a ?u= parameter: a GET form
// submits its fields as the query string, and with ?u= that overwrote the target
// URL - which is exactly why "百度一下" used to escape the hotspot.
namespace {

enum Mode { kPage = 0, kRaw = 1, kText = 2 };
const char* const kGatewayPath = "/__ifly/web";

// Which scheme the client used to reach us. Only the proxy's own pages care:
// a browser that loaded https://www.iflytek.com/web should keep its links on
// https, or the next hop is a mixed-content downgrade.
bool gSecure = false;
String gSiteHost;
std::mutex gProxyMutex;

String percentEncode(const String& absolute) {
  static const char* kHex = "0123456789ABCDEF";
  String out;
  for (size_t i = 0; i < absolute.length(); ++i) {
    const unsigned char c = static_cast<unsigned char>(absolute[i]);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += kHex[c >> 4];
      out += kHex[c & 0x0f];
    }
  }
  return out;
}

String gatewayUrl(const String& absolute) {
  return String(kGatewayPath) + "?u=" + percentEncode(absolute);
}

String jsQuote(const String& value) {
  String out("\"");
  for (size_t i = 0; i < value.length(); ++i) {
    const char c = value[i];
    if (c == '\\' || c == '"') { out += '\\'; out += c; }
    else if (c == '<') out += F("\\x3c");
    else if (c == '\n' || c == '\r') out += F("\\n");
    else out += c;
  }
  out += '"';
  return out;
}

int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

String urlDecode(const String& in, bool plusIsSpace) {
  String out;
  out.reserve(in.length());
  for (size_t i = 0; i < in.length(); ++i) {
    char c = in[i];
    if (c == '+' && plusIsSpace) c = ' ';
    else if (c == '%' && i + 2 < in.length()) {
      const int hi = hexValue(in[i + 1]);
      const int lo = hexValue(in[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out += static_cast<char>((hi << 4) | lo);
        i += 2;
        continue;
      }
    }
    out += c;
  }
  return out;
}

String gatewaySlug(const String& target) {
  // A readable generated path for a form action.  Unlike ?__gw_u=..., a GET
  // form cannot overwrite this target when the browser builds the query.
  return String(kGatewayPath) + "/" + percentEncode(target);
}

bool startsGatewayPath(const String& path) {
  return path == kGatewayPath || path == "/web/gateway" || path.startsWith("/web/gateway?") ||
         path == "/__ifly/go" || path == "/web/gateway/" || path.startsWith("/__ifly/web/");
}

String siteOrigin() {
  if (gSecure) return String("https://") + (gSiteHost.isEmpty() ? String(SITE_HOST) : gSiteHost);
  if (strlen(SITE_ORIGIN) != 0) return String(SITE_ORIGIN);
  return String("http://") + (gSiteHost.isEmpty() ? String(SITE_HOST) : gSiteHost);
}

struct Url {
  bool tls = false;
  String host;
  uint16_t port = 80;
  String path = "/";  // includes the query string, exactly as sent upstream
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

bool hasAt(const String& s, size_t pos, const char* lit) {
  for (size_t i = 0; lit[i] != '\0'; ++i) {
    if (pos + i >= s.length() || s[pos + i] != lit[i]) return false;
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

// Case-insensitive search over a raw buffer: the fetched body lives in PSRAM and
// stays a byte array until we know which slice of it is worth converting.
int findNoCase(const char* buf, size_t len, const char* needle);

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

// Path of the directory `url` sits in, used for the injected <base>.
String dirOf(const String& path) {
  String p = path;
  const int q = p.indexOf('?');
  if (q >= 0) p = p.substring(0, q);
  const int slash = p.lastIndexOf('/');
  return slash > 0 ? p.substring(0, slash + 1) : String("/");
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
  const int hash = url.path.indexOf('#');
  if (hash >= 0) url.path = url.path.substring(0, hash);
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
  if (h == ap || h == sta) return true;
  // The optional second uplink has its own address. Refuse it too, or the
  // proxy can recurse into a portal that reaches the same board through STA.
  uint32_t second = 0;
  if (staEgressReady(&second)) {
    String viaSta = IPAddress(second).toString();
    viaSta.toLowerCase();
    if (h == viaSta) return true;
  }
  return false;
}

bool isBlockedIpv4(uint32_t hostOrder) {
  const uint8_t a = static_cast<uint8_t>(hostOrder >> 24);
  const uint16_t ab = static_cast<uint16_t>(hostOrder >> 16);
  return a == 0 || a == 10 || a == 127 || a >= 224 ||
         ab == 0xA9FE || (hostOrder & 0xFFF00000u) == 0xAC100000u ||
         ab == 0xC0A8 || (hostOrder & 0xFFC00000u) == 0x64400000u ||
         (hostOrder & 0xFFFE0000u) == 0xC6120000u || ab == 0xC000;
}

bool isBlockedHost(const String& host) {
  if (isSelfHost(host)) return true;
  String h = host;
  h.trim();
  h.toLowerCase();
  if (h.isEmpty() || h.startsWith("[")) return true;

  in_addr literal{};
  if (inet_aton(h.c_str(), &literal) != 0) {
    return isBlockedIpv4(ntohl(literal.s_addr));
  }

  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* result = nullptr;
  if (getaddrinfo(h.c_str(), nullptr, &hints, &result) != 0 || result == nullptr) {
    if (result != nullptr) freeaddrinfo(result);
    return true;
  }
  bool blocked = false;
  for (addrinfo* item = result; item != nullptr; item = item->ai_next) {
    if (item->ai_family != AF_INET || item->ai_addr == nullptr) continue;
    const auto* address = reinterpret_cast<const sockaddr_in*>(item->ai_addr);
    if (isBlockedIpv4(ntohl(address->sin_addr.s_addr))) {
      blocked = true;
      break;
    }
  }
  freeaddrinfo(result);
  return blocked;
}

// Collapses ./ and ../ segments. A query stays on the last segment, which is
// fine for the shapes we rewrite (the URL is escaped anyway).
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
  if (target[0] == '?') return origin + base.path + target + fragment;
  const int q = target.indexOf('?');
  const String queryPart = q >= 0 ? target.substring(q) : String();
  String pathPart = q >= 0 ? target.substring(0, q) : target;
  if (!pathPart.startsWith("/")) {
    pathPart = dirOf(base.path) + pathPart;
  }
  return origin + normalizePath(pathPart) + queryPart + fragment;
}

// Characters that cannot appear in a request-target or would end the attribute
// in the page we are generating. '%' is left alone: the URL already carries its
// own percent-escapes and re-encoding them would double-escape.
String encodePath(const String& s) {
  static const char* kHex = "0123456789ABCDEF";
  String out;
  out.reserve(s.length() + s.length() / 8 + 8);
  for (size_t i = 0; i < s.length(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const bool bad = c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>' || c == '`' ||
                     c == '\\' || c == '^' || c == '{' || c == '|' || c == '}';
    if (!bad) {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += kHex[c >> 4];
      out += kHex[c & 0x0F];
    }
  }
  return out;
}

// "/https://host/dir/x" - the shape every reference in a proxied page carries.
String proxyLink(const String& absolute) {
  String s("/");
  s += encodePath(absolute);
  return s;
}

String proxyLink(const char* prefix, const String& absolute) {
  String s(prefix);
  s += encodePath(absolute);
  return s;
}

// --- socket helpers --------------------------------------------------------

// mbedTLS hands back a short read when a record spans packets, so every body
// read asks for exactly the bytes we already know are there. The old byte-wise
// loop dropped frames and (worse) treated a zero inside a PNG as end of stream.
bool readExact(Client& client, uint8_t* buf, size_t want, uint32_t deadline) {
  size_t got = 0;
  while (got < want) {
    if (static_cast<int32_t>(millis() - deadline) >= 0) return false;
    const int avail = client.available();
    if (avail <= 0) {
      if (!client.connected()) return false;
      delay(1);
      continue;
    }
    size_t take = want - got;
    if (static_cast<size_t>(avail) < take) take = static_cast<size_t>(avail);
    const int n = client.read(buf + got, take);
    if (n <= 0) {
      delay(1);
      continue;
    }
    got += static_cast<size_t>(n);
  }
  return true;
}

String readLine(Client& client, uint32_t deadline) {
  String line;
  line.reserve(96);
  for (;;) {
    if (static_cast<int32_t>(millis() - deadline) >= 0) break;
    if (client.available() <= 0) {
      if (!client.connected()) break;
      delay(1);
      continue;
    }
    const int c = client.read();
    if (c < 0) break;
    if (c == '\n') break;
    if (c != '\r') {
      if (line.length() < 512) line += static_cast<char>(c);
    }
  }
  return line;
}

// Bodies live in PSRAM: a 1 MB image must not fragment the heap the TLS client
// needs, and the cache wants the same bytes anyway.
//
// `capacity` tracks what was allocated; `length` what is valid.
struct Body {
  char* data = nullptr;
  size_t length = 0;
  size_t capacity = 0;

  void release() {
    if (data != nullptr) free(data);
    data = nullptr;
    length = 0;
    capacity = 0;
  }

  // Grows to hold `need` bytes in total. Returns false when the allocator says
  // no, in which case the caller reports a truncated body instead of dying.
  bool ensure(size_t need) {
    if (need <= capacity) return true;
    size_t cap = capacity == 0 ? 8192 : capacity;
    while (cap < need) cap *= 2;
    char* fresh = static_cast<char*>(
        heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (fresh == nullptr) fresh = static_cast<char*>(malloc(cap));
    if (fresh == nullptr) return false;
    if (data != nullptr) {
      if (length > 0) memcpy(fresh, data, length);
      free(data);
    }
    data = fresh;
    capacity = cap;
    return true;
  }
};

// The rewrite output. Markup is the one place where the result is bigger than
// the source (every rewritten reference grows, our bar and scripts get appended),
// so it is built in PSRAM: two live copies in internal RAM is exactly the peak
// that used to starve the TLS client.
struct Out {
  char* data = nullptr;
  size_t len = 0;
  size_t cap = 0;

  ~Out() { release(); }

  void release() {
    if (data != nullptr) free(data);
    data = nullptr;
    len = 0;
    cap = 0;
  }

  // Hands the bytes over; the caller owns them now.
  char* take() {
    char* p = data;
    data = nullptr;
    len = 0;
    cap = 0;
    return p;
  }

  bool ensure(size_t need) {
    // +1 keeps room for the NUL that append() always writes.
    const size_t want = need + 1;
    if (want <= cap) return true;
    size_t next = cap == 0 ? 8192 : cap;
    while (next < want) next *= 2;
    char* fresh = static_cast<char*>(heap_caps_malloc(next, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (fresh == nullptr) fresh = static_cast<char*>(malloc(next));
    if (fresh == nullptr) return false;
    if (data != nullptr) {
      if (len > 0) memcpy(fresh, data, len);
      free(data);
    }
    data = fresh;
    cap = next;
    return true;
  }

  bool add(const char* s, size_t n) {
    if (n == 0) return true;
    if (!ensure(len + n)) return false;
    memcpy(data + len, s, n);
    len += n;
    data[len] = '\0';
    return true;
  }

  bool insert(size_t at, const char* s, size_t n) {
    if (n == 0) return true;
    if (at > len) at = len;
    if (!ensure(len + n)) return false;
    memmove(data + at + n, data + at, len - at);
    memcpy(data + at, s, n);
    len += n;
    data[len] = '\0';
    return true;
  }

  void reserve(size_t n) { ensure(len + n); }

  size_t length() const { return len; }

  const char* c_str() const { return data != nullptr ? data : ""; }

  // Case-insensitive search, same shape as the String helper it replaces.
  int indexOfNoCase(const char* lit) const {
    if (data == nullptr || lit == nullptr) return -1;
    const size_t ln = strlen(lit);
    for (size_t i = 0; i + ln <= len; ++i) {
      bool hit = true;
      for (size_t j = 0; j < ln; ++j) {
        const char a = data[i + j];
        const char b = lit[j];
        if (lowerAscii(a) != lowerAscii(b)) {
          hit = false;
          break;
        }
      }
      if (hit) return static_cast<int>(i);
    }
    return -1;
  }

  Out& operator+=(char c) {
    add(&c, 1);
    return *this;
  }
  Out& operator+=(const char* s) {
    if (s != nullptr) add(s, strlen(s));
    return *this;
  }
  Out& operator+=(const String& s) { return *this += s.c_str(); }
  Out& operator+=(const __FlashStringHelper* s) {
    return *this += reinterpret_cast<const char*>(s);
  }
};

struct Fetched {
  int status = 0;
  String contentType;
  String location;
  String etag;
  String encoding;  // content-encoding, "identity" when absent
  String setCookies;
  String contentRange;
  String acceptRanges;
  String disposition;
  String cacheControl;
  Body body;
  bool truncated = false;
};

struct FetchInput {
  String client;
  String contentType;
  String accept;
  String authorization;
  String referer;
};

void fetchedReset(Fetched& f) {
  f.body.release();
  f.status = 0;
  f.contentType = "";
  f.location = "";
  f.etag = "";
  f.encoding = "";
  f.setCookies = "";
  f.contentRange = "";
  f.acceptRanges = "";
  f.disposition = "";
  f.cacheControl = "";
  f.truncated = false;
}

bool fetchOnce(const Url& url, const String& method, const String& body, const String& referer,
               uint32_t deadline, size_t limit, Fetched& out, String& err,
               const FetchInput* input = nullptr) {
  Client* client = nullptr;
  WiFiClient plain;
  WiFiClientSecure tls;
  const String host = hostHeader(url);
  const uint32_t connectMs = deadline - millis() > 6000 ? 6000 : deadline - millis();

  if (url.tls) {
    tls.setInsecure();  // no RTC on the board: pinning a chain would just fail
    tls.setHandshakeTimeout(10);
    if (!tls.connectPinned(url.host.c_str(), url.port, connectMs, RouteEgress::C5)) {
      err = String(F("连不上 ")) + host;
      return false;
    }
    client = &tls;
  } else {
    if (!plain.connectPinned(url.host.c_str(), url.port, connectMs, RouteEgress::C5)) {
      err = String(F("连不上 ")) + host;
      return false;
    }
    client = &plain;
  }

  String request;
  request.reserve(420 + body.length());
  // Gateway forwards form/API verbs.  Only the bounded worker buffer reaches
  // this function; streaming uploads are outside the board's memory budget.
  String verb = method;
  verb.toUpperCase();
  if (verb.isEmpty()) verb = "GET";
  const bool sendsBody = verb != "GET" && verb != "HEAD";
  request += verb;
  request += ' ';
  request += url.path;
  request += F(" HTTP/1.1\r\nHost: ");
  request += host;
  // A trace-only UA gets served bot pages by half the sites out there; this one
  // is the shape a desktop browser sends.
  request += F("\r\nUser-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
               "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36\r\n");
  if (input != nullptr && !input->accept.isEmpty()) {
    request += F("Accept: ");
    request += input->accept;
    request += F("\r\n");
  } else {
    request += F("Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,"
                 "image/webp,*/*;q=0.8\r\n");
  }
  request += F("Accept-Language: zh-CN,zh;q=0.9,en;q=0.8\r\n");
  const String effectiveReferer =
      input != nullptr && !input->referer.isEmpty() ? input->referer : referer;
  if (effectiveReferer.length() > 0) {
    request += F("Referer: ");
    request += effectiveReferer;
    request += F("\r\n");
  }
  if (input != nullptr && input->client.length() > 0) {
    const String cookie = GatewayCookies::requestHeader(input->client, url.host, url.path, url.tls);
    if (!cookie.isEmpty()) {
      request += cookie;  // already ends with CRLF
    }
  }
  if (input != nullptr && !input->authorization.isEmpty()) {
    request += F("Authorization: ");
    request += input->authorization;
    request += F("\r\n");
  }
  if (sendsBody || !body.isEmpty()) {
    String contentType = input != nullptr && !input->contentType.isEmpty()
                             ? input->contentType
                             : String("application/x-www-form-urlencoded");
    request += F("Content-Type: ");
    request += contentType;
    request += F("\r\nContent-Length: ");
    request += String(body.length());
    request += F("\r\n");
    if (sendsBody) {
      request += F("Origin: ");
      request += originOf(url);
      request += F("\r\n");
    }
  }
  // We never inflate: markup has to be readable to be rewritten, and a resource
  // we hand on untouched keeps its Content-Encoding for the browser. Asking for
  // identity is the only way to get plain text out of every origin.
  request += F("Accept-Encoding: identity\r\nConnection: close\r\n\r\n");
  if (sendsBody || !body.isEmpty()) request += body;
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
  for (;;) {
    const String line = readLine(*client, deadline);
    if (line.isEmpty()) break;
    const int colon = line.indexOf(':');
    if (colon <= 0) continue;
    String name = line.substring(0, colon);
    name.toLowerCase();
    String value = line.substring(colon + 1);
    value.trim();
    if (name == "content-type") {
      out.contentType = value;
    } else if (name == "location") {
      out.location = value;
    } else if (name == "etag") {
      out.etag = value;
    } else if (name == "content-encoding") {
      value.toLowerCase();
      if (value != "identity") out.encoding = value;
    } else if (name == "content-length") {
      declared = static_cast<size_t>(value.toInt());
    } else if (name == "transfer-encoding") {
      value.toLowerCase();
      chunked = value.indexOf("chunked") >= 0;
    } else if (name == "set-cookie") {
      if (!out.setCookies.isEmpty()) out.setCookies += '\n';
      out.setCookies += value;
    } else if (name == "content-range") {
      out.contentRange = value;
    } else if (name == "accept-ranges") {
      out.acceptRanges = value;
    } else if (name == "content-disposition") {
      out.disposition = value;
    } else if (name == "cache-control") {
      out.cacheControl = value;
    }
  }

  if (input != nullptr && input->client.length() > 0 && !out.setCookies.isEmpty()) {
    int at = 0;
    while (at < static_cast<int>(out.setCookies.length())) {
      int nl = out.setCookies.indexOf('\n', static_cast<size_t>(at));
      if (nl < 0) nl = static_cast<int>(out.setCookies.length());
      const String one = out.setCookies.substring(at, nl);
      if (!one.isEmpty()) GatewayCookies::store(input->client, url.host, url.path, url.tls, one);
      at = nl + 1;
    }
  }

  // A body that needs rewriting is capped by the markup budget, but that budget
  // is about what we *hand back*, not what we read: a big site can spend 40 KB
  // on <head> before the first result. Read the raw source up to the (larger)
  // source budget and let the rewriter - which skips an oversized head - decide.
  String type = out.contentType;
  type.toLowerCase();
  const bool isMarkup = type.isEmpty() || type.indexOf("html") >= 0 || type.indexOf("xml") >= 0 ||
                        type.indexOf("css") >= 0;
  const size_t cap = isMarkup ? WEB_PROXY_MAX_SOURCE_BYTES : limit;
  const bool bodyExpected = !(out.status == 204 || out.status == 304 || verb == "HEAD" ||
                              (out.status >= 300 && out.status < 400));

  if (bodyExpected && out.encoding.isEmpty() && !out.body.ensure(4096)) {
    err = F("PSRAM 里腾不出缓冲");
    client->stop();
    return false;
  }

  uint8_t buf[512];
  size_t chunkLeft = 0;
  size_t lastScan = 0;
  while (bodyExpected && out.body.length < cap) {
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
    const size_t room = cap - out.body.length;
    if (want > room) want = room;
    if (!chunked && declared > 0) {
      const size_t left = declared - out.body.length;
      if (left == 0) break;
      if (want > left) want = left;
    }
    if (!out.body.ensure(out.body.length + want)) {
      out.truncated = true;
      break;
    }
    if (!readExact(*client, buf, want, deadline)) {
      out.truncated = true;
      break;
    }
    memcpy(out.body.data + out.body.length, buf, want);
    out.body.length += want;
    if (chunked) {
      chunkLeft -= want;
      if (chunkLeft == 0) readLine(*client, deadline);  // CRLF that closes the chunk
    }
    // Markup: stop as soon as the body has started and we already hold a page's
    // worth of it. A search page carries 200 KB of <head> before its first
    // result; reading the rest of the document would only cost seconds.
    if (isMarkup && out.body.length >= lastScan + 16384) {
      lastScan = out.body.length;
      const int headMark = findNoCase(out.body.data, out.body.length, "</head");
      int start = headMark;
      if (start < 0) start = findNoCase(out.body.data, out.body.length, "<body");
      if (start > 0 && out.body.length >= static_cast<size_t>(start) + WEB_PROXY_MAX_TAIL) break;
    }
  }
  if (out.body.length >= cap) out.truncated = true;
  if (declared > 0 && out.body.length < declared) {
    // A zero byte in a PNG is data, not end of stream: only the length decides.
    out.truncated = true;
  }

  client->stop();
  return true;
}

// --- cache keys ------------------------------------------------------------

String cacheKey(const Url& url, int mode) {
  String key = mode == kRaw ? F("r ") : (mode == kText ? F("t ") : F("p "));
  key += hostHeader(url);
  key += url.path;
  return key;
}

void addHeader(String& extra, const char* name, const String& value) {
  extra += name;
  extra += F(": ");
  extra += value;
  extra += F("\r\n");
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
  // Already ours - a page that copied our markup must not be wrapped twice.
  return value.startsWith("/https://") || value.startsWith("/http://") ||
         value.startsWith("/raw/") || value.startsWith("/text/") || value.startsWith("/fresh/") ||
         value.startsWith("/__ifly/") || value.startsWith("/web/gateway");
}

// Only absolute references need work: relative ones resolve against the <base>
// we inject, and root-relative ones resolve against that base's host.
bool needsRewrite(const String& value) {
  if (skipRef(value)) return false;
  if (value.startsWith("//")) return true;
  if (startsWithNoCase(value, 0, "http://") || startsWithNoCase(value, 0, "https://")) return true;
  return value[0] == '/';
}

String rewriteRef(const String& raw, const Url& base, bool gatewayMode = false,
                  bool navigation = false, bool formAction = false) {
  String value = raw;
  value.trim();
  if (skipRef(value)) return raw;
  if (!gatewayMode && !needsRewrite(value)) return raw;
  String absolute = joinUrl(base, value);
  if (absolute.isEmpty()) return raw;
  if (gatewayMode && navigation) {
    // Same-origin gateway navigation. Forms use a path-shaped target so a GET
    // submission can never replace the destination with the form fields.
    return formAction ? gatewaySlug(absolute) : gatewayUrl(absolute);
  }
  // A bare "#fragment" stays on the page; a reference to the same origin keeps
  // its fragment so in-page anchors do not jump.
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
      const String url = space < 0 ? piece : piece.substring(0, space);
      const String rest = space < 0 ? String("") : piece.substring(space);
      if (out.length() > 0) out += F(", ");
      out += rewriteRef(url, base);
      out += rest;
    }
    i = comma + 1;
  }
  return out;
}

// CSS is the other half of the whitelist problem: a stylesheet comes through us,
// but the urls inside it resolve against the stylesheet's own address, which the
// browser is not allowed to reach. Rewrite url(...) and @import so backgrounds,
// sprites and fonts come back through the proxy too.
void rewriteCssInto(const String& css, const Url& base, bool* cut, Out& out) {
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
}

// Used for style="" attributes, which are small enough to keep in internal RAM.
String rewriteCss(const String& css, const Url& base, bool* cut) {
  Out out;
  rewriteCssInto(css, base, cut, out);
  return String(out.c_str(), out.length());
}

void rewriteHtml(const String& html, const Url& base, int mode, bool truncated,
                 String* resources, size_t* resourceCount, Out& out, bool gatewayMode = false);

// Same insertion the String version below performs, on the PSRAM buffer.
void injectBaseInto(Out& out, const String& href) {
  const String tag = String(F("<base href=\"")) + href + F("\">");
  const int head = out.indexOfNoCase("<head");
  if (head >= 0) {
    const char* gt = static_cast<const char*>(memchr(out.data + head, '>', out.len - head));
    if (gt != nullptr) {
      out.insert(static_cast<size_t>(gt - out.data) + 1, tag.c_str(), tag.length());
      return;
    }
  }
  const int htmlTag = out.indexOfNoCase("<html");
  if (htmlTag >= 0) {
    const char* gt = static_cast<const char*>(memchr(out.data + htmlTag, '>', out.len - htmlTag));
    if (gt != nullptr) {
      const String wrapped = String(F("<head>")) + tag + F("</head>");
      out.insert(static_cast<size_t>(gt - out.data) + 1, wrapped.c_str(), wrapped.length());
      return;
    }
  }
  out.insert(0, tag.c_str(), tag.length());
}

String barHtml(const Url& base, int mode, bool truncated, size_t cached, bool gatewayMode = false) {
  String bar;
  bar.reserve(760);
  bar += F("<div style=\"position:fixed;left:0;right:0;bottom:0;z-index:2147483647;"
           "display:flex;gap:10px;align-items:center;padding:8px 14px;"
           "font:13px/1.4 system-ui,-apple-system,'Segoe UI',sans-serif;"
           "background:rgba(11,18,32,.95);color:#dbe6f5;border-top:1px solid #22304a\">");
  if (gatewayMode) {
    bar += F("<a href=\"/__ifly/web\" style=\"color:#7cc4ff;text-decoration:none;"
             "white-space:nowrap\">&#8592; 网页访问</a>");
  } else {
    bar += F("<a href=\"/web\" style=\"color:#7cc4ff;text-decoration:none;"
             "white-space:nowrap\">&#8592; 代理首页</a>");
  }
  bar += F("<span style=\"opacity:.75;overflow:hidden;text-overflow:ellipsis;"
           "white-space:nowrap;font-family:ui-monospace,monospace\">");
  bar += PortalPages::escape(originOf(base) + base.path);
  bar += F("</span>");
  if (truncated) {
    bar += F("<span style=\"color:#ffc861;white-space:nowrap\">已截断到 ");
    bar += String(WEB_PROXY_MAX_BYTES / 1024);
    bar += F(" KB</span>");
  }
  if (cached > 0) {
    bar += F("<span style=\"color:#4dd6c1;white-space:nowrap\">");
    bar += String(cached);
    bar += F(" 个资源已缓存</span>");
  }
  if (mode != kPage) {
    bar += F("<span style=\"color:#ffc861;white-space:nowrap\">原样视图</span>");
  }
  bar += F("<span style=\"margin-left:auto;opacity:.6;white-space:nowrap\">ESP32 转发</span>"
           "</div>");
  return bar;
}

// Runs after load: rewrites links the page's own scripts insert later, and
// catches a click before the browser can leave the hotspot. The prefix form is
// the same one the server writes, so a link rewritten twice is a no-op.
const char* const kLinkFixer =
    "<script>(function(){"
    "function px(h){try{if(!h)return null;"
    "if(/^(#|javascript:|data:|mailto:|tel:|about:|blob:)/i.test(h))return null;"
    "var u=new URL(h,document.baseURI);"
    "if(u.protocol!=='http:'&&u.protocol!=='https:')return null;"
    "if(u.host===location.host)return null;"
    "return u.protocol+'//'+u.host+u.pathname+u.search;}catch(e){return null;}}"
    "function fix(a){var n=px(a.getAttribute('href'));if(n)a.setAttribute('href','/'+n);}"
    "var l=document.querySelectorAll('a[href]');"
    "for(var i=0;i<l.length;i++)fix(l[i]);"
    // <meta http-equiv=refresh content="5;url=..."> jumps out just like a link.
    "var m=document.querySelectorAll('meta[http-equiv]');"
    "for(var k=0;k<m.length;k++){var q=String(m[k].getAttribute('http-equiv')).toLowerCase();"
    "if(q!=='refresh')continue;var v=m[k].getAttribute('content')||'';"
    "var g=v.split(/url\\s*=/i);if(g.length<2)continue;"
    "var n=px(g[1].replace(/^[\\s'\"]+|[\\s'\"]+$/g,''));if(n)m[k].setAttribute('content',g[0]+'url=/'+n);}"
    "document.addEventListener('click',function(e){"
    "var a=e.target&&e.target.closest?e.target.closest('a[href]'):null;"
    "if(a)fix(a);},true);"
    "})();</script>";

// The whitelist device may only talk to www.iflytek.com, so every request the
// page makes after load has to be pulled back through the proxy as well: nodes
// the page's own scripts insert, plus fetch/XHR/beacon calls.
const char* const kResourceGuard =
    "<script>(function(){var O=location.origin;"
    "function P(h){try{if(!h)return null;"
    "if(/^(#|javascript:|data:|mailto:|tel:|about:|blob:|cid:)/i.test(h))return null;"
    "var u=new URL(h,document.baseURI);"
    "if(u.protocol!=='http:'&&u.protocol!=='https:')return null;"
    "if(u.origin===O)return null;"
    "return '/'+u.protocol+'//'+u.host+u.pathname+u.search;}catch(e){return null;}}"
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

// A GET form submits its fields as the query string, so an action that carries
// its own query (the ?u= shape) loses the target. Path-style actions do not have
// that problem, which is why they are the only shape we generate.
const char* const kFormFixer =
    "<script>(function(){"
    "function P(a){try{var u=new URL(a,document.baseURI);"
    "if(u.protocol!=='http:'&&u.protocol!=='https:')return null;"
    "if(u.host===location.host)return null;return '/'+u.href;}catch(e){return null;}}"
    "var f=document.querySelectorAll('form');"
    "for(var i=0;i<f.length;i++){var a=f[i].getAttribute('action');if(!a)continue;"
    "var n=P(a);if(n)f[i].setAttribute('action',n);}"
    "})();</script>";

// Same-origin gateway shim. Injected immediately after <base>, before any page
// script executes. Everything the browser would send to an upstream origin is
// mapped to the portal: documents stay in /__ifly/web?u=..., resources and APIs
// use the path-shaped /https://... proxy, forms use a path-shaped target, and
// fetch/XHR/beacon keep their method/body. The board replays the request with
// the server-side cookie jar.
const char* const kGatewayShim = R"GATEWAY(<script>(function(){
var GW="/__ifly/web";
function dec(s){try{return decodeURIComponent(s.replace(/\+/g," "));}catch(e){return "";}}
function gwTarget(p,s){
 try{
  if(p===GW||p==="/web/gateway"||p===GW+"/"){
   var q=s.charAt(0)==="?"?s.substring(1):"";if(!q)return null;
   var ps=q.split("&");for(var i=0;i<ps.length;i++){var j=ps[i].indexOf("=");if(j<1)continue;
    var k=dec(ps[i].substring(0,j));if(k==="u"||k==="__gw_u")return dec(ps[i].substring(j+1));}
   return null;
  }
  if(p.indexOf(GW+"/")===0)return dec(p.substring(GW.length+1));
 }catch(e){}return null;
}
function up(h){
 if(h===undefined||h===null)return null;
 try{
  h=String(h);
  if(/^(#|javascript:|data:|mailto:|tel:|about:|blob:|cid:)/i.test(h))return null;
  if(/^\/(?:(?:raw|text|fresh)\/)*(?:https?:)\/\//i.test(h))return new URL(h.substring(1));
  // Our own gateway links are root-relative on the portal. They must be
  // resolved against location, not window.__gwUp (which is the upstream
  // site): otherwise a rewritten link looks like an upstream path and gets
  // wrapped again on every MutationObserver pass, growing without bound.
  if(/^\/(?:__ifly\/(?:web|go)(?:[\/?]|$)|web\/gateway(?:[\/?]|$))/i.test(h)){
   var g=new URL(h,location.href);
   if(g.origin===location.origin){var t=gwTarget(g.pathname,g.search);if(t)return new URL(t);}
   return null;
  }
  var u;
  if(/^[a-z][a-z0-9+.-]*:/i.test(h)||h.indexOf("//")===0)u=new URL(h,window.__gwUp||location.href);
  else u=new URL(h,window.__gwUp||document.baseURI);
  if(u.origin===location.origin){
   var t=gwTarget(u.pathname,u.search);
   if(t)return new URL(t);
   var m=u.pathname.match(/^\/(?:(?:raw|text|fresh)\/)*(https?:)\/\//i);
   if(m)return new URL(u.pathname.substring(1)+(u.search||""));
   return null;
  }
  return (u.protocol==="http:"||u.protocol==="https:")?u:null;
 }catch(e){return null;}
}
function px(u){return "/"+u.protocol+"//"+u.host+u.pathname+u.search;}
function gw(u){return GW+"?u="+encodeURIComponent(u.href);}
function formUrl(u){return GW+"/"+encodeURIComponent(u.href);}
function set(el,a,n){if(el&&n&&el.getAttribute(a)!==n)el.setAttribute(a,n);}
function ownGateway(u){return /^\/(?:__ifly\/(?:web|go)(?:[\/?]|$)|web\/gateway(?:[\/?]|$))/i.test(u.pathname);}
function sameDoc(a){try{var b=new URL(window.__gwUp||location.href);a=new URL(a);
 return a.protocol===b.protocol&&a.host===b.host&&a.pathname===b.pathname&&a.search===b.search;
}catch(e){return false;}}
// Sites such as music.163.com inspect location.pathname and rewrite or route
// with location.href / location.replace. A gateway page has the portal's path,
// not the upstream path, so those navigation APIs need a small adapter. Keep
// the gateway and every same-document hash route local; send real page changes
// back through the gateway. Re-evaluate every destination, including those
// produced by this adapter, so it can never wrap a gateway URL recursively.
if(window.navigation&&window.navigation.addEventListener){
 window.navigation.addEventListener("navigate",function(e){
  try{
   if(!e.cancelable||!e.destination)return;
   var d=new URL(e.destination.url,location.href);
   if(d.protocol!=="http:"&&d.protocol!=="https:")return;
   var here=new URL(location.href);
   if(d.origin===location.origin){
    var h=d.hash||"";
    if(/^#\/?(?:__ifly\/(?:web|go)|web\/gateway)(?:[\/?]|$)/i.test(h)){e.preventDefault();return;}
    // Query/hash edits and native history routing do not reload the document.
    if(d.pathname===here.pathname&&d.search===here.search)return;
    if(ownGateway(d))return;
    // The music site's desktop fallback executes location.replace(origin+'/#/...').
    // It only wants a hash view of this already-loaded document. Do not reload
    // the portal root (or rewrap it as another upstream page): update the hash
    // on the current gateway route instead.
    if((d.pathname==="/"||d.pathname==="/index.html")&&/^#\//.test(h)){
     e.preventDefault();
     var local=here.pathname+here.search+h;
     if(local!==here.pathname+here.search+here.hash)location.replace(local);
     return;
    }
    var a=up(d.pathname+d.search+d.hash);
    if(a){
     if(sameDoc(a)){e.preventDefault();return;}
     e.preventDefault();location.href=gw(a);
    }
    return;
   }
   var a=up(d.href);
   if(a){
    if(sameDoc(a)){e.preventDefault();return;}
    e.preventDefault();location.href=gw(a);
   }
  }catch(err){}
 });
}
function fixMeta(m){
 if(!m||!m.getAttribute)return;
 var he=String(m.getAttribute("http-equiv")||"").toLowerCase();if(he!=="refresh")return;
 var v=m.getAttribute("content")||"",g=v.split(/url\s*=/i);if(g.length<2)return;
 var raw=g[1].replace(/^[\s'"]+|[\s'"]+$/g,""),u=up(raw);if(u)set(m,"content",g[0]+"url="+gw(u));
}
function fixForm(f){
 if(!f||!f.getAttribute)return;
 var v=f.getAttribute("action");
 var u=v?up(v):(window.__gwUp?new URL(window.__gwUp):null);
 if(!u)return;
 // A path-shaped target survives a GET form's query string unchanged.
 set(f,"action",formUrl(u));
}
function fixLink(a){
 if(!a||!a.getAttribute)return;
 var u=up(a.getAttribute("href"));if(!u)return;
 set(a,"href",a.hasAttribute("download")?px(u):gw(u));
}
function srcset(v){
 var out=[],p=String(v).split(",");
 for(var i=0;i<p.length;i++){
  var t=p[i].replace(/^\s+|\s+$/g,"").split(/\s+/),u=up(t[0]);
  if(u)t[0]=px(u);out.push(t.join(" "));
 }
 return out.join(", ");
}
function fixResource(e){
 if(!e||e.nodeType!==1||!e.getAttribute)return;
 var tag=e.tagName?e.tagName.toLowerCase():"";
 var attrs=["src","poster","data","data-src"];
 for(var k=0;k<attrs.length;k++){
  var a=attrs[k],v=e.getAttribute(a);if(!v)continue;var u=up(v);if(!u)continue;
  set(e,a,(tag==="iframe"||tag==="frame")&&a==="src"?gw(u):px(u));
 }
 var s=e.getAttribute("srcset");if(s){set(e,"srcset",srcset(s));}
 var ds=e.getAttribute("data-srcset");if(ds){set(e,"data-srcset",srcset(ds));}
 if(tag==="link"){var h=e.getAttribute("href");if(h){var u=up(h);if(u)set(e,"href",px(u));}}
}
function scan(r){
 if(!r||!r.querySelectorAll)return;
 var a=r.querySelectorAll("a[href],area[href]");for(var i=0;i<a.length;i++)fixLink(a[i]);
 var f=r.querySelectorAll("form");for(var i=0;i<f.length;i++)fixForm(f[i]);
 var m=r.querySelectorAll("meta[http-equiv]");for(var i=0;i<m.length;i++)fixMeta(m[i]);
 var l=r.querySelectorAll("img,script,link,iframe,frame,video,audio,source,embed,object,input");
 for(var i=0;i<l.length;i++)fixResource(l[i]);
}
function fixNode(n){
 if(!n||n.nodeType!==1)return;
 var t=n.tagName?n.tagName.toLowerCase():"";
 if(t==="a"||t==="area")fixLink(n);
 if(t==="form")fixForm(n);if(t==="meta")fixMeta(n);fixResource(n);scan(n);
}
scan(document);
if(window.MutationObserver)new MutationObserver(function(ms){
 for(var i=0;i<ms.length;i++){
  var m=ms[i];
  if(m.type==="attributes"){fixNode(m.target);continue;}
  for(var j=0;j<m.addedNodes.length;j++)fixNode(m.addedNodes[j]);
 }
}).observe(document.documentElement,{childList:true,subtree:true,attributes:true,
  attributeFilter:["href","action","src","data","poster","data-src","srcset","data-srcset","content"]});
if(window.fetch){var F=window.fetch;window.fetch=function(i,n){
 try{
  if(typeof i==="string"||(window.URL&&i instanceof URL)){var u=up(String(i));if(u)i=px(u);}
  else if(i&&i.url){var u=up(i.url);if(u)i=new Request(px(u),i);}
 }catch(e){}
 return F.call(this,i,n);
};}
if(window.XMLHttpRequest){var X=XMLHttpRequest.prototype,XO=X.open;
 X.open=function(m,u){try{var a=up(String(u));if(a)u=px(a);}catch(e){}return XO.call(this,m,u);};}
if(navigator.sendBeacon){var SB=navigator.sendBeacon;navigator.sendBeacon=function(u,d){
 var a=up(String(u));if(a){try{return SB.call(navigator,px(a),d);}catch(e){}}
 return SB.call(navigator,u,d);};}
if(window.History){["pushState","replaceState"].forEach(function(k){
 var o=history[k];if(!o)return;history[k]=function(s,t,u){
   if(u!==undefined&&u!==null){
    try{
     var v=String(u),here=new URL(location.href),n=new URL(v,here);
     if(n.origin===here.origin&&ownGateway(n))u=v;
     else if(n.origin===here.origin&&(n.pathname==="/"||n.pathname==="/index.html")&&/^#\//.test(n.hash||""))
      u=here.pathname+here.search+n.hash;
     else{var a=up(v);if(a)u=gw(a);}
    }catch(e){}
   }
  return o.call(this,s,t,u);
 };});
}
if(window.open){var WO=window.open;window.open=function(u){var a=up(String(u));if(a)u=gw(a);
 return WO.call(window,u);};}
})();</script>)GATEWAY";

// --- slimming --------------------------------------------------------------

int findNoCase(const char* buf, size_t len, const char* needle) {
  const size_t needleLen = strlen(needle);
  if (buf == nullptr || needleLen == 0 || len < needleLen) return -1;
  for (size_t i = 0; i + needleLen <= len; ++i) {
    size_t k = 0;
    while (k < needleLen && lowerAscii(buf[i + k]) == lowerAscii(needle[k])) ++k;
    if (k == needleLen) return static_cast<int>(i);
  }
  return -1;
}

const char* const kDropTags[] = {"iframe", "noscript", "video", "audio", "source", "embed",
                                 "object"};
// <link rel=...> hints only cost round trips we cannot afford here.
const char* const kDropRels[] = {"preconnect", "dns-prefetch", "preload",
                                 "prefetch",   "manifest",     "alternate",
                                 "search",     "prerender"};

bool tagIs(const String& src, size_t at, const char* name) {
  const size_t len = strlen(name);
  if (!startsWithNoCase(src, at + 1, name)) return false;
  if (at + 1 + len >= src.length()) return true;
  const char after = src[at + 1 + len];
  return isSpaceChar(after) || after == '>' || after == '/';
}

// Index of the '>' that closes the tag starting at `at`, quotes respected.
int tagEnd(const String& src, size_t at) {
  char quote = 0;
  for (size_t i = at; i < src.length(); ++i) {
    const char c = src[i];
    if (quote != 0) {
      if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') {
      quote = c;
      continue;
    }
    if (c == '>') return static_cast<int>(i);
  }
  return -1;
}

bool tagHas(const String& src, size_t from, int to, const char* attr) {
  const size_t len = strlen(attr);
  for (size_t i = from; i + len < static_cast<size_t>(to); ++i) {
    if (!startsWithNoCase(src, i, attr)) continue;
    if (i > from && !isSpaceChar(src[i - 1]) && src[i - 1] != '<') continue;
    return true;
  }
  return false;
}

// Position just past a dropped element (open tag plus its content when it has
// any). Returns `at` unchanged when the tag should stay.
size_t dropElement(const String& src, size_t at, const char* name) {
  const int open = tagEnd(src, at);
  if (open < 0) return at;
  const size_t afterOpen = static_cast<size_t>(open) + 1;
  // Void elements: the open tag is the whole element.
  if (name == nullptr) return afterOpen;
  const String closeTag = String(F("</")) + name;
  const int close = indexOfNoCase(src, afterOpen, closeTag.c_str());
  if (close < 0) return afterOpen;
  const int closeEnd = src.indexOf('>', static_cast<unsigned>(close));
  return closeEnd < 0 ? src.length() : static_cast<size_t>(closeEnd) + 1;
}

// --- rewriting driver ------------------------------------------------------

size_t skipScriptBlock(const String& src, size_t at) {
  if (!startsWithNoCase(src, at + 1, "script")) return at;
  const int close = indexOfNoCase(src, at, "</script");
  if (close < 0) return src.length();
  const int gt = src.indexOf('>', static_cast<unsigned>(close));
  return gt < 0 ? src.length() : static_cast<size_t>(gt) + 1;
}

void rememberResource(String* resources, size_t* count, const String& absolute, int mode) {
  if (count == nullptr || *count >= WEB_PROXY_PREFETCH_MAX) return;
  if (absolute.isEmpty()) return;
  if (absolute.indexOf("://") < 0) return;
  resources[*count] = absolute;
  ++(*count);
  (void)mode;
}

void rewriteHtml(const String& html, const Url& base, int mode, bool truncated,
                 String* resources, size_t* resourceCount, Out& out, bool gatewayMode) {
  const String src = stripBaseTags(html);
  const bool slim = mode == kPage;
  out.reserve(src.length() + src.length() / 3 + 1800);
  bool inTag = false;
  bool inScriptTag = false;
  bool cut = truncated;
  size_t i = 0;
  size_t images = 0;
  size_t scripts = 0;
  String currentTag;
  const size_t n = src.length();
  // A fat <head> is a bandwidth tax with no content in it: a search page spends
  // tens of KB of inlined CSS and bootstrap JS there, which used to eat the whole
  // budget before the first result. Slim mode keeps the head while it is small,
  // and replaces an oversized one with a minimal version - the <base> below still
  // resolves relative references. /raw/ always keeps the original head.
  if (slim) {
    const int headAt = indexOfNoCase(src, 0, "<head");
    const int headClose =
        headAt >= 0 ? indexOfNoCase(src, static_cast<size_t>(headAt), "</head") : -1;
    if (headAt >= 0 && headClose > headAt &&
        static_cast<size_t>(headClose - headAt) > WEB_PROXY_MAX_HEAD_KEEP) {
      const int afterClose = src.indexOf('>', static_cast<unsigned>(headClose));
      i = afterClose > 0 ? static_cast<size_t>(afterClose) + 1 : n;
      out += F("<!DOCTYPE html><head><meta charset=\"utf-8\"><meta name=\"viewport\" "
               "content=\"width=device-width,initial-scale=1\"></head>");
    } else if (headAt >= 0 && headClose < 0) {
      // The head never closed inside the bytes we read: jump to the body instead
      // of handing back a page that is 100% <head>.
      const int bodyAt = indexOfNoCase(src, 0, "<body");
      if (bodyAt > 0) {
        i = static_cast<size_t>(bodyAt);
        out += F("<!DOCTYPE html><head><meta charset=\"utf-8\"><meta name=\"viewport\" "
                 "content=\"width=device-width,initial-scale=1\"></head>");
        cut = true;
      }
    }
  }
  while (i < n) {
    // Every rewritten reference grows, and the page picks up our bar and
    // scripts, so a page that arrived at the cap can leave here well above it.
    if (out.length() >= WEB_PROXY_MAX_BYTES) {
      cut = true;
      break;
    }
    const char c = src[i];
    if (c == '<') {
      currentTag = "";
      if (i + 1 < n && ((src[i + 1] >= 'a' && src[i + 1] <= 'z') ||
                         (src[i + 1] >= 'A' && src[i + 1] <= 'Z'))) {
        size_t e = i + 1;
        while (e < n && ((src[e] >= 'a' && src[e] <= 'z') || (src[e] >= 'A' && src[e] <= 'Z') ||
                         (src[e] >= '0' && src[e] <= '9'))) {
          currentTag += static_cast<char>(lowerAscii(src[e]));
          ++e;
        }
      }
      // Slimming happens before the tag is copied: the shapes below are the ones
      // that cost the most bandwidth and add the least to a phone view.
      if (slim) {
        bool dropped = false;
        for (const char* name : kDropTags) {
          if (tagIs(src, i, name)) {
            i = dropElement(src, i, name);
            dropped = true;
            break;
          }
        }
        if (dropped) continue;
        if (tagIs(src, i, "link")) {
          const int end = tagEnd(src, i);
          if (end > 0) {
            bool skip = false;
            for (const char* rel : kDropRels) {
              if (tagHas(src, i, end, rel)) {
                skip = true;
                break;
              }
            }
            // A stylesheet stays: it is what the page looks like.
            if (skip && !tagHas(src, i, end, "stylesheet")) {
              i = static_cast<size_t>(end) + 1;
              continue;
            }
          }
        }
        if (tagIs(src, i, "img")) {
          ++images;
          if (images > WEB_PROXY_MAX_IMAGES) {
            i = dropElement(src, i, nullptr);
            continue;
          }
        }
        // Modern sites build their DOM in JS: the first few <script src> are the
        // page, the rest are trackers and widgets. Keep a handful, drop the tail.
        if (tagIs(src, i, "script")) {
          const int end = tagEnd(src, i);
          if (end > 0 && tagHas(src, i, end, "src")) {
            ++scripts;
            if (scripts > WEB_PROXY_MAX_SCRIPTS) {
              i = dropElement(src, i, "script");
              continue;
            }
          } else if (end > 0) {
            // Inline bundles are what push the real content past the byte budget:
            // a search page carries hundreds of KB of them before the first
            // result. Keep the small ones (they are usually the page's own glue).
            const int close = indexOfNoCase(src, i, "</script");
            if (close > end && static_cast<size_t>(close - end) > WEB_PROXY_MAX_INLINE) {
              i = dropElement(src, i, "script");
              continue;
            }
          }
        }
        // Same for a monster inline <style>: 20 KB of ADS is not the layout.
        if (tagIs(src, i, "style")) {
          const int end = tagEnd(src, i);
          const int close = indexOfNoCase(src, i, "</style");
          if (end > 0 && close > end &&
              static_cast<size_t>(close - end) > WEB_PROXY_MAX_INLINE_STYLE) {
            i = dropElement(src, i, "style");
            continue;
          }
        }
      }
      // <style>…</style>: rewrite the CSS in place instead of copying it whole,
      // otherwise every url() inside it points at a host the device cannot reach.
      if (startsWithNoCase(src, i, "<style") &&
          (i + 6 >= n || isSpaceChar(src[i + 6]) || src[i + 6] == '>' || src[i + 6] == '/')) {
        const int openEnd = src.indexOf('>', static_cast<unsigned>(i));
        const int close = indexOfNoCase(src, i, "</style");
        if (openEnd > 0 && close > openEnd) {
          const int closeEnd = src.indexOf('>', static_cast<unsigned>(close));
          out += src.substring(i, static_cast<unsigned>(openEnd) + 1);
          rewriteCssInto(src.substring(static_cast<unsigned>(openEnd) + 1,
                                       static_cast<unsigned>(close)),
                         base, &cut, out);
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
            // re-encoding it would triple it and eat the whole budget.
            if (isStyleAttr) {
              out += value.length() > 1200 ? value : rewriteCss(value, base, &cut);
            } else if (value.length() > 400) {
              out += value;
            } else {
              const bool formAction = startsWithNoCase(src, i, "action") ||
                                      startsWithNoCase(src, i, "formaction");
              const bool anchorHref =
                  (currentTag == "a" || currentTag == "area") && startsWithNoCase(src, i, "href");
              const bool frameSrc = (currentTag == "iframe" || currentTag == "frame") &&
                                    startsWithNoCase(src, i, "src");
              const bool navigation = gatewayMode && (formAction || anchorHref || frameSrc);
              const String rewritten = isSrcset
                                           ? rewriteSrcset(value, base)
                                           : rewriteRef(value, base, gatewayMode, navigation,
                                                        formAction);
              out += rewritten;
              // Feed the prefetcher: what the browser asks for next is exactly
              // what we just rewrote.
              if (slim || mode == kRaw) {
                const bool wantsIt = isSrcset || startsWithNoCase(src, i, "src") ||
                                     startsWithNoCase(src, i, "href");
                if (wantsIt && rewritten.length() > 1 && rewritten[0] == '/' &&
                    !rewritten.startsWith("//")) {
                  rememberResource(resources, resourceCount, rewritten.substring(1), mode);
                }
              }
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

  // The base carries the page's own directory, so relative references that we
  // never touched still resolve to the right place - through the proxy.
  injectBaseInto(out, proxyLink(originOf(base) + dirOf(base.path)));
  if (gatewayMode) {
    const int baseAt = out.indexOfNoCase("<base");
    if (baseAt >= 0) {
      const char* gt = static_cast<const char*>(memchr(out.data + baseAt, '>', out.len - baseAt));
      const String boot = String(F("<script>window.__gwUp=")) + jsQuote(originOf(base) + base.path) +
                          F(";</script>");
      if (gt != nullptr) {
        // Inject before any page script runs, so early fetch/XHR/history calls
        // are already captured. The visual bar is appended at the body end.
        const size_t at = static_cast<size_t>(gt - out.data) + 1;
        String injected = boot;
        injected += kGatewayShim;
        out.insert(at, injected.c_str(), injected.length());
      }
    }
  }
  if (out.length() > WEB_PROXY_MAX_BYTES) {
    out.len = WEB_PROXY_MAX_BYTES;
    if (out.data != nullptr) out.data[out.len] = '\0';
    cut = true;
  }
  String tail = barHtml(base, mode, cut, resourceCount != nullptr ? *resourceCount : 0,
                        gatewayMode);
  if (!gatewayMode) {
    tail += kLinkFixer;
    tail += kResourceGuard;
    tail += kFormFixer;
  }
  const int bodyEnd = out.indexOfNoCase("</body>");
  if (bodyEnd >= 0) {
    out.insert(static_cast<size_t>(bodyEnd), tail.c_str(), tail.length());
  } else {
    out += tail;
  }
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
    "color:#bcd2f5;font-size:12px;text-decoration:none;font-family:ui-monospace,monospace;"
    "word-break:break-all}"
    ".chip:hover{border-color:#2b3b5c;color:#fff}"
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
  out.raw = nullptr;
  out.rawLen = 0;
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
  String s = F("<a class=\"chip\" href=\"");
  s += gatewayUrl(String(url));
  s += F("\">");
  s += label;
  s += F("</a>");
  return s;
}

struct Busy {
  Busy() { Prefetch::setBusy(true); }
  ~Busy() { Prefetch::setBusy(false); }
};

// Follows 3xx by hand: only the first hop carries the browser's method and body,
// exactly like a browser does it.
bool fetchFollowing(Url& url, const String& method, const String& body, size_t limit,
                    String& referer, Fetched& out, String& err,
                    const FetchInput* input = nullptr) {
  for (int hops = 0;; ++hops) {
      fetchedReset(out);
      if (!fetchOnce(url, hops == 0 ? method : String("GET"), hops == 0 ? body : String(""), referer,
                   millis() + WEB_PROXY_TIMEOUT_MS, limit, out, err, input)) {
      return false;
    }
    if (out.status < 300 || out.status >= 400 || out.location.isEmpty()) return true;
    if (hops >= WEB_PROXY_MAX_REDIRECTS) {
      err = F("重定向太多");
      return false;
    }
    const String next = joinUrl(url, out.location);
    Url hop;
    if (!parseUrl(next, hop) || isBlockedHost(hop.host)) {
      err = String(F("重定向到了不能去的地方：")) + next;
      return false;
    }
    url = hop;
    referer = originOf(url) + url.path;
  }
}

// Fetches one resource straight into the cache. Used by the prefetch worker: the
// browser will ask for these in a moment, and a hit costs nothing.
void prefetchFetch(const String& absolute, int mode) {
  Url url;
  if (!parseUrl(absolute, url) || isBlockedHost(url.host)) return;
  if (WiFi.status() != WL_CONNECTED) return;
  if (ESP.getFreeHeap() < WEB_PROXY_MIN_FREE_HEAP) return;
  if (ProxyCache::usedBytes() >= WEB_PROXY_CACHE_BYTES) return;
  const String key = cacheKey(url, mode);
  {
      ProxyCache::Hit hit;
      if (ProxyCache::lookup(key, hit)) return;
  }

  Fetched fetched;
  String err;
  String referer;
  if (!fetchFollowing(url, "GET", "", WEB_PROXY_MAX_ASSET_BYTES, referer, fetched, err)) {
    fetchedReset(fetched);
    return;
  }
  if (fetched.status != 200 || fetched.body.data == nullptr || fetched.body.length == 0) {
    fetchedReset(fetched);
    return;
  }
  String type = fetched.contentType;
  type.toLowerCase();
  if (type.indexOf("html") >= 0 || type.indexOf("css") >= 0 || type.indexOf("javascript") >= 0) {
    // Markup would need rewriting before it is worth anything; the browser will
    // fetch it itself when it gets there.
    fetchedReset(fetched);
    return;
  }
  if (fetched.truncated) {
    fetchedReset(fetched);
    return;
  }
  // Keep the already-owned allocation instead of shrinking a PSRAM block with
  // realloc: store() frees it on every failure path, and the extra capacity is
  // reclaimed together with the single allocation.
  char* data = fetched.body.data;
  fetched.body.data = nullptr;
  const bool stored =
      ProxyCache::store(key, data, fetched.body.length, fetched.contentType,
                        !fetched.encoding.isEmpty());
  (void)stored;  // store() consumes and frees `data` on both success and failure.
}

bool gatewayTarget(const String& path, const String& query, String& target, String* extra = nullptr) {
  target = "";
  if (extra != nullptr) extra->clear();
  if (path == kGatewayPath || path == "/web/gateway" || path == "/web/gateway/" ||
      path == "/__ifly/go") {
    int at = 0;
    String fields;
    while (at < static_cast<int>(query.length())) {
      int amp = query.indexOf('&', static_cast<size_t>(at));
      if (amp < 0) amp = static_cast<int>(query.length());
      const String part = query.substring(at, amp);
      const int eq = part.indexOf('=');
      const String key = eq > 0 ? urlDecode(part.substring(0, eq), true) : String();
      if ((key == "u" || key == "__gw_u") && eq >= 0) {
        if (target.isEmpty()) target = urlDecode(part.substring(eq + 1), true);
      } else if (!part.isEmpty()) {
        // A GET form or a page script may append its own parameters after the
        // gateway's ?u=. They belong to the upstream query, not to the portal.
        if (!fields.isEmpty()) fields += '&';
        fields += part;
      }
      at = amp + 1;
    }
    if (extra != nullptr) *extra = fields;
  } else {
    const String prefix(String(kGatewayPath) + "/");
    if (path.startsWith(prefix)) target = urlDecode(path.substring(prefix.length()), false);
  }
  target.trim();
  if (target.isEmpty()) return false;
  if (!startsWithNoCase(target, 0, "http://") && !startsWithNoCase(target, 0, "https://")) {
    target = String("https://") + target;
  }
  return true;
}

}  // namespace

// --- public API ------------------------------------------------------------

String WebProxy::gatewayFor(const String& target) { return gatewayUrl(target); }

String WebProxy::canonical(const String& target, bool text, bool full) {
  String t = target;
  t.trim();
  if (t.isEmpty()) return String("/web");
  if (!startsWithNoCase(t, 0, "http://") && !startsWithNoCase(t, 0, "https://")) {
    // "www.baidu.com" is what people type; anything else gets https by default.
    t = String("https://") + t;
  }
  String out = text ? F("/text") : (full ? F("/raw") : F(""));
  out += proxyLink(t);
  return out;
}

bool WebProxy::matches(const String& path) {
#if !WEB_PROXY_ENABLED
  // Parked: the whole /<scheme>://... shape belongs to nobody else, but with the
  // switch off we must not eat it either - /setup's fallback should show.
  (void)path;
  return false;
#else
  // "/https://host/x", "/raw/https://host/x", ... : one leading slash, then
  // optional view prefixes, then the scheme.
  if (!hasAt(path, 0, "/")) return false;
  size_t i = 1;
  for (;;) {
    if (hasAt(path, i, "raw/")) {
      i += 4;
      continue;
    }
    if (hasAt(path, i, "text/")) {
      i += 5;
      continue;
    }
    if (hasAt(path, i, "fresh/")) {
      i += 6;
      continue;
    }
    break;
  }
  return hasAt(path, i, "http://") || hasAt(path, i, "https://");
#endif  // WEB_PROXY_ENABLED
}

void WebProxy::begin() {
#if WEB_PROXY_ENABLED
  Prefetch::begin(prefetchFetch);
#endif
}

String WebProxy::page(bool secure, const String& host) {
  std::lock_guard<std::mutex> lock(gProxyMutex);
  gSecure = secure;
  gSiteHost = host;
  const char* pre = secure ? "https" : "http";
  String html;
  html.reserve(5200);
  html += F(
      "<!doctype html><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>网页访问 · IFLYTEK TRACE</title>");
  html += kPageStyle;
  html += F(
      "<h1>网页访问</h1>"
      "<p class=\"lead\">同源网关：浏览器始终停在门户地址，页面导航、表单、动态资源和 "
      "fetch/XHR 由板子改写并转交上游。也可以直接使用路径式代理 <code>/https://example.com/</code>。</p>"
      "<p class=\"lead\">当前门户：<code>");
  html += pre;
  html += F("://");
  html += PortalPages::escape(gSiteHost.isEmpty() ? String(SITE_HOST) : gSiteHost);
  html += F("</code></p>");
  html += F(
      "<form class=\"bar\" action=\"/__ifly/web\" method=\"get\">"
      "<input type=\"text\" name=\"u\" placeholder=\"example.com 或 "
      "https://example.com/page\" autocomplete=\"off\" spellcheck=\"false\" inputmode=\"url\">"
      "<button type=\"submit\">打开网页</button>"
      "</form>"
      "<h2>试一下</h2><div class=\"chips\">");
  html += chip("example.com", "https://example.com");
  html += chip("neverssl.com（纯 HTTP）", "http://neverssl.com");
  html += chip("www.baidu.com", "https://www.baidu.com");
  html += chip("www.qq.com", "https://www.qq.com");
  html += chip("info.cern.ch（第一个网站）", "https://info.cern.ch/hypertext/WWW/TheProject.html");
  html += F("</div>"
            "<h2>地址怎么拼</h2>"
            "<ul class=\"limits\">"
            "<li><code>/https://host/路径</code> 或 <code>/http://host/路径</code>：默认视图，"
            "改写链接并瘦身（丢外链脚本、广告 iframe、视频、预加载提示，最多 ");
  html += String(WEB_PROXY_MAX_IMAGES);
  html += F(" 张图）。</li>"
            "<li><code>/raw/https://host/路径</code>：什么都不丢，只改写指向。</li>"
            "<li><code>/text/https://host/路径</code>：只要文字。</li>"
            "<li><code>/fresh/</code> 前缀跳过 PSRAM 缓存，强制回源。</li>"
            "<li>表单 action 与链接一样写成路径式，所以 GET 提交的字段不会把目标地址冲掉 —— "
            "「百度一下」现在留在域名内。</li>"
            "</ul>"
            "<h2>给只放行 www.iflytek.com 的设备</h2>"
            "<ul class=\"limits\">"
            "<li>被代理页面里的 <code>href</code>/<code>src</code>/<code>action</code>/"
            "<code>poster</code>/<code>srcset</code> 在服务端改写；<code>&lt;base&gt;</code> "
            "兜住没改写的相对地址；样式表里的 <code>url()</code>/<code>@import</code> 也改。</li>"
            "<li>页面自己的 JS 后插的节点、<code>fetch</code>/<code>XHR</code> 由注入的一小段脚本"
            "接回代理；非 GET 会被拒绝（控制台会写明）。</li>"
            "<li>抓回来的图片、样式、脚本进 PSRAM 缓存（最多 ");
  html += String(WEB_PROXY_CACHE_BYTES / (1024 * 1024));
  html += F(" MB），页面拿到后板子会先替你预取一层，所以刷新时多半是本地命中。</li>"
            "</ul>"
            "<h2>这一版做不到哪儿</h2>"
            "<ul class=\"limits\">"
            "<li>正文上限 ");
  html += String(WEB_PROXY_MAX_BYTES / 1024);
  html += F(" KB，单个资源上限 ");
  html += String(WEB_PROXY_MAX_ASSET_BYTES / 1024);
  html += F(" KB，超了会截断并在底部标出来。</li>"
            "<li>靠 JS 渲染出来的内容拿不到：板子只读服务端给的那段 HTML。搜索结果这种"
            "「先加载脚本再画列表」的页，看到的会是搜索框而不是列表。</li>"
            "<li>原站把几十上百 KB 塞在 <code>&lt;head&gt;</code> 里时（搜索页常见），"
            "瘦身模式会把它换成一行精简头，直接从正文开始，样式会糙一些。</li>"
            "<li>不保存 Cookie，登录态带不过来 —— 要登录的站点请直接用原站。</li>"
            "<li>证书不校验（板子没有实时时钟，跟 AI 那边同一个原因）。</li>"
            "<li>一次只抓一个连接：WebSocket、<code>EventSource</code>、<code>sendBeacon</code> "
            "不走代理。</li>"
            "</ul>"
            "<p style=\"margin-top:26px\"><a class=\"back\" href=\"");
  html += siteOrigin();
  html += F("/\">&#8592; 回到板载首页</a> · <a class=\"back\" href=\"");
  html += siteOrigin();
  html += F("/p\">agent 发布的页面</a></p>");
  return html;
}

void WebProxy::handle(const String& method, const String& path, const String& query,
                      const String& body, bool secure, PortalRoutes::Response& out,
                      const String& host, const String& client, const ClientInfo& info) {
  std::lock_guard<std::mutex> lock(gProxyMutex);
  gSecure = secure;
  gSiteHost = host;
  Busy busy;
  // A prefetch that is already talking to the uplink gets to finish first: its
  // handshake owns the largest free block right now, and starting a second one
  // beside it is how the board used to run out of internal RAM and reboot.
  for (uint32_t waited = 0; Prefetch::fetching() && waited < 2500; waited += 20) {
    vTaskDelay(pdMS_TO_TICKS(20));
  }

  // Strip the leading slash and the view prefixes: what is left must be an
  // absolute URL.
  size_t start = 1;
  int mode = kPage;
  bool fresh = false;
  for (;;) {
    if (hasAt(path, start, "raw/")) {
      mode = kRaw;
      start += 4;
      continue;
    }
    if (hasAt(path, start, "text/")) {
      mode = kText;
      start += 5;
      continue;
    }
    if (hasAt(path, start, "fresh/")) {
      fresh = true;
      start += 6;
      continue;
    }
    break;
  }
  String absolute = path.substring(start);
  if (query.length() > 0) {
    absolute += '?';
    absolute += query;
  }

  Url url;
  if (!parseUrl(absolute, url)) {
    errorPage(out, 400, "Bad Request", F("只接受绝对地址"),
              String(F("拿到的是 <code>")) + PortalPages::escape(path) +
                  F("</code>，需要 <code>/https://</code> 或 <code>/http://</code> 开头。"));
    return;
  }
  if (isBlockedHost(url.host)) {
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
  // Rewriting holds the source and the result at once, and every reference that
  // grows makes the result bigger than the source. Ask for the room up front:
  // the largest contiguous block matters more than the total.
  if (ESP.getFreeHeap() < WEB_PROXY_MIN_FREE_HEAP ||
      ESP.getMaxAllocHeap() < WEB_PROXY_MIN_BLOCK) {
    errorPage(out, 503, "Service Unavailable", F("板子内存不够"),
              F("这一页要的缓冲比现在还空着的堆大，等别的事情忙完再试。"));
    return;
  }

  // Signed-in users get their own namespace, and authenticated/non-GET
  // responses never enter the shared PSRAM cache. Prefetch workers have no
  // client id, so they only warm the anonymous public entries.
  const bool bypassCache = fresh || mode == kRaw || method != "GET" ||
                           !info.authorization.isEmpty();
  String key = cacheKey(url, mode);
  if (!client.isEmpty()) {
    key += F("|u:");
    key += client;
  }
  // A hit is the whole point of the PSRAM cache: no uplink, no handshake, one
  // copy out to the socket.
  if (!bypassCache) {
    ProxyCache::Hit hit;
    if (ProxyCache::lookup(key, hit)) {
      out.code = 200;
      out.reason = "OK";
      out.contentType = !hit.type.isEmpty() ? hit.type : String("application/octet-stream");
      out.ownedRaw = hit.data;
      hit.data = nullptr;
      out.raw = out.ownedRaw;
      out.rawLen = hit.len;
      if (hit.gzip) addHeader(out.extraHeader, "Content-Encoding", "gzip");
      addHeader(out.extraHeader, "X-Proxy-Host", hostHeader(url));
      addHeader(out.extraHeader, "X-Cache", "hit");
      return;
    }
  }

  String referer = originOf(url);
  Fetched fetched;
  String err;
  FetchInput input;
  input.client = client;
  input.contentType = info.contentType;
  input.accept = info.accept;
  input.authorization = info.authorization;
  input.referer = info.referer;
  if (!fetchFollowing(url, method, body, WEB_PROXY_MAX_ASSET_BYTES, referer, fetched, err,
                      &input)) {
    errorPage(out, 502, "Bad Gateway", F("没抓到这一页"),
              String(F("目标是 <code>")) + PortalPages::escape(originOf(url) + url.path) +
                  F("</code>：") + PortalPages::escape(err));
    fetchedReset(fetched);
    return;
  }
  if (fetched.status >= 400) {
    const int code = fetched.status;
    fetchedReset(fetched);
    errorPage(out, code, code == 404 ? "Not Found" : "Bad Gateway",
              String(F("上游回了 ")) + String(code),
              F("这一页拿不到。换个地址，或者用 <code>/raw/</code> 前缀再试一次。"));
    return;
  }

  addHeader(out.extraHeader, "X-Proxy-Host", hostHeader(url));

  String type = fetched.contentType;
  type.toLowerCase();
  const bool isHtml = type.indexOf("html") >= 0;
  const bool isCss = type.indexOf("css") >= 0;
  // An origin that compresses markup regardless of Accept-Encoding leaves us
  // with bytes we cannot rewrite; say so instead of rendering mojibake.
  if ((isHtml || isCss) && !fetched.encoding.isEmpty() && mode != kRaw) {
    errorPage(out, 502, "Bad Gateway", F("上游硬塞了压缩内容"),
              String(F("这一页带的是 <code>Content-Encoding: ")) +
                  PortalPages::escape(fetched.encoding) +
                  F("</code>，板子不解压。用 <code>/raw/</code> 前缀可以让它原样过去，"
                    "由浏览器自己解。"));
    fetchedReset(fetched);
    return;
  }

  if (isHtml || isCss) {
    // A search page can put a hundred KB of <head> in front of the first result.
    // Decide where the interesting part starts while the bytes are still in PSRAM,
    // so internal RAM only ever holds the slice we are going to rewrite.
    size_t skip = 0;
    if (isHtml && mode == kPage && fetched.body.data != nullptr) {
      const int headClose = findNoCase(fetched.body.data, fetched.body.length, "</head");
      const int bodyAt = findNoCase(fetched.body.data, fetched.body.length, "<body");
      if (headClose > 0 && static_cast<size_t>(headClose) <= WEB_PROXY_MAX_HEAD_KEEP) {
        skip = 0;  // small head: keep it, it carries the styling
      } else if (bodyAt > 0) {
        skip = static_cast<size_t>(bodyAt);
      } else if (headClose > 0) {
        skip = static_cast<size_t>(headClose) + 7;
      }
    }
    String text;
    if (skip > 0) {
      size_t take = fetched.body.length - skip;
      if (take > WEB_PROXY_MAX_TAIL) take = WEB_PROXY_MAX_TAIL;
      text.reserve(take + 160);
      text += F("<!DOCTYPE html><head><meta charset=\"utf-8\"><meta name=\"viewport\" "
                "content=\"width=device-width,initial-scale=1\"></head>");
      text.concat(fetched.body.data + skip, take);
    } else {
      text = String(fetched.body.data, fetched.body.length);
    }
    String resources[WEB_PROXY_PREFETCH_MAX];
    size_t resourceCount = 0;
    bool cut = fetched.truncated;
    if (isCss) {
      out.contentType = fetched.contentType.isEmpty() ? String("text/css") : fetched.contentType;
      Out cssOut;
      rewriteCssInto(text, url, &cut, cssOut);
      const size_t cssBytes = cssOut.length();
      out.ownedRaw = cssOut.take();
      out.raw = out.ownedRaw;
      out.rawLen = cssBytes;
    } else if (mode == kText) {
      out.contentType = "text/html; charset=utf-8";
      out.body = textPage(text, url, cut);
    } else {
      out.contentType = "text/html; charset=utf-8";
      // The rewritten page lives in PSRAM and is written straight from there:
      // internal RAM only holds the source copy while we walk it.
      Out page;
      rewriteHtml(text, url, mode, cut, resources, &resourceCount, page);
      const size_t bytes = page.length();
      out.ownedRaw = page.take();
      out.raw = out.ownedRaw;
      out.rawLen = bytes;
    }
    fetchedReset(fetched);
    // Warm the cache for what this page is about to ask for.
    if (resourceCount > 0) Prefetch::submit(resources, resourceCount, mode);
    return;
  }

  out.contentType = fetched.contentType.isEmpty() ? String("application/octet-stream")
                                                  : fetched.contentType;
  if (!fetched.encoding.isEmpty()) addHeader(out.extraHeader, "Content-Encoding", fetched.encoding);
  // 2026-12-08: 浏览器不再拿到可缓存的副本（no-store 由响应头那一层统一补上）。
  // 板子里的 PSRAM 缓存留着：它省的是回源，不是浏览器的事。
  const bool cacheable = !bypassCache && fetched.setCookies.isEmpty() && !fetched.truncated &&
                         fetched.body.length >= 1024 && fetched.body.length <= WEB_PROXY_CACHE_ITEM;
  bool cached = false;
  if (cacheable) {
    // Make an independent cache copy and leave the fetched allocation for this
    // response. The old store-then-lookup sequence sent a null pointer with a
    // non-zero length if that second allocation failed; now an OOM simply
    // degrades to an uncached response.
    const size_t bytes = fetched.body.length;
    char* cacheCopy = static_cast<char*>(
        heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (cacheCopy == nullptr) cacheCopy = static_cast<char*>(malloc(bytes));
    if (cacheCopy != nullptr) {
      memcpy(cacheCopy, fetched.body.data, bytes);
      // store() takes ownership of cacheCopy and frees it on every failure.
      cached = ProxyCache::store(key, cacheCopy, bytes, out.contentType,
                                 !fetched.encoding.isEmpty());
    }
  }

  // Transfer the fetched allocation straight to this response.
  out.ownedRaw = fetched.body.data;
  fetched.body.data = nullptr;
  out.raw = out.ownedRaw;
  out.rawLen = fetched.body.length;
  addHeader(out.extraHeader, "X-Cache", cached ? "stored" : "bypass");
  fetchedReset(fetched);
}

void WebProxy::handleGateway(const String& method, const String& path, const String& query,
                             const String& body, bool secure, PortalRoutes::Response& out,
                             const String& host, const String& client, const ClientInfo& info) {
  std::unique_lock<std::mutex> lock(gProxyMutex);
  gSecure = secure;
  gSiteHost = host;
  Busy busy;
  for (uint32_t waited = 0; Prefetch::fetching() && waited < 2500; waited += 20) {
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  String target;
  String extraQuery;
  if (!gatewayTarget(path, query, target, &extraQuery)) {
    lock.unlock();
    out.contentType = "text/html; charset=utf-8";
    out.body = page(secure, host);
    return;
  }
  Url url;
  if (!parseUrl(target, url)) {
    errorPage(out, 400, "Bad Request", F("网址看不懂"),
              String(F("<code>")) + PortalPages::escape(target) + F("</code> 不是 http(s) 网址。"));
    return;
  }
  // A GET form's fields arrive beside the gateway target, not inside ?u=.
  // Fold them into the upstream query. Path-shaped actions keep the target
  // separate from the appended fields; query-shaped URLs carry extra fields
  // after u, which the parser returns as extraQuery without the control pair.
  const bool getOrHead = method == "GET" || method == "HEAD";
  const bool pathForm = path.startsWith(String(kGatewayPath) + "/");
  const String& formFields = pathForm ? query : extraQuery;
  if (getOrHead && !formFields.isEmpty()) {
    url.path += url.path.indexOf('?') >= 0 ? "&" : "?";
    url.path += formFields;
  }
  if (isBlockedHost(url.host)) {
    errorPage(out, 400, "Bad Request", F("不打开板子自己"),
              String(F("<code>")) + PortalPages::escape(url.host) +
                  F("</code> 指向本机或内网地址，网关不会回环请求。"));
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    errorPage(out, 503, "Service Unavailable", F("上游还没连上"),
              F("当前 C5 上行未连接。请检查热点凭据和上行网络后再试。"));
    return;
  }
  if (ESP.getFreeHeap() < WEB_PROXY_MIN_FREE_HEAP || ESP.getMaxAllocHeap() < WEB_PROXY_MIN_BLOCK) {
    errorPage(out, 503, "Service Unavailable", F("板子内存不够"),
              F("改写这一页需要更多连续内存，等其他请求结束后再试。"));
    return;
  }

  String referer = originOf(url) + url.path;
  Fetched fetched;
  String err;
  FetchInput input;
  input.client = client;
  input.contentType = info.contentType;
  input.accept = info.accept;
  input.authorization = info.authorization;
  // Browser Referer names the portal, not the upstream document. Use the
  // target-derived referer instead of leaking the portal address upstream.
  if (!fetchFollowing(url, method, body, WEB_PROXY_MAX_ASSET_BYTES, referer, fetched, err,
                      &input)) {
    String detail = String(F("目标是 <code>")) + PortalPages::escape(originOf(url) + url.path) +
                    F("</code>：") + PortalPages::escape(err) +
                    F("。点底部「网页访问」换一个网址或稍后重试。");
    fetchedReset(fetched);
    errorPage(out, 502, "Bad Gateway", F("没抓到这一页"), detail);
    return;
  }
  if (fetched.status >= 400) {
    const int code = fetched.status;
    fetchedReset(fetched);
    errorPage(out, code, code == 404 ? "Not Found" : "Bad Gateway",
              String(F("上游回了 ")) + String(code),
              F("目标站返回了错误。返回网关后可重新输入网址。"));
    return;
  }
  addHeader(out.extraHeader, "X-Proxy-Host", hostHeader(url));
  String type = fetched.contentType;
  type.toLowerCase();
  const bool isHtml = type.indexOf("html") >= 0 || type.isEmpty();
  const bool isCss = type.indexOf("css") >= 0;
  if ((isHtml || isCss) && !fetched.encoding.isEmpty()) {
    errorPage(out, 502, "Bad Gateway", F("上游返回了压缩内容"),
              F("目标无视 Accept-Encoding: identity，板子无法改写压缩的 HTML/CSS。可尝试使用旧的路径代理或原始地址。"));
    fetchedReset(fetched);
    return;
  }
  if (isHtml || isCss) {
    // Gateway documents keep scripts, iframes and media elements: they are the
    // application. kRaw only disables slimming; the gateway shim is still added.
    const String text = fetched.body.data != nullptr
                            ? String(fetched.body.data, fetched.body.length)
                            : String();
    String resources[WEB_PROXY_PREFETCH_MAX];
    size_t resourceCount = 0;
    bool cut = fetched.truncated;
    if (isCss) {
      out.contentType = fetched.contentType.isEmpty() ? String("text/css") : fetched.contentType;
      Out cssOut;
      rewriteCssInto(text, url, &cut, cssOut);
      const size_t bytes = cssOut.length();
      out.ownedRaw = cssOut.take();
      out.raw = out.ownedRaw;
      out.rawLen = bytes;
    } else {
      out.contentType = "text/html; charset=utf-8";
      Out pageOut;
      rewriteHtml(text, url, kRaw, cut, resources, &resourceCount, pageOut, true);
      const size_t bytes = pageOut.length();
      out.ownedRaw = pageOut.take();
      out.raw = out.ownedRaw;
      out.rawLen = bytes;
    }
    fetchedReset(fetched);
    // A real gateway page loads its own scripts/images in parallel. Background
    // speculative fetches would duplicate those upstream connections and keep
    // the internal heap/TLS credits tied up for bytes the browser did not ask
    // for yet, so gateway documents deliberately do not enqueue prefetch work.
    (void)resources;
    (void)resourceCount;
    return;
  }
  out.contentType = fetched.contentType.isEmpty() ? String("application/octet-stream")
                                                  : fetched.contentType;
  if (!fetched.encoding.isEmpty()) addHeader(out.extraHeader, "Content-Encoding", fetched.encoding);
  if (!fetched.disposition.isEmpty()) addHeader(out.extraHeader, "Content-Disposition", fetched.disposition);
  if (!fetched.contentRange.isEmpty()) addHeader(out.extraHeader, "Content-Range", fetched.contentRange);
  out.ownedRaw = fetched.body.data;
  fetched.body.data = nullptr;
  out.raw = out.ownedRaw;
  out.rawLen = fetched.body.length;
  addHeader(out.extraHeader, "X-Cache", "bypass");
  fetchedReset(fetched);
}

bool WebProxy::wantsStream(const String& method, const String& path, const String& query,
                           const ClientInfo& info) {
  if (method != "GET" && method != "HEAD") return false;
  if (!info.range.isEmpty()) return true;
  String target;
  if (!gatewayTarget(path, query, target) && !matches(path)) return false;
  if (matches(path)) {
    size_t start = 1;
    for (;;) {
      if (hasAt(path, start, "raw/")) { start += 4; continue; }
      if (hasAt(path, start, "text/")) { start += 5; continue; }
      if (hasAt(path, start, "fresh/")) { start += 6; continue; }
      break;
    }
    target = path.substring(start);
    if (!query.isEmpty()) { target += '?'; target += query; }
  }
  Url u;
  if (!parseUrl(target, u)) return false;
  String p = u.path;
  const int q = p.indexOf('?');
  if (q >= 0) p = p.substring(0, q);
  p.toLowerCase();
  static const char* const kExt[] = {".mp4", ".webm", ".mov", ".m4v", ".mkv", ".mp3", ".m4a",
                                     ".aac", ".flac", ".ogg", ".opus", ".wav"};
  for (const char* ext : kExt) if (p.endsWith(ext)) return true;
  return false;
}

bool WebProxy::tryStream(const String& method, const String& path, const String& query,
                         bool secure, const String& host, const String& client,
                         const ClientInfo& info, StreamSink& sink) {
  (void)secure;
  (void)host;
  String target;
  String extraQuery;
  const bool gateway = gatewayTarget(path, query, target, &extraQuery);
  if (!gateway) {
    if (!matches(path)) return false;
    size_t start = 1;
    for (;;) {
      if (hasAt(path, start, "raw/")) { start += 4; continue; }
      if (hasAt(path, start, "text/")) { start += 5; continue; }
      if (hasAt(path, start, "fresh/")) { start += 6; continue; }
      break;
    }
    target = path.substring(start);
    if (!query.isEmpty()) { target += '?'; target += query; }
  }
  Url url;
  if (!parseUrl(target, url) || isBlockedHost(url.host)) return false;
  const bool pathForm = path.startsWith(String(kGatewayPath) + "/");
  const bool getOrHead = method == "GET" || method == "HEAD";
  const String& formFields = pathForm ? query : extraQuery;
  if (gateway && getOrHead && !formFields.isEmpty()) {
    url.path += url.path.indexOf('?') >= 0 ? "&" : "?";
    url.path += formFields;
  }
  if (!gateway && WiFi.status() != WL_CONNECTED) return false;

  for (int hops = 0; hops <= 3; ++hops) {
    WiFiClient plain;
    WiFiClientSecure tls;
    Client* c = nullptr;
    if (url.tls) {
      tls.setInsecure();
      tls.setHandshakeTimeout(10);
      if (!tls.connectPinned(url.host.c_str(), url.port, 6000, RouteEgress::C5)) return false;
      c = &tls;
    } else {
      if (!plain.connectPinned(url.host.c_str(), url.port, 6000, RouteEgress::C5)) return false;
      c = &plain;
    }
    String req;
    req.reserve(720);
    req += method;
    req += ' ';
    req += url.path;
    req += F(" HTTP/1.1\r\nHost: ");
    req += hostHeader(url);
    req += F("\r\nUser-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
             "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36\r\n");
    req += F("Accept: ");
    req += info.accept.isEmpty() ? String("*/*") : info.accept;
    req += F("\r\nAccept-Encoding: identity\r\nConnection: close\r\n");
    if (!info.range.isEmpty()) { req += F("Range: "); req += info.range; req += F("\r\n"); }
    if (!info.ifRange.isEmpty()) { req += F("If-Range: "); req += info.ifRange; req += F("\r\n"); }
    const String cookie = client.isEmpty() ? String() :
        GatewayCookies::requestHeader(client, url.host, url.path, url.tls);
    if (!cookie.isEmpty()) req += cookie;
    if (!info.authorization.isEmpty()) {
      req += F("Authorization: "); req += info.authorization; req += F("\r\n");
    }
    // Do not forward the portal Cookie header; the browser's portal session
    // stays on the board. GatewayCookies supplies only upstream cookies.
    req += F("\r\n");
    if (c->print(req) != req.length()) { c->stop(); return false; }

    uint32_t deadline = millis() + WEB_PROXY_TIMEOUT_MS;
    const String statusLine = readLine(*c, deadline);
    if (!statusLine.startsWith("HTTP/")) { c->stop(); return false; }
    const int sp = statusLine.indexOf(' ');
    if (sp <= 0) { c->stop(); return false; }
    const int sp2 = statusLine.indexOf(' ', static_cast<size_t>(sp + 1));
    const String codeText = sp2 < 0 ? statusLine.substring(sp + 1) : statusLine.substring(sp + 1, sp2);
    const int status = static_cast<int>(strtol(codeText.c_str(), nullptr, 10));
    String reason = sp2 < 0 ? String("OK") : statusLine.substring(sp2 + 1);
    reason.trim();
    if (reason.isEmpty()) reason = "OK";
    if (status == 0) { c->stop(); return false; }
    String contentType = "application/octet-stream";
    String location;
    String encoding;
    String contentRange;
    String acceptRanges;
    String disposition;
    size_t declared = 0;
    bool chunked = false;
    for (;;) {
      const String line = readLine(*c, deadline);
      if (line.isEmpty()) break;
      const int colon = line.indexOf(':');
      if (colon <= 0) continue;
      String name = line.substring(0, colon);
      name.toLowerCase();
      String value = line.substring(colon + 1);
      value.trim();
      if (name == "content-type") contentType = value;
      else if (name == "location") location = value;
      else if (name == "content-encoding") { value.toLowerCase(); if (value != "identity") encoding = value; }
      else if (name == "content-range") contentRange = value;
      else if (name == "accept-ranges") acceptRanges = value;
      else if (name == "content-disposition") disposition = value;
      else if (name == "content-length") declared = static_cast<size_t>(strtoul(value.c_str(), nullptr, 10));
      else if (name == "transfer-encoding") { value.toLowerCase(); chunked = value.indexOf("chunked") >= 0; }
      else if (name == "set-cookie" && !client.isEmpty()) {
        GatewayCookies::store(client, url.host, url.path, url.tls, value);
      }
    }
    if (status >= 300 && status < 400 && !location.isEmpty() && hops < 3) {
      const String next = joinUrl(url, location);
      Url hop;
      c->stop();
      if (!parseUrl(next, hop) || isBlockedHost(hop.host)) return false;
      url = hop;
      continue;
    }
    String typeLower = contentType;
    typeLower.toLowerCase();
    const bool exclude = typeLower.indexOf("text/") >= 0 || typeLower.indexOf("html") >= 0 ||
                         typeLower.indexOf("javascript") >= 0 || typeLower.indexOf("json") >= 0 ||
                         typeLower.indexOf("xml") >= 0;
    const bool media = status == 206 || (!exclude && (typeLower.startsWith("video/") ||
                       typeLower.startsWith("audio/") || typeLower.indexOf("octet-stream") >= 0 ||
                       typeLower.indexOf("pdf") >= 0 || typeLower.indexOf("zip") >= 0 ||
                       typeLower.indexOf("mpegurl") >= 0));
    if (!media) {
      // A configured media extension answered with an HTML/JSON error or login
      // page: let the buffered gateway rewrite/display it instead of streaming
      // opaque markup to a <video> element.
      c->stop();
      return false;
    }
    String extra;
    if (!contentRange.isEmpty()) addHeader(extra, "Content-Range", contentRange);
    if (!acceptRanges.isEmpty()) addHeader(extra, "Accept-Ranges", acceptRanges);
    else addHeader(extra, "Accept-Ranges", "bytes");
    if (!disposition.isEmpty()) addHeader(extra, "Content-Disposition", disposition);
    if (!encoding.isEmpty()) addHeader(extra, "Content-Encoding", encoding);
    if (!chunked && declared > 0) addHeader(extra, "Content-Length", String((unsigned long)declared));
    addHeader(extra, "Cache-Control", "private, max-age=0");
    if (!sink.begin(status, reason, contentType, extra)) { c->stop(); return true; }
    if (method == "HEAD") { sink.end(); c->stop(); return true; }

    uint8_t buf[3072];
    uint32_t idle = millis();
    bool ok = true;
    if (chunked) {
      for (;;) {
        const String sizeLine = readLine(*c, millis() + 15000);
        if (sizeLine.isEmpty()) break;
        String digits = sizeLine;
        const int semi = digits.indexOf(';');
        if (semi >= 0) digits = digits.substring(0, semi);
        digits.trim();
        const unsigned long chunk = strtoul(digits.c_str(), nullptr, 16);
        if (chunk == 0) break;
        size_t left = static_cast<size_t>(chunk);
        idle = millis();
        while (left > 0 && ok) {
          if (millis() - idle > 15000) { ok = false; break; }
          const int avail = c->available();
          if (avail <= 0) {
            if (!c->connected()) break;
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
          }
          size_t want = left < sizeof(buf) ? left : sizeof(buf);
          const int got = c->read(buf, want);
          if (got <= 0) { vTaskDelay(pdMS_TO_TICKS(1)); continue; }
          idle = millis();
          ok = sink.write(buf, static_cast<size_t>(got));
          left -= static_cast<size_t>(got);
        }
        if (!ok || left > 0) break;
        (void)readLine(*c, millis() + 3000);
      }
    } else if (declared > 0) {
      size_t left = declared;
      idle = millis();
      while (left > 0 && ok) {
        if (millis() - idle > 15000) break;
        const int avail = c->available();
        if (avail <= 0) {
          if (!c->connected()) break;
          vTaskDelay(pdMS_TO_TICKS(2));
          continue;
        }
        size_t want = left < sizeof(buf) ? left : sizeof(buf);
        const int got = c->read(buf, want);
        if (got <= 0) { vTaskDelay(pdMS_TO_TICKS(1)); continue; }
        idle = millis();
        ok = sink.write(buf, static_cast<size_t>(got));
        left -= static_cast<size_t>(got);
      }
    } else {
      idle = millis();
      while (ok && millis() - idle < 20000) {
        const int avail = c->available();
        if (avail <= 0) {
          if (!c->connected()) break;
          vTaskDelay(pdMS_TO_TICKS(2));
          continue;
        }
        const int got = c->read(buf, sizeof(buf));
        if (got <= 0) { vTaskDelay(pdMS_TO_TICKS(1)); continue; }
        idle = millis();
        ok = sink.write(buf, static_cast<size_t>(got));
      }
    }
    sink.end();
    c->stop();
    return true;
  }
  return false;
}
