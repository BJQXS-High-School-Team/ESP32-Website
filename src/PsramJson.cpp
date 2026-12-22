#include "PsramJson.h"

namespace PsramJson {
namespace {

bool isWs(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

void appendUtf8(PsramString& out, uint32_t code) {
  char buf[4];
  size_t n = 0;
  if (code <= 0x7F) {
    buf[n++] = static_cast<char>(code);
  } else if (code <= 0x7FF) {
    buf[n++] = static_cast<char>(0xC0 | (code >> 6));
    buf[n++] = static_cast<char>(0x80 | (code & 0x3F));
  } else if (code <= 0xFFFF) {
    buf[n++] = static_cast<char>(0xE0 | (code >> 12));
    buf[n++] = static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    buf[n++] = static_cast<char>(0x80 | (code & 0x3F));
  } else {
    buf[n++] = static_cast<char>(0xF0 | (code >> 18));
    buf[n++] = static_cast<char>(0x80 | ((code >> 12) & 0x3F));
    buf[n++] = static_cast<char>(0x80 | ((code >> 6) & 0x3F));
    buf[n++] = static_cast<char>(0x80 | (code & 0x3F));
  }
  out.append(buf, n);
}

// Index just past the value that follows `quotedKey`, or len when absent.
bool valueStart(const char* json, size_t len, const char* quotedKey, size_t& at) {
  if (json == nullptr || quotedKey == nullptr) return false;
  const size_t keyLen = strlen(quotedKey);
  if (keyLen == 0 || keyLen >= len) return false;
  size_t from = 0;
  while (from + keyLen <= len) {
    const char* hit = static_cast<const char*>(memmem(json + from, len - from, quotedKey, keyLen));
    if (hit == nullptr) return false;
    size_t i = static_cast<size_t>(hit - json) + keyLen;
    // "name" is a prefix of "namespace": the next char decides.
    if (i < len && json[i] == '"') {
      from = i;
      continue;
    }
    while (i < len && isWs(json[i])) ++i;
    if (i >= len || json[i] != ':') {
      from = i;
      continue;
    }
    ++i;
    while (i < len && isWs(json[i])) ++i;
    if (i >= len) return false;
    at = i;
    return true;
  }
  return false;
}

}  // namespace

bool containerSpan(const char* json, size_t len, const char* quotedKey, Span& span) {
  size_t at = 0;
  if (!valueStart(json, len, quotedKey, at)) return false;
  const char open = json[at];
  if (open != '{' && open != '[') return false;
  const char close = open == '{' ? '}' : ']';
  int depth = 0;
  bool inString = false;
  for (size_t i = at; i < len; ++i) {
    const char c = json[i];
    if (inString) {
      if (c == '\\') {
        ++i;
        continue;
      }
      if (c == '"') inString = false;
      continue;
    }
    if (c == '"') {
      inString = true;
      continue;
    }
    if (c == open) ++depth;
    if (c == close) {
      --depth;
      if (depth == 0) {
        span.start = at;
        span.length = i + 1 - at;
        return true;
      }
    }
  }
  return false;
}

bool stringValue(const char* json, size_t len, const char* quotedKey, PsramString& out) {
  out.clear();
  size_t at = 0;
  if (!valueStart(json, len, quotedKey, at)) return false;
  if (json[at] != '"') return false;
  ++at;
  bool escaped = false;
  while (at < len) {
    const char c = json[at];
    if (escaped) {
      escaped = false;
      switch (c) {
        case 'n': out.append('\n'); break;
        case 't': out.append('\t'); break;
        case 'r': break;
        case 'b': out.append('\b'); break;
        case 'f': out.append('\f'); break;
        case 'u': {
          if (at + 4 < len) {
            char hex[5] = {json[at + 1], json[at + 2], json[at + 3], json[at + 4], 0};
            appendUtf8(out, static_cast<uint32_t>(strtoul(hex, nullptr, 16)));
            at += 4;
          }
          break;
        }
        case '"': out.append('"'); break;
        case '\\': out.append('\\'); break;
        case '/': out.append('/'); break;
        default: out.append(c); break;
      }
      ++at;
      continue;
    }
    if (c == '\\') {
      escaped = true;
      ++at;
      continue;
    }
    if (c == '"') return true;
    out.append(c);
    ++at;
  }
  return false;
}

bool hasKey(const char* json, size_t len, const char* quotedKey) {
  size_t at = 0;
  return valueStart(json, len, quotedKey, at);
}

bool numberValue(const char* json, size_t len, const char* quotedKey, long& out) {
  size_t at = 0;
  if (!valueStart(json, len, quotedKey, at)) return false;
  // A quoted number is common enough that both shapes are accepted.
  const bool quoted = json[at] == '"';
  if (quoted) {
    ++at;
    while (at < len && isWs(json[at])) ++at;
  }
  bool negative = false;
  if (at < len && (json[at] == '-' || json[at] == '+')) {
    negative = json[at] == '-';
    ++at;
  }
  bool seen = false;
  long value = 0;
  while (at < len && json[at] >= '0' && json[at] <= '9') {
    if (value < 100000000L) value = value * 10 + (json[at] - '0');
    seen = true;
    ++at;
  }
  if (!seen) return false;
  out = negative ? -value : value;
  return true;
}

bool boolValue(const char* json, size_t len, const char* quotedKey, bool& out) {
  size_t at = 0;
  if (!valueStart(json, len, quotedKey, at)) return false;
  // Quoted or bare both appear in the wild; skip the opening quote and any
  // whitespace so `"confirm": true` and `"confirm": "true"` read the same.
  if (json[at] == '"') {
    ++at;
    while (at < len && isWs(json[at])) ++at;
  }
  const size_t rest = len - at;
  if (rest >= 4 && strncmp(json + at, "true", 4) == 0) {
    out = true;
    return true;
  }
  if (rest >= 5 && strncmp(json + at, "false", 5) == 0) {
    out = false;
    return true;
  }
  if (rest >= 1 && json[at] == '1') {
    out = true;
    return true;
  }
  if (rest >= 1 && json[at] == '0') {
    out = false;
    return true;
  }
  return false;
}

bool escapeAppend(PsramString& out, const char* text, size_t len) {
  if (text == nullptr) return true;
  size_t start = 0;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c >= 0x20 && c != '"' && c != '\\') continue;
    if (!out.append(text + start, i - start)) return false;
    start = i + 1;
    switch (c) {
      case '"': if (!out.append("\\\"", 2)) return false; break;
      case '\\': if (!out.append("\\\\", 2)) return false; break;
      case '\n': if (!out.append("\\n", 2)) return false; break;
      case '\r': break;
      case '\t': if (!out.append("\\t", 2)) return false; break;
      default: {
        char buf[8];
        snprintf(buf, sizeof(buf), "\\u%04x", c);
        if (!out.append(buf)) return false;
        break;
      }
    }
  }
  return out.append(text + start, len - start);
}

size_t objectSpans(const char* array, size_t len, Span* spans, size_t max) {
  if (array == nullptr || spans == nullptr) return 0;
  size_t count = 0;
  bool inString = false;
  int depth = 0;
  size_t start = 0;
  for (size_t i = 0; i < len; ++i) {
    const char c = array[i];
    if (inString) {
      if (c == '\\') {
        ++i;
        continue;
      }
      if (c == '"') inString = false;
      continue;
    }
    if (c == '"') {
      inString = true;
      continue;
    }
    if (c == '{') {
      if (depth == 0) start = i;
      ++depth;
    } else if (c == '}') {
      --depth;
      if (depth == 0 && count < max) {
        spans[count].start = start;
        spans[count].length = i + 1 - start;
        ++count;
      }
    }
  }
  return count;
}

}  // namespace PsramJson
