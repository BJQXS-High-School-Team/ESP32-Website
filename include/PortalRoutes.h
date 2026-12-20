#pragma once

#include "NativeText.h"

#include "CaptureLog.h"
#include <stdlib.h>
#include <utility>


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
  // Heap-owned binary payload. WebProxy returns its rewritten/compressed body
  // here so concurrent HTTP, TLS-portal and prefetch paths never share staging
  // buffers. The router frees it with the response.
  char* ownedRaw = nullptr;
  Response() = default;
  Response(const Response&) = delete;
  Response& operator=(const Response&) = delete;
  Response(Response&& other) noexcept
      : code(other.code), reason(other.reason), contentType(std::move(other.contentType)),
        body(std::move(other.body)), raw(other.raw), rawLen(other.rawLen),
        ownedRaw(other.ownedRaw), extraHeader(std::move(other.extraHeader)) {
    other.raw = nullptr;
    other.rawLen = 0;
    other.ownedRaw = nullptr;
  }
  Response& operator=(Response&& other) noexcept {
    if (this != &other) {
      free(ownedRaw);
      code = other.code; reason = other.reason; contentType = std::move(other.contentType);
      body = std::move(other.body); raw = other.raw; rawLen = other.rawLen;
      ownedRaw = other.ownedRaw; extraHeader = std::move(other.extraHeader);
      other.raw = nullptr; other.rawLen = 0; other.ownedRaw = nullptr;
    }
    return *this;
  }
  ~Response() { free(ownedRaw); }
  // Extra response headers, each line terminated with \r\n.
  String extraHeader;
  // 不写浏览器缓存（2026-12-08 起）：每一条响应都带 `Cache-Control: no-store`，
  // 没有 ETag、没有 304。板上渲染的页面嵌着实时计数，缓存下来的那一份不是旧了，
  // 是错的——刷新代价只是再来一次局域网请求。
};

// `query` is whatever followed the '?' in the request target (already split off
// `path`). Only /web/r reads it today; everything else ignores it.
void resolve(const String& method, const String& path, const String& query, const String& body,
             const String& apIp, const String& apSsid, Response& out);

// Pulls one field out of an application/x-www-form-urlencoded body.
String formValue(const String& body, const char* key);
// JSON body field or form fallback; used by the egress admin endpoints.
String bodyValue(const String& body, const char* key);

}  // namespace PortalRoutes
