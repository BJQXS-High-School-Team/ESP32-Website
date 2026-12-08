#include "usage_core.h"

#include <string.h>

// This file is compiled as C by the ESP toolchain and as C++ by the host test
// harness, so it stays plain C: no namespace, no static_cast, NULL not nullptr.

static const char* find_in(const char* from, const char* end, const char* needle,
                           size_t needle_len) {
  const char* p = NULL;
  const char* limit = NULL;
  if (from == NULL || end == NULL || needle == NULL || needle_len == 0) return NULL;
  if ((size_t)(end - from) < needle_len) return NULL;
  limit = end - needle_len;
  for (p = from; p <= limit; ++p) {
    if (memcmp(p, needle, needle_len) == 0) return p;
  }
  return NULL;
}

// Parses the unsigned integer that follows `key` and its colon. Anything that is
// not a digit right after the colon (null, a string, a float exponent) leaves
// `out` alone and reports false, so a shape this parser does not know is "not
// reported" rather than a wrong number.
static bool number_after(const char* from, const char* end, const char* key, size_t key_len,
                         uint32_t* out) {
  const char* at = find_in(from, end, key, key_len);
  const char* p = NULL;
  unsigned long long value = 0ull;
  if (at == NULL) return false;
  p = at + key_len;
  while (p < end && (*p == ' ' || *p == '\t')) ++p;
  if (p >= end || *p != ':') return false;
  ++p;
  while (p < end && (*p == ' ' || *p == '\t')) ++p;
  if (p >= end || *p < '0' || *p > '9') return false;

  while (p < end && *p >= '0' && *p <= '9') {
    value = value * 10ull + (unsigned long long)(*p - '0');
    if (value > 0xFFFFFFFFull) return false;  // a count this board cannot hold
    ++p;
  }
  // 23.5 and 2e3 are not counts; reading their integer part would silently round
  // a number the page then presents as reported.
  if (p < end && (*p == '.' || *p == 'e' || *p == 'E')) return false;
  *out = (uint32_t)value;
  return true;
}

bool usage_scan(const char* text, size_t len, usage_tokens_t* out) {
  const char* begin = NULL;
  const char* end = NULL;
  const char* usage = NULL;
  bool any = false;
  uint32_t value = 0;

  if (out == NULL) return false;
  memset(out, 0, sizeof(*out));
  if (text == NULL || len == 0) return false;

  begin = text;
  end = text + len;

  // Only the usage object interests us. Everything before it is message content,
  // and message content is user text: it may well contain the word "usage".
  usage = find_in(begin, end, "\"usage\"", 7);
  if (usage == NULL) return false;
  begin = usage;

  if (number_after(begin, end, "\"prompt_tokens\"", 15, &value)) {
    out->prompt = value;
    any = true;
  }
  if (number_after(begin, end, "\"completion_tokens\"", 19, &value)) {
    out->completion = value;
    any = true;
  }
  if (number_after(begin, end, "\"total_tokens\"", 14, &value)) {
    out->total = value;
  }
  if (number_after(begin, end, "\"prompt_cache_hit_tokens\"", 25, &value)) {
    out->cached = value;
  }
  out->seen = any;
  return any;
}
