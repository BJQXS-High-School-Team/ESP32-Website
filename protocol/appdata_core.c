#include "appdata_core.h"

#include <stdio.h>
#include <string.h>

static bool lower_digit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

bool appdata_key_ok(const char* key, size_t len) {
  if (key == NULL || len == 0 || len > APPDATA_KEY_MAX) return false;
  if (!lower_digit(key[0])) return false;
  for (size_t i = 1; i < len; ++i) {
    const char c = key[i];
    const bool ok = lower_digit(c) || c == '_' || c == '.' || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool appdata_token_ok(const char* token, size_t len) {
  if (token == NULL || len != APPDATA_TOKEN_LEN) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = token[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

appdata_status_t appdata_check_write(size_t value_len, uint32_t used_bytes,
                                     uint16_t key_count, bool replacing) {
  if (value_len > APPDATA_VALUE_MAX) return APPDATA_ERR_VALUE;
  if (!replacing && key_count >= APPDATA_KEYS_MAX) return APPDATA_ERR_KEYS;
  // Adding to a uint32 total: saturate the comparison rather than let it wrap.
  if (used_bytes >= APPDATA_APP_BYTES) return APPDATA_ERR_QUOTA;
  if (value_len > (size_t)(APPDATA_APP_BYTES - used_bytes)) return APPDATA_ERR_QUOTA;
  return APPDATA_OK;
}

bool appdata_rev_ok(const char* text, size_t len) {
  if (text == NULL || len == 0 || len > 10) return false;
  for (size_t i = 0; i < len; ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
  }
  return true;
}

bool appdata_rev_parse(const char* text, size_t len, uint32_t* out) {
  if (!appdata_rev_ok(text, len)) return false;
  uint64_t value = 0;
  for (size_t i = 0; i < len; ++i) {
    value = value * 10u + (uint64_t)(text[i] - '0');
    // 10 digits can hold 9,999,999,999: twice past a uint32. Rejecting instead of
    // truncating is what keeps `rev=4294967297` from matching revision 1.
    if (value > 0xFFFFFFFFull) return false;
  }
  if (out != NULL) *out = (uint32_t)value;
  return true;
}

size_t appdata_rev_text(uint32_t rev, char* out, size_t cap) {
  char digits[10];
  size_t n = 0;
  if (rev == 0) {
    digits[n++] = '0';
  } else {
    while (rev > 0 && n < sizeof(digits)) {
      digits[n++] = (char)('0' + (rev % 10u));
      rev /= 10u;
    }
  }
  if (out == NULL || cap < n + 1) return 0;
  for (size_t i = 0; i < n; ++i) out[i] = digits[n - 1 - i];
  out[n] = '\0';
  return n;
}

// ------------------------------- PATCH 的请求体 -------------------------------
//
// 一层对象，键和值都是字符串。不做通用 JSON 解析：这里的目的不是"读一份
// 文档"，而是**在写 flash 之前**把所有键检查一遍——键名、长度、配额要先算完，
// 否则一个超限的值写到一半才发现，留下的是"一半新一半旧"的数据，比什么都没
// 写更糟。

static void say(char* why, size_t cap, const char* text) {
  if (why == NULL || cap == 0) return;
  const size_t n = strlen(text);
  const size_t take = n < cap - 1 ? n : cap - 1;
  memcpy(why, text, take);
  why[take] = '\0';
}

static appdata_status_t body_fail(char* why, size_t cap, const char* text) {
  say(why, cap, text);
  return APPDATA_ERR_JSON;
}

// 带偏移的报错：`{"a":1}` 错在第 5 个字节，比"格式不对"有用得多。
static appdata_status_t body_fail_at(size_t at, char* why, size_t cap, const char* text) {
  if (why != NULL && cap > 0) {
    char buf[192];
    snprintf(buf, sizeof(buf), "第 %u 个字节：%s", (unsigned)(at + 1), text);
    say(why, cap, buf);
  }
  return APPDATA_ERR_JSON;
}

static void skip_ws(const char* json, size_t len, size_t* pos) {
  while (*pos < len) {
    const char c = json[*pos];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      ++*pos;
      continue;
    }
    break;
  }
}

// Reads one double-quoted string. Hands back the raw bytes inside the quotes
// (escapes still escaped) and moves `pos` past the closing quote.
static appdata_status_t scan_string(const char* json, size_t len, size_t* pos, const char** out,
                                    size_t* out_len, char* why, size_t cap) {
  if (*pos >= len || json[*pos] != '"') {
    return body_fail_at(*pos, why, cap, "这里要一个双引号字符串（数字也得加引号，写成 \"7\"）");
  }
  const size_t start = *pos + 1;
  size_t i = start;
  while (i < len) {
    const char c = json[i];
    if (c == '\\') {
      if (i + 1 >= len) return body_fail_at(i, why, cap, "反斜杠后面什么都没有");
      i += 2;
      continue;
    }
    if (c == '"') {
      if (out != NULL) *out = json + start;
      if (out_len != NULL) *out_len = i - start;
      *pos = i + 1;
      return APPDATA_OK;
    }
    if ((unsigned char)c < 0x20) {
      return body_fail_at(i, why, cap, "字符串里有裸控制字符（换行要写成两个字符的反斜杠加 n）");
    }
    ++i;
  }
  return body_fail_at(*pos, why, cap, "这个字符串没有收尾的引号");
}

static int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static size_t put_utf8(uint32_t cp, char* dst, size_t cap) {
  if (cp < 0x80) {
    if (cap < 1) return 0;
    dst[0] = (char)cp;
    return 1;
  }
  if (cp < 0x800) {
    if (cap < 2) return 0;
    dst[0] = (char)(0xC0 | (cp >> 6));
    dst[1] = (char)(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    if (cap < 3) return 0;
    dst[0] = (char)(0xE0 | (cp >> 12));
    dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
  }
  if (cap < 4) return 0;
  dst[0] = (char)(0xF0 | (cp >> 18));
  dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
  dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
  dst[3] = (char)(0x80 | (cp & 0x3F));
  return 4;
}

// Decodes escapes into the caller's scratch buffer. Only reached when the raw
// bytes actually contain a backslash, so the common case copies nothing.
static appdata_status_t unescape(const char* src, size_t n, char* dst, size_t cap, size_t* out_len,
                                 char* why, size_t why_cap) {
  size_t w = 0;
  for (size_t i = 0; i < n;) {
    const char c = src[i];
    if (c != '\\') {
      if (w >= cap) {
        say(why, why_cap, "值太长了：一个键最多存 8 KB");
        return APPDATA_ERR_VALUE;
      }
      dst[w++] = c;
      ++i;
      continue;
    }
    if (i + 1 >= n) return body_fail(why, why_cap, "反斜杠后面什么都没有");
    const char e = src[i + 1];
    i += 2;
    char lit = 0;
    bool literal = true;
    switch (e) {
      case '"': lit = '"'; break;
      case '\\': lit = '\\'; break;
      case '/': lit = '/'; break;
      case 'b': lit = '\b'; break;
      case 'f': lit = '\f'; break;
      case 'n': lit = '\n'; break;
      case 'r': lit = '\r'; break;
      case 't': lit = '\t'; break;
      case 'u': {
        literal = false;
        if (i + 4 > n) return body_fail(why, why_cap, "u 后面要跟四个十六进制数字");
        uint32_t cp = 0;
        for (size_t k = 0; k < 4; ++k) {
          const int hv = hex_value(src[i + k]);
          if (hv < 0) return body_fail(why, why_cap, "u 后面要跟四个十六进制数字");
          cp = (cp << 4) | (uint32_t)hv;
        }
        i += 4;
        // A high surrogate has to be followed by its low half; half a pair would
        // be written to flash as bytes nobody can undo.
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          if (i + 6 > n || src[i] != '\\' || src[i + 1] != 'u') {
            return body_fail(why, why_cap, "这是代理对的前一半（\\uD8xx 后面还要一个 \\uDCxx）");
          }
          uint32_t lo = 0;
          for (size_t k = 0; k < 4; ++k) {
            const int hv = hex_value(src[i + 2 + k]);
            if (hv < 0) return body_fail(why, why_cap, "u 后面要跟四个十六进制数字");
            lo = (lo << 4) | (uint32_t)hv;
          }
          if (lo < 0xDC00 || lo > 0xDFFF) {
            return body_fail(why, why_cap, "代理对的后一半必须落在 \\uDC00 到 \\uDFFF 之间");
          }
          i += 6;
          cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
          return body_fail(why, why_cap, "代理对的后一半不能单独出现");
        }
        const size_t put = put_utf8(cp, dst + w, cap - w);
        if (put == 0) {
          say(why, why_cap, "值太长了：一个键最多存 8 KB");
          return APPDATA_ERR_VALUE;
        }
        w += put;
        continue;
      }
      default:
        return body_fail(
            why, why_cap,
            "不认识的转义：只认双引号、反斜杠、斜杠、b f n r t 和 uXXXX 这几类");
    }
    if (literal) {
      if (w >= cap) {
        say(why, why_cap, "值太长了：一个键最多存 8 KB");
        return APPDATA_ERR_VALUE;
      }
      dst[w++] = lit;
    }
  }
  if (out_len != NULL) *out_len = w;
  return APPDATA_OK;
}

appdata_status_t appdata_each_pair(const char* json, size_t len, appdata_pair_fn fn, void* user,
                                   char* scratch, size_t scratch_cap, size_t* pairs, char* why,
                                   size_t why_cap) {
  if (pairs != NULL) *pairs = 0;
  if (why != NULL && why_cap > 0) why[0] = '\0';
  if (json == NULL) return body_fail(why, why_cap, "请求体是空的");
  size_t pos = 0;
  size_t seen = 0;
  skip_ws(json, len, &pos);
  if (pos >= len || json[pos] != '{') {
    return body_fail_at(pos, why, why_cap,
                        "要一个 JSON 对象：{\"键\":\"值\"}（PATCH 只改键，不改应用本身）");
  }
  ++pos;
  skip_ws(json, len, &pos);
  if (pos < len && json[pos] == '}') {
    ++pos;
    skip_ws(json, len, &pos);
    if (pos != len) return body_fail_at(pos, why, why_cap, "对象收尾之后还有多余的内容");
    return APPDATA_OK;
  }
  for (;;) {
    const char* key = NULL;
    size_t key_len = 0;
    appdata_status_t st = scan_string(json, len, &pos, &key, &key_len, why, why_cap);
    if (st != APPDATA_OK) return st;
    if (memchr(key, '\\', key_len) != NULL) {
      return body_fail_at(pos, why, why_cap, "键名不能带转义（键名是名字，不是内容）");
    }
    skip_ws(json, len, &pos);
    if (pos >= len || json[pos] != ':') {
      return body_fail_at(pos, why, why_cap, "键名后面应该是一个冒号");
    }
    ++pos;
    skip_ws(json, len, &pos);
    if (pos < len && (json[pos] == '{' || json[pos] == '[')) {
      return body_fail_at(pos, why, why_cap,
                          "值只能是一层字符串：要存对象就先自己串成字符串再存");
    }
    const char* raw = NULL;
    size_t raw_len = 0;
    st = scan_string(json, len, &pos, &raw, &raw_len, why, why_cap);
    if (st != APPDATA_OK) return st;

    const char* value = raw;
    size_t value_len = raw_len;
    if (raw_len > 0 && memchr(raw, '\\', raw_len) != NULL) {
      const size_t room = scratch_cap < APPDATA_VALUE_MAX ? scratch_cap : APPDATA_VALUE_MAX;
      if (scratch == NULL || room == 0) {
        return body_fail(why, why_cap, "值里有转义，但调用方没给暂存区");
      }
      st = unescape(raw, raw_len, scratch, room, &value_len, why, why_cap);
      if (st != APPDATA_OK) return st;
      value = scratch;
    }

    ++seen;
    if (fn != NULL) {
      st = fn(user, key, key_len, value, value_len);
      if (st != APPDATA_OK) {
        if (pairs != NULL) *pairs = seen;
        return st;
      }
    }

    skip_ws(json, len, &pos);
    if (pos < len && json[pos] == ',') {
      ++pos;
      skip_ws(json, len, &pos);
      continue;
    }
    if (pos < len && json[pos] == '}') {
      ++pos;
      break;
    }
    return body_fail_at(pos, why, why_cap, "键值对之间要一个逗号，或者对象该收尾了");
  }
  skip_ws(json, len, &pos);
  if (pos != len) return body_fail_at(pos, why, why_cap, "对象收尾之后还有多余的内容");
  if (pairs != NULL) *pairs = seen;
  return APPDATA_OK;
}

const char* appdata_status_name(appdata_status_t status) {
  switch (status) {
    case APPDATA_OK: return "ok";
    case APPDATA_ERR_KEY: return "key";
    case APPDATA_ERR_TOKEN: return "token";
    case APPDATA_ERR_VALUE: return "value";
    case APPDATA_ERR_QUOTA: return "quota";
    case APPDATA_ERR_KEYS: return "keys";
    case APPDATA_ERR_APP: return "app";
    case APPDATA_ERR_CONFLICT: return "conflict";
    case APPDATA_ERR_JSON: return "json";
  }
  return "unknown";
}

const char* appdata_status_text(appdata_status_t status) {
  switch (status) {
    case APPDATA_OK: return "成功";
    case APPDATA_ERR_KEY:
      return "键名只能用小写字母、数字和 _ . -，第一个字符要是字母或数字，最多 32 字节";
    case APPDATA_ERR_TOKEN:
      return "应用的令牌不对：应用数据只对它自己的应用开放";
    case APPDATA_ERR_VALUE: return "一个键最多存 8 KB";
    case APPDATA_ERR_QUOTA: return "这个应用的数据总量到上限了（32 KB），先删掉一点";
    case APPDATA_ERR_KEYS: return "这个应用最多 24 个键";
    case APPDATA_ERR_APP: return "没有这个应用";
    case APPDATA_ERR_CONFLICT:
      return "这个应用在你读它之后被改过：先读回最新的值，再决定要不要写（否则会盖掉别人的改动）";
    case APPDATA_ERR_JSON: return "请求体要是一个 JSON 对象，键和值都是字符串";
  }
  return "未知错误";
}
