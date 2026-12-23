#pragma once
#include "NativeText.h"

// HTTP targets and redirect policy shared by buffered and streaming requests.
namespace GatewayUrl {
struct Url {
  bool tls = false;
  String host;
  String address;  // Validated IPv4 for this hop only, never used for Host or SNI.
  uint16_t port = 80;
  String path = "/";  // includes the query string, exactly as sent upstream
};

inline bool isSpaceChar(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

inline char lowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

// `lit` must already be lowercase.
inline bool startsWithNoCase(const String& s, size_t pos, const char* lit) {
  for (size_t i = 0; lit[i] != '\0'; ++i) {
    if (pos + i >= s.length()) return false;
    if (lowerAscii(s[pos + i]) != lit[i]) return false;
  }
  return true;
}

inline const char* schemeOf(bool tls) { return tls ? "https" : "http"; }

inline String hostHeader(const Url& url) {
  String h = url.host;
  const bool defaultPort = (url.tls && url.port == 443) || (!url.tls && url.port == 80);
  if (!defaultPort) {
    h += ':';
    h += String(url.port);
  }
  return h;
}

inline String originOf(const Url& url) {
  String o = schemeOf(url.tls);
  o += F("://");
  o += hostHeader(url);
  return o;
}

// Path of the directory `url` sits in, used for the injected <base>.
inline String dirOf(const String& path) {
  String p = path;
  const int q = p.indexOf('?');
  if (q >= 0) p = p.substring(0, q);
  const int slash = p.lastIndexOf('/');
  return slash > 0 ? p.substring(0, slash + 1) : String("/");
}

inline bool safeField(const String& s) {
  for (size_t i=0; i<s.length(); ++i)
    if (static_cast<unsigned char>(s[i]) < 32 || s[i] == 127) return false;
  return true;
}

inline bool parseUrl(const String& input, Url& url) {
  if (!safeField(input)) return false;
  String s=input;
  s.trim();
  const bool tls=startsWithNoCase(s,0,"https://");
  if (!tls && !startsWithNoCase(s,0,"http://")) return false;
  const size_t start=tls ? 8 : 7;
  size_t end=start;
  while (end<s.length() && s[end]!='/' && s[end]!='?' && s[end]!='#') ++end;
  String host=s.substring(start,end);
  unsigned port=tls ? 443 : 80;
  const int colon=host.indexOf(':');
  if (colon>=0) {
    port=0;
    for (size_t i=colon+1; i<host.length(); ++i) {
      if (host[i]<'0' || host[i]>'9') return false;
      port=port*10+host[i]-'0';
      if (port>65535) return false;
    }
    if (!port) return false;
    host.remove(colon);
  }
  host.toLowerCase();
  if (host.endsWith(".")) host.remove(host.length()-1);
  if (host.isEmpty() || host.length()>253 || host.endsWith(".")) return false;
  size_t label=0;
  for (size_t i=0; i<host.length(); ++i) {
    const char c=host[i];
    if (c=='.') {
      if (!label) return false;
      label=0;
    } else if (++label>63 || !((c>='a'&&c<='z') || (c>='0'&&c<='9') || c=='-' || c=='_')) {
      return false;  // No userinfo, IPv6, backslashes or escaped authority.
    }
  }
  String path=s.substring(end);
  const int hash=path.indexOf('#');
  if (hash>=0) path.remove(hash);
  if (!path.startsWith("/")) path=String("/")+path;
  if (path.indexOf('\\')>=0) return false;
  path.replace(" ","%20");
  url={};
  url.tls=tls;
  url.host=host;
  url.port=static_cast<uint16_t>(port);
  url.path=path;
  return true;
}

// Keep empty segments and the directory slash, including after a final dot segment.
inline String normalizePath(const String& path) {
  String out;
  size_t i=1;
  while (i<=path.length()) {
    const int slash=path.indexOf('/',i);
    const size_t end=slash<0 ? path.length() : static_cast<size_t>(slash);
    const String part=path.substring(i,end);
    if (part==".." || part==".") {
      if (part=="..") {
        const int last=out.lastIndexOf('/');
        if (last>=0) out.remove(last);
      }
      if (slash<0) out+='/';
    } else {
      out+='/';
      out+=part;
    }
    if (slash<0) break;
    i=end+1;
  }
  return out.isEmpty()?String("/"):out;
}

inline String joinUrl(const Url& base, const String& ref) {
  if (ref.startsWith("//")) return String(schemeOf(base.tls))+':'+ref;
  if (startsWithNoCase(ref,0,"http://") || startsWithNoCase(ref,0,"https://")) return ref;
  const String origin=originOf(base);
  if (ref.isEmpty() || ref[0]=='#') return origin+base.path+ref;
  if (ref[0]=='?') {
    const int q=base.path.indexOf('?');
    return origin+(q<0 ? base.path : base.path.substring(0,q))+ref;
  }
  size_t end=0;
  while (end<ref.length() && ref[end]!='?' && ref[end]!='#') {
    if (ref[end]==':' && ref.substring(0,end).indexOf('/')<0) return String();
    ++end;
  }
  String path=ref.substring(0,end);
  if (!path.startsWith("/")) path=dirOf(base.path)+path;
  return origin+normalizePath(path)+ref.substring(end);
}

// Parse attributes of the first base element without treating data-href or a
// quoted "href" inside another attribute as a document base.
inline bool applyBase(const String& tag, Url& base) {
  size_t i = 5;
  while (i < tag.length()) {
    while (i < tag.length() && isSpaceChar(tag[i])) ++i;
    const size_t name = i;
    while (i < tag.length() && !isSpaceChar(tag[i]) && tag[i]!='=' && tag[i]!='>') ++i;
    if (i == name) break;
    const bool href = i-name == 4 && startsWithNoCase(tag, name, "href");
    while (i < tag.length() && isSpaceChar(tag[i])) ++i;
    if (i >= tag.length()) break;
    if (tag[i]!='=') continue;
    ++i;
    while (i < tag.length() && isSpaceChar(tag[i])) ++i;
    if (i >= tag.length()) break;
    const char quote = tag[i]=='"' || tag[i]=='\'' ? tag[i++] : 0;
    const size_t start = i;
    while (i < tag.length() && (quote ? tag[i]!=quote : !isSpaceChar(tag[i]) && tag[i]!='>')) ++i;
    if (href) {
      String value=tag.substring(start,i);
      value.trim();
      value.replace("&amp;","&");
      return parseUrl(joinUrl(base,value),base);
    }
    if (quote && i < tag.length()) ++i;
  }
  return false;
}

inline bool playlist(const Url& url, const String& lowerType) {
  if (lowerType.indexOf("mpegurl") >= 0) return true;
  const int q=url.path.indexOf('?');
  String path=q<0 ? url.path : url.path.substring(0,q);
  path.toLowerCase();
  return path.endsWith(".m3u8");
}

// Resolve variant lists, segments, initialization files and alternate tracks.
// Unrecognized directives and non-HTTP schemes remain untouched.
template<class Link>
inline bool rewritePlaylist(const String& text, const Url& base, size_t cap, Link link, String& out) {
  if (!text.startsWith("#EXTM3U")) return false;
  out.clear();
  for (size_t i=0; i<text.length();) {
    const int nl=text.indexOf('\n',i);
    const size_t end=nl<0 ? text.length() : size_t(nl);
    String line=text.substring(i,end);
    line.trim();
    size_t first=0, last=line.length();
    if (line.startsWith("#")) {
      const int uri=line.indexOf("URI=\"");
      first=last;
      if (line.startsWith("#EXT") && uri>=0) {
        first=size_t(uri)+5;
        const int quote=line.indexOf('"',first);
        if (quote<0) return false;
        last=size_t(quote);
      }
    }
    if (first<last) {
      const String ref=line.substring(first,last);
      const String absolute=joinUrl(base,ref);
      if (!absolute.isEmpty() && !ref.startsWith("/https://") && !ref.startsWith("/http://"))
        line=line.substring(0,first)+link(absolute)+line.substring(last);
    }
    if (out.length()+line.length()+1>cap) return false;
    out+=line;
    out+='\n';
    i=end+1;
  }
  return true;
}

inline bool redirect(int status) {
  return status==301 || status==302 || status==303 || status==307 || status==308;
}

inline bool sameOrigin(const Url& a, const Url& b) {
  return a.tls==b.tls && a.port==b.port && a.host==b.host;
}

inline bool changeToGet(int status, const String& method) {
  return (status==303 && method!="HEAD" && method!="GET") ||
         ((status==301 || status==302) && method=="POST");
}
}  // namespace GatewayUrl
