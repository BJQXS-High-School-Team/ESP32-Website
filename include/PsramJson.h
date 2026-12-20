#pragma once

#include "NativeText.h"

#include "PsramString.h"

// JSON-lite helpers that read a raw buffer instead of an Arduino String. The
// agent pulls one field ("message", "arguments", "content") out of a response
// that can be a few hundred KB; copying that into the internal heap first is
// exactly what used to run the board out of memory.
namespace PsramJson {

struct Span {
  size_t start = 0;
  size_t length = 0;
};

// Span of the balanced object/array that follows `quotedKey` (string aware).
bool containerSpan(const char* json, size_t len, const char* quotedKey, Span& span);

// Unescaped value of the string that follows `quotedKey`.
bool stringValue(const char* json, size_t len, const char* quotedKey, PsramString& out);

// Integer value that follows `quotedKey`. Accepts a bare number (24000) and a
// number in a string ("24000") - models emit both, and the tool schemas say
// "integer" while some of them quote it anyway.
bool numberValue(const char* json, size_t len, const char* quotedKey, long& out);

// Boolean value that follows `quotedKey`. Accepts a bare `true`/`false`, the
// quoted form `"true"`, and 1/0: the tool schemas say "boolean" but a model that
// writes `"confirm": true` and one that writes `"confirm": "true"` are both
// answering the question, and only one of them used to be understood.
bool boolValue(const char* json, size_t len, const char* quotedKey, bool& out);

// True when `quotedKey` exists as a key (not as a prefix of a longer name).
bool hasKey(const char* json, size_t len, const char* quotedKey);

// Appends `text` as a JSON string body - no surrounding quotes, same escaping
// as PortalPages::jsonEscape().
bool escapeAppend(PsramString& out, const char* text, size_t len);
inline bool escapeAppend(PsramString& out, const char* text) {
  return text == nullptr ? true : escapeAppend(out, text, strlen(text));
}

// Object elements of a JSON array, in order.
size_t objectSpans(const char* array, size_t len, Span* spans, size_t max);

}  // namespace PsramJson
