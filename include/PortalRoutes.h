#pragma once

#include <Arduino.h>

#include "CaptureLog.h"
#include "NetManager.h"

// One router shared by the plain (:80) and TLS (:443) portals: given a parsed
// request it produces the HTTP response, so both transports behave the same -
// except the chat room and the AI page, which are plain HTTP only (pass
// secure=true and those paths answer with a redirect to the http:// address).
namespace PortalRoutes {

struct Response {
  int code = 200;
  const char* reason = "OK";
  String contentType = "text/html; charset=utf-8";
  String body;
  // Binary payload (images, fonts, archives) is served from PSRAM: the producer
  // owns the bytes and keeps them alive until the portal has written them out,
  // which happens synchronously right after resolve() returns. When rawLen is
  // non-zero the portal sends these bytes and ignores `body`.
  const char* raw = nullptr;
  size_t rawLen = 0;
  // Extra response headers, each line terminated with \r\n.
  String extraHeader;
};

// `query` is whatever followed the '?' in the request target (already split off
// `path`). Only /web/r reads it today; everything else ignores it.
void resolve(const String& method, const String& path, const String& query, const String& host,
             const String& agent, const String& body, NetManager* net, CaptureLog* log,
             const String& apIp, const String& apSsid, bool secure, Response& out);

// Pulls one field out of an application/x-www-form-urlencoded body.
String formValue(const String& body, const char* key);

}  // namespace PortalRoutes
