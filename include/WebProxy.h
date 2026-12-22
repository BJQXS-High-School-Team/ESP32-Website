#pragma once

#include "NativeText.h"

#include "PortalRoutes.h"

// Board-side page proxy. /web is an address bar; every other entry is the
// ghproxy shape - the target URL *is* the path, scheme included:
//
//   /https://host/dir/page?q      rewritten page (links, CSS, forms)
//   /raw/https://host/dir/page    the same page with nothing dropped
//   /text/https://host/dir/page   plain text of the page
//   /fresh/https://host/dir/x     bypass the PSRAM cache for this request
//
// The scheme lives in the path instead of a ?u= parameter because a GET form
// submits its fields as the query string: with ?u= the first field overwrote the
// target and the page escaped the hotspot. Everything a proxied page loads next
// comes back through the same shape, and the fetched bytes are kept in PSRAM so
// the second visit costs nothing.
//
// `secure` only decides which origin the proxy's own pages link back to: a
// client that reached us over TLS must not be sent to http:// links, and the
// other way round. Rewritten remote references stay root-relative, so the same
// markup works on both schemes.
namespace WebProxy {

struct ClientInfo {
  String cookie;
  String contentType;
  String accept;
  String authorization;
  String referer;
  String range;
  String ifRange;
};

// Implemented by the HTTP/HTTPS worker.  The upstream socket is read in small
// chunks and written to the browser immediately; media is never buffered whole.
struct StreamSink {
  virtual ~StreamSink() = default;
  virtual bool begin(int status, const String& reason, const String& contentType,
                     const String& extraHeader) = 0;
  virtual bool write(const uint8_t* data, size_t length) = 0;
  virtual void abortStream() = 0;
  virtual void end() = 0;
};

// Starts the prefetch worker. Call once from setup().
void begin();

// True when `path` addresses a remote resource (after any /raw//text//fresh/
// prefix), so the router can hand it over without knowing the prefix grammar.
bool matches(const String& path);

// The canonical path for a target URL typed into the address bar: a bare
// "www.baidu.com" becomes "/https://www.baidu.com/".
String canonical(const String& target, bool text, bool full);

// Same-origin gateway path for an absolute upstream URL. Used by the optional
// domain whitelist to send plain-HTTP requests to the portal's gateway entry.
String gatewayFor(const String& target);

// The /web landing page: one input, a few shortcuts, the fine print.
// `host` is the Host the client actually used (for a hijacked portal this is
// www.iflytek.com). Empty means the board's own address.
String page(bool secure, const String& host = String());

// `path` already carries the target (plus any prefix); `query` is whatever the
// browser sent after '?' and belongs to the target. Answers 200 with rewritten
// markup, the exact bytes for a binary resource, or a short error page with a
// real status code.
void handle(const String& method, const String& path, const String& query, const String& body,
            bool secure, PortalRoutes::Response& out, const String& host = String(),
            const String& client = String(), const ClientInfo& info = ClientInfo());

// Same-origin gateway.  /__ifly/web?u=<absolute-url> (also /web/gateway) keeps
// documents on the portal origin, rewrites navigation/forms/meta into the
// gateway and loads resources through the proxy path grammar above.
void handleGateway(const String& method, const String& path, const String& query,
                   const String& body, bool secure, PortalRoutes::Response& out,
                   const String& host, const String& client, const ClientInfo& info);

// True for media URLs or requests carrying Range.  When true the worker must
// call tryStream before building a buffered response.
bool wantsStream(const String& method, const String& path, const String& query,
                 const ClientInfo& info);

// Streams a media request (direct proxy path or gateway target) to `sink`.
// Returns false when the target should use the normal buffered gateway path.
bool tryStream(const String& method, const String& path, const String& query, bool secure,
               const String& host, const String& client, const ClientInfo& info,
               StreamSink& sink);

}  // namespace WebProxy
