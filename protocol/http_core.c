#include "http_core.h"

#include <ctype.h>
#include <string.h>

// 这份文件同时被 ESP 工具链按 C 编、被宿主机测试按 C++ 编，所以只用 C 的东西：
// 没有 bool 之外的 typedef、没有 nullptr。
static bool ieq_span(const char* a, size_t n, const char* lower) {
  const size_t m = strlen(lower);
  if (n != m) return false;
  for (size_t i = 0; i < n; ++i) {
    if ((tolower((unsigned char)a[i])) != lower[i]) return false;
  }
  return true;
}

// 取一行（不含 CRLF）。返回这一行之后的偏移；到头了返回 len。
static size_t next_line(const char* head, size_t len, size_t from, const char** line, size_t* line_len) {
  size_t end = from;
  while (end < len && head[end] != '\n') ++end;
  size_t stop = end;
  if (stop > from && head[stop - 1] == '\r') --stop;
  *line = head + from;
  *line_len = stop - from;
  return end < len ? end + 1 : len;
}

bool http_may_keep_alive(const char* head, size_t len, bool* chunked, size_t* content_length) {
  if (chunked != NULL) *chunked = false;
  if (content_length != NULL) *content_length = 0;
  if (head == NULL || len == 0) return false;

  const char* line = NULL;
  size_t line_len = 0;
  size_t pos = next_line(head, len, 0, &line, &line_len);
  if (line_len < 12 || strncmp(line, "HTTP/", 5) != 0) return false;

  // "HTTP/1.1 200 OK" / "HTTP/1.0 200 OK"
  const bool http11 = (line_len >= 8 && line[5] == '1' && line[6] == '.' && line[7] == '1');

  bool saw_length = false;
  size_t length = 0;
  bool said_keep_alive = false;
  bool said_close = false;
  bool saw_end = false;

  while (pos < len) {
    pos = next_line(head, len, pos, &line, &line_len);
    if (line_len == 0) {  // 空行 = 头部结束
      saw_end = true;
      break;
    }

    const char* colon = (const char*)(memchr(line, ':', line_len));
    if (colon == NULL) continue;
    const size_t name_len = (size_t)(colon - line);
    const char* value = colon + 1;
    size_t value_len = line_len - name_len - 1;
    while (value_len > 0 && (*value == ' ' || *value == '\t')) {
      ++value;
      --value_len;
    }
    while (value_len > 0 && (value[value_len - 1] == ' ' || value[value_len - 1] == '\t')) --value_len;

    if (ieq_span(line, name_len, "connection")) {
      if (ieq_span(value, value_len, "close")) said_close = true;
      if (ieq_span(value, value_len, "keep-alive")) said_keep_alive = true;
    } else if (ieq_span(line, name_len, "transfer-encoding")) {
      // "chunked" 通常在最后一段（"gzip, chunked"），所以含有就算。
      for (size_t i = 0; i + 7 <= value_len; ++i) {
        if (ieq_span(value + i, 7, "chunked")) {
          if (chunked != NULL) *chunked = true;
          break;
        }
      }
    } else if (ieq_span(line, name_len, "content-length")) {
      if (value_len == 0) continue;
      size_t n = 0;
      bool ok = true;
      for (size_t i = 0; i < value_len; ++i) {
        if (!isdigit((unsigned char)value[i])) {
          ok = false;
          break;
        }
        if (n > 429496728u) {  // 再乘十就溢出了；这种长度我们一律不认
          ok = false;
          break;
        }
        n = n * 10 + (size_t)(value[i] - '0');
      }
      if (!ok) continue;  // 坏的长度值：当作没说过，正文读到断开为止
      saw_length = true;
      length = n;
    }
  }

  if (content_length != NULL) *content_length = length;
  // 没读到空行 = 这个头还没结束（读到一半）或被截断了，别拿它做判断。
  if (!saw_end) return false;
  const bool self_ending = saw_length && (chunked == NULL || *chunked == false);
  if (said_close || !self_ending) return false;
  return http11 || said_keep_alive;
}
