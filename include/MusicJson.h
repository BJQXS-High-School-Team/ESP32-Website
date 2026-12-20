#pragma once
#include <stddef.h>
#include <string.h>

namespace MusicJson {
// The song-detail envelope places code after songs and privileges, both of
// which contain unrelated status codes. Walk quoted strings without a DOM.
inline const char* rootKey(const char* data, size_t len, const char* quoted) {
  const size_t width = strlen(quoted);
  int depth = 0;
  for (size_t i = 0; i < len; ++i) {
    const char c = data[i];
    if (c == '{' || c == '[') ++depth;
    if (c == '}' || c == ']') --depth;
    if (c != '"') continue;
    const size_t start = i;
    while (++i < len && data[i] != '"') {
      if (data[i] == '\\') ++i;
    }
    if (i >= len) return nullptr;
    if (depth != 1 || i + 1 - start != width || memcmp(data + start, quoted, width)) continue;
    size_t at = i + 1;
    while (at < len && strchr(" \r\n\t", data[at])) ++at;
    if (at < len && data[at] == ':') return data + start;
  }
  return nullptr;
}
}  // namespace MusicJson
