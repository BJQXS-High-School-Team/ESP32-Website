#pragma once

#include <Arduino.h>

#include "CaptureLog.h"

// Shared HTML for the HTTP (:80) and TLS (:443) portals, plus the JSON feed
// used by the browser dashboard.
namespace PortalPages {

String escape(const String& text);
// JSON string escaping (quote, backslash, control chars) with UTF-8 passed
// through untouched, so Chinese stays readable on the wire.
String jsonEscape(const String& text);
String capture(const String& host, const String& path, const String& agent);
String dashboard(const CaptureLog& log, const String& apIp, const String& ssid);
String logJson(const CaptureLog& log);
String notFound();

// Content hash of a rendered page, quoted and ready for an ETag header. It is a
// 32-bit FNV-1a over the bytes we are about to send, so a page that changes at
// all (different counters, a new firmware build, an edited /p page) gets a new
// tag and the browser drops its cached copy on the next revalidation.
String etagOf(const String& body);
// Same hash over a buffer that is not a String (built-in pages live in flash
// and are handed to the portal as a raw pointer).
String etagOf(const char* data, size_t length);

// Hosts that resolve to the ESP32 and get the device setup page instead of the
// "request captured" notice. Only www.iflytek.com matches: other iflytek names
// (mail./sso./the apex/…) keep their real address and are passed through.
bool isIflytekHost(const String& host);

}  // namespace PortalPages
