#pragma once

#include <Arduino.h>

#include "PsramString.h"

// Pages live on the relay host (esp32.zuoqirun.top) so they survive a power cut.
// The board is the editor: it pulls a page into PSRAM, serves it from /p/<name>,
// and pushes whatever it changed back. Everything below is synchronous and
// blocking - call it from a request handler, not from the render path.
namespace Cloud {
struct Item {
  String name;
  size_t bytes = 0;
  uint32_t updated = 0;
};

// False when no key was compiled in, so the UI can say so instead of timing out.
bool configured();

// GET /api/pages  →  fills `out` with at most `max` entries, newest first.
bool list(Item* out, size_t max, size_t& count, String& err);

// GET /api/pages/<name>  →  the page source, via PSRAM.
bool pull(const String& name, PsramString& out, String& err);

// PUT /api/pages/<name>  →  body is the page itself.
bool push(const String& name, const char* html, size_t len, String& err);

// DELETE /api/pages/<name>
bool drop(const String& name, String& err);

// GET /api/fw/latest  ->  the newest firmware the relay holds for this env.
bool fwLatest(String& version, String& url, String& sha, size_t& bytes, String& err);

// POST /api/fw/result  ->  tell the relay how an update went.
bool fwReport(const String& version, bool ok, const String& message, String& err);

// GET /api/search?q=…&n=…  →  the relay's JSON answer, untouched.
bool search(const String& query, int count, PsramString& out, String& err);
}  // namespace Cloud
