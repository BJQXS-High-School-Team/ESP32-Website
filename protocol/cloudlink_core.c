// 云同步的纯逻辑实现：读云端的回包，说清这一步该做什么。不碰网络，不分配内存。
//
// 这个文件的全部价值在于"读不懂就整份拒绝"。云端回包是外部输入，它可能被截断、
// 被代理改写、被中间那台机器换成一段 HTML。任何一种情况下板上都不能拿着半份清单
// 去做同步——那会把云上的新版推回旧版。所以这里每个解析函数都只有两个结局：整份
// 接受，或者整份清空并在 why 里留一句话。
#include "cloudlink_core.h"

#include <string.h>

// ---------------------------------------------------------------------------
// 文案：拒绝也要能看懂
// ---------------------------------------------------------------------------

static const char kHexUpper[] = "0123456789ABCDEF";

static const char* kStatusNames[] = {"ok", "format", "full", "name", "size"};

const char* cl_status_name(cl_status_t s) {
  if ((int)s < 0 || (size_t)s >= sizeof(kStatusNames) / sizeof(kStatusNames[0])) return "?";
  return kStatusNames[s];
}

const char* cl_status_text(cl_status_t s) {
  switch (s) {
    case CL_OK:
      return "可以跟云端对账了";
    case CL_ERR_FORMAT:
      return "云端这份清单读不懂（格式不对）";
    case CL_ERR_FULL:
      return "云端清单超过 400 条，这块板子一次只能处理这么多";
    case CL_ERR_NAME:
      return "这个对象名云端不收";
    case CL_ERR_SIZE:
      return "这个对象对这块板子来说太大了";
    default:
      return "未知的云端状态";
  }
}

// 拒绝的理由写具体一点：只回一句"格式不对"，出了问题谁也拿不到线索。
static const char* const kWhyEmpty = "云端这次什么都没回（响应是空的）";
static const char* const kWhyShape = "云端回的不是 JSON 对象";
static const char* const kWhyNoList = "云端这份回包里没有对象列表";
static const char* const kWhyHalfEntry = "云端清单里有一个对象读了一半";
static const char* const kWhyUnknownField = "云端清单的对象里有不认识的字段";
static const char* const kWhyName = "这个对象名云端不收";
static const char* const kWhyNameLong = "对象名太长（云端允许的名字比这块板子长）";
static const char* const kWhyHash = "云端清单里的哈希不是 64 位十六进制";
static const char* const kWhyNoHash = "云端说这个对象有正文，却没给哈希";
static const char* const kWhyFull = "云端清单超过 400 条，这块板子一次只能处理这么多";
// 服务器一页装不下时说出来的那句话。它和"格式不对"必须分开：前者是数据太多，
// 后者是数据坏了，处理办法完全不同（一个是去服务器上清，一个是回头查协议）。
static const char* const kWhyTruncated =
    "云端一页装不下（清单被截断），先在服务器上清掉不用的对象再同步";
static const char* const kWhyQuota = "云端清单里的配额读不懂";
static const char* const kWhyFailed = "云端回了失败，没给清单";
static const char* const kWhyNoVersion = "云端说写成了，却没给版本号";
static const char* const kWhyBadVersion = "云端的版本号读不懂";

// ---------------------------------------------------------------------------
// 字符串：和 protocol/sync_core.c 一样，宁可截短也不留半个 UTF-8 字
// ---------------------------------------------------------------------------

static void copy_utf8(char* dst, size_t cap, const char* src, size_t len) {
  if (len > cap - 1) {
    size_t take = cap - 1;
    while (take > 0 && ((unsigned char)src[take] & 0xC0) == 0x80) --take;
    len = take;
  }
  if (len > 0) memcpy(dst, src, len);
  dst[len] = '\0';
}

static void set_why(char* why, size_t cap, const char* text) {
  if (why == NULL || cap == 0) return;
  copy_utf8(why, cap, text, strlen(text));
}

static bool refuse_why(char* why, size_t cap, const char* text) {
  set_why(why, cap, text);
  return false;
}

void cl_init(cl_list_t* l) {
  if (l == NULL) return;
  memset(l, 0, sizeof(*l));
}

// ---------------------------------------------------------------------------
// 名字：和 storage_core 同一套规矩
// ---------------------------------------------------------------------------

bool cl_key_ok(const char* key, size_t len) {
  if (key == NULL) return false;
  if (len == 0 || len > CL_KEY_MAX) return false;
  if (key[0] == '.' || key[0] == '/') return false;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char ch = (unsigned char)key[i];
    if (ch <= 0x20 || ch >= 0x7f) return false;  // 空格、控制字符、非 ASCII 都不收
    if (ch == '/' || ch == '\\' || ch == '*') return false;
    if (ch == '.' && i + 1 < len && key[i + 1] == '.') return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// 扫描器：结构化的部分（括号、逗号、字符串边界）和 ui_core 一样严格；内容由调用方
// 判。不用递归，嵌套靠计数——板子的栈只有 8 KB，不能拿它换花哨。
// ---------------------------------------------------------------------------

typedef struct {
  size_t i;
  size_t len;
  const char* s;
} cl_cur_t;

static void cur_init(cl_cur_t* c, const char* s, size_t len) {
  c->s = s;
  c->len = len;
  c->i = 0;
}

// 文件尾当 '\0' 处理：越界读不会发生，只会在所有比较里失败。
static char at(const cl_cur_t* c) { return (c->i < c->len) ? c->s[c->i] : '\0'; }

static void skip_ws(cl_cur_t* c) {
  for (;;) {
    const char ch = at(c);
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
      ++c->i;
      continue;
    }
    return;
  }
}

static bool eat(cl_cur_t* c, char ch) {
  if (at(c) != ch) return false;
  ++c->i;
  return true;
}

static bool read_literal(cl_cur_t* c, const char* word) {
  const size_t n = strlen(word);
  if (c->i + n > c->len) return false;
  if (memcmp(c->s + c->i, word, n) != 0) return false;
  c->i += n;
  return true;
}

static bool hex_nibble(char ch, uint32_t* out) {
  if (ch >= '0' && ch <= '9') {
    *out = (uint32_t)(ch - '0');
    return true;
  }
  if (ch >= 'a' && ch <= 'f') {
    *out = (uint32_t)(ch - 'a') + 10u;
    return true;
  }
  if (ch >= 'A' && ch <= 'F') {
    *out = (uint32_t)(ch - 'A') + 10u;
    return true;
  }
  return false;
}

static bool hex4(const char* p, uint32_t* out) {
  uint32_t v = 0;
  uint32_t d = 0;
  for (size_t i = 0; i < 4; ++i) {
    if (!hex_nibble(p[i], &d)) return false;
    v = (v << 4) | d;
  }
  *out = v;
  return true;
}

// 读一个字符串的原始区间：只做边界和转义的合法性检查，不解释内容。
static bool read_raw_string(cl_cur_t* c, size_t* off, size_t* out_len) {
  skip_ws(c);
  if (at(c) != '"') return false;
  ++c->i;
  const size_t start = c->i;
  for (;;) {
    if (c->i >= c->len) return false;
    const unsigned char ch = (unsigned char)c->s[c->i];
    if (ch == '"') break;
    if (ch < 0x20) return false;  // 裸控制字符在 JSON 里不合法
    if (ch == '\\') {
      ++c->i;
      if (c->i >= c->len) return false;
      const char e = c->s[c->i];
      if (e == 'u') {
        uint32_t d = 0;
        if (c->i + 4 >= c->len) return false;
        if (!hex4(c->s + c->i + 1, &d)) return false;
        c->i += 5;
      } else if (e != '\0' && strchr("\"\\/bfnrt", e) != NULL) {
        ++c->i;
      } else {
        return false;
      }
      continue;
    }
    ++c->i;
  }
  if (off != NULL) *off = start;
  if (out_len != NULL) *out_len = c->i - start;
  ++c->i;  // 越过收尾的引号
  return true;
}

static size_t utf8_put(uint32_t cp, unsigned char* out) {
  if (cp < 0x80) {
    out[0] = (unsigned char)cp;
    return 1;
  }
  if (cp < 0x800) {
    out[0] = (unsigned char)(0xc0 | (cp >> 6));
    out[1] = (unsigned char)(0x80 | (cp & 0x3f));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = (unsigned char)(0xe0 | (cp >> 12));
    out[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3f));
    out[2] = (unsigned char)(0x80 | (cp & 0x3f));
    return 3;
  }
  out[0] = (unsigned char)(0xf0 | (cp >> 18));
  out[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3f));
  out[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3f));
  out[3] = (unsigned char)(0x80 | (cp & 0x3f));
  return 4;
}

// 把字符串解码进调用方的缓冲。out_len 是解码后的总长（可能比 cap-1 长），overflow
// 说明"装不下"。装不下时只写完整的字，不留半个 UTF-8 序列——这比字节级回退更准。
static bool read_string(cl_cur_t* c, char* out, size_t cap, size_t* out_len, bool* overflow) {
  if (out == NULL || cap == 0) return false;
  size_t off = 0;
  size_t raw = 0;
  if (!read_raw_string(c, &off, &raw)) return false;
  const char* p = c->s + off;

  size_t used = 0;
  bool ovf = false;
  for (size_t k = 0; k < raw; ++k) {
    unsigned char b[4];
    size_t n = 0;
    const unsigned char ch = (unsigned char)p[k];
    if (ch != '\\') {
      b[0] = ch;
      n = 1;
    } else {
      ++k;
      const char e = (k < raw) ? p[k] : '\0';
      switch (e) {
        case '"':
          b[0] = '"';
          n = 1;
          break;
        case '\\':
          b[0] = '\\';
          n = 1;
          break;
        case '/':
          b[0] = '/';
          n = 1;
          break;
        case 'b':
          b[0] = 0x08;
          n = 1;
          break;
        case 'f':
          b[0] = 0x0c;
          n = 1;
          break;
        case 'n':
          b[0] = 0x0a;
          n = 1;
          break;
        case 'r':
          b[0] = 0x0d;
          n = 1;
          break;
        case 't':
          b[0] = 0x09;
          n = 1;
          break;
        case 'u': {
          uint32_t cp = 0;
          if (k + 4 >= raw || !hex4(p + k + 1, &cp)) return false;
          k += 4;
          if (cp >= 0xd800 && cp <= 0xdbff && k + 6 < raw && p[k + 1] == '\\' && p[k + 2] == 'u') {
            uint32_t lo = 0;
            if (hex4(p + k + 3, &lo) && lo >= 0xdc00 && lo <= 0xdfff) {
              cp = 0x10000u + ((cp - 0xd800u) << 10) + (lo - 0xdc00u);
              k += 6;
            }
          }
          if (cp >= 0xd800 && cp <= 0xdfff) cp = 0xfffd;  // 落单的代理：换成替换字符
          n = utf8_put(cp, b);
          break;
        }
        default:
          return false;
      }
    }
    if (used + n > cap - 1) {
      ovf = true;
      continue;  // 装不下也要把总长数准，调用方才知道"太长"而不是"正好"
    }
    memcpy(out + used, b, n);
    used += n;
  }
  out[used] = '\0';
  if (out_len != NULL) *out_len = used;
  if (overflow != NULL) *overflow = ovf;
  return true;
}

// 读一串十进制数字（不含符号）。JSON 不许前导 0，这里也不许。
static bool read_digits(cl_cur_t* c, uint64_t* out, bool* overflow) {
  const char first = at(c);
  if (first < '0' || first > '9') return false;
  if (first == '0') {
    ++c->i;
    if (at(c) >= '0' && at(c) <= '9') return false;
    *out = 0;
    if (overflow != NULL) *overflow = false;
    return true;
  }
  uint64_t v = 0;
  bool ovf = false;
  while (at(c) >= '0' && at(c) <= '9') {
    const unsigned int d = (unsigned int)(at(c) - '0');
    if (v > (UINT64_MAX - d) / 10u) {
      ovf = true;
    } else {
      v = v * 10u + (uint64_t)d;
    }
    ++c->i;
  }
  *out = v;
  if (overflow != NULL) *overflow = ovf;
  return true;
}

// 非负整数，超过 cap 就封顶：云端说这一条有 5 GiB，板子关心的只是"装不下"，
// 不需要因此把整份清单作废。
static bool read_uint(cl_cur_t* c, uint64_t cap, uint64_t* out, bool* clamped) {
  skip_ws(c);
  if (at(c) == '-') return false;  // 这些数不可能是负的，负了就是回包坏了
  uint64_t v = 0;
  bool ovf = false;
  if (!read_digits(c, &v, &ovf)) return false;
  if (ovf || v > cap) {
    *out = cap;
    if (clamped != NULL) *clamped = true;
  } else {
    *out = v;
    if (clamped != NULL) *clamped = false;
  }
  return true;
}

// 版本号：只接受非负整数，溢出封顶到 INT32_MAX。版本只是一个"谁更新"的计数器，
// 封顶不会颠倒先后；负数说明云端给错了，拒绝。
static bool read_version(cl_cur_t* c, int32_t* out) {
  skip_ws(c);
  if (at(c) < '0' || at(c) > '9') return false;
  uint64_t v = 0;
  bool ovf = false;
  if (!read_digits(c, &v, &ovf)) return false;
  if (ovf || v > 2147483647ull) {
    *out = 2147483647;
  } else {
    *out = (int32_t)v;
  }
  return true;
}

static bool read_bool(cl_cur_t* c, bool* out) {
  skip_ws(c);
  if (read_literal(c, "true")) {
    *out = true;
    return true;
  }
  if (read_literal(c, "false")) {
    *out = false;
    return true;
  }
  return false;
}

// 跳过一个值。不认识的字段靠它跳过——顶层的信封可以长，对象里的形状不能长。
static bool skip_value(cl_cur_t* c) {
  size_t depth = 0;
  for (;;) {
    skip_ws(c);
    const char ch = at(c);
    if (ch == '{' || ch == '[') {
      ++c->i;
      ++depth;
      skip_ws(c);
      const char nx = at(c);
      if (nx != '}' && nx != ']') {
        size_t off = 0;
        size_t len = 0;
        if (!read_raw_string(c, &off, &len)) return false;
      }
    } else if (ch == '"') {
      size_t off = 0;
      size_t len = 0;
      if (!read_raw_string(c, &off, &len)) return false;
    } else if (ch == '-' || (ch >= '0' && ch <= '9')) {
      uint64_t v = 0;
      bool ovf = false;
      if (at(c) == '-') ++c->i;
      if (!read_digits(c, &v, &ovf)) return false;
    } else if (ch == 't') {
      if (!read_literal(c, "true")) return false;
    } else if (ch == 'f') {
      if (!read_literal(c, "false")) return false;
    } else if (ch == 'n') {
      if (!read_literal(c, "null")) return false;
    } else {
      return false;
    }

    if (depth == 0) return true;  // 标量：一个值就是全部

    for (;;) {
      skip_ws(c);
      const char sep = at(c);
      if (sep == ':') {
        ++c->i;
        break;
      }
      if (sep == ',') {
        ++c->i;
        skip_ws(c);
        break;
      }
      if (sep == '}' || sep == ']') {
        ++c->i;
        --depth;
        if (depth == 0) return true;
        skip_ws(c);
        const char nx = at(c);
        if (nx == ',' || nx == '}' || nx == ']') continue;
        return false;
      }
      return false;
    }
  }
}

// ---------------------------------------------------------------------------
// 哈希：云端给的是 sha256 的十六进制，板子只认 32 位
// ---------------------------------------------------------------------------

// 和 src/SyncStore.cpp 的 hashOf 同一个想法（FNV-1a），但吃的是"十六进制解码后的
// 字节"——云端哈希的是正文，板子要能对同一个正文算出同一个数。
static bool hash_of_hex(const char* hex, size_t len, uint32_t* out) {
  if (len < 2 || (len % 2) != 0) return false;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i + 1 < len; i += 2) {
    uint32_t hi = 0;
    uint32_t lo = 0;
    if (!hex_nibble(hex[i], &hi)) return false;
    if (!hex_nibble(hex[i + 1], &lo)) return false;
    h ^= (hi << 4) | lo;
    h *= 16777619u;
  }
  *out = h;
  return true;
}

// ---------------------------------------------------------------------------
// 清单
// ---------------------------------------------------------------------------

typedef struct {
  bool has_key;
  bool has_hash;
  bool has_bytes;
  bool has_version;
  bool has_mtime;
  bool has_deleted;
  char hash_text[65];
} cl_entry_t;

// 读一个对象。字段的集合是封闭的：多一个字段就拒绝，因为这意味着板子和云端对
// "一条记录"的理解已经不一致了，继续读下去只是在猜。
static bool read_entry(cl_cur_t* c, cl_remote_t* r, const char** because) {
  memset(r, 0, sizeof(*r));
  *because = kWhyHalfEntry;

  cl_entry_t fl;
  memset(&fl, 0, sizeof(fl));

  skip_ws(c);
  if (!eat(c, '{')) return false;

  for (;;) {
    skip_ws(c);
    if (eat(c, '}')) break;

    size_t off = 0;
    size_t nlen = 0;
    if (!read_raw_string(c, &off, &nlen)) return false;
    char name[16];
    if (nlen >= sizeof(name)) {
      *because = kWhyUnknownField;
      return false;
    }
    memcpy(name, c->s + off, nlen);
    name[nlen] = '\0';

    skip_ws(c);
    if (!eat(c, ':')) return false;
    skip_ws(c);

    if (strcmp(name, "key") == 0) {
      if (fl.has_key) return false;  // 同一份回包里给两次名字：不是笔误就是有别的意思
      bool ovf = false;
      size_t got = 0;
      if (!read_string(c, r->key, sizeof(r->key), &got, &ovf)) return false;
      fl.has_key = true;
      if (ovf) {
        *because = kWhyNameLong;
        return false;
      }
    } else if (strcmp(name, "hash") == 0) {
      if (fl.has_hash) return false;
      bool ovf = false;
      size_t got = 0;
      if (!read_string(c, fl.hash_text, sizeof(fl.hash_text), &got, &ovf)) return false;
      fl.has_hash = true;
      if (ovf) {
        *because = kWhyHash;
        return false;
      }
    } else if (strcmp(name, "bytes") == 0) {
      if (fl.has_bytes) return false;
      uint64_t v = 0;
      if (!read_uint(c, 0xffffffffull, &v, NULL)) return false;
      r->bytes = (uint32_t)v;
      fl.has_bytes = true;
    } else if (strcmp(name, "version") == 0) {
      if (fl.has_version) return false;
      if (!read_version(c, &r->version)) return false;
      fl.has_version = true;
    } else if (strcmp(name, "mtime") == 0) {
      if (fl.has_mtime) return false;
      uint64_t v = 0;
      if (!read_uint(c, 0xffffffffull, &v, NULL)) return false;
      r->mtime = (uint32_t)v;
      fl.has_mtime = true;
    } else if (strcmp(name, "deleted") == 0) {
      if (fl.has_deleted) return false;
      if (!read_bool(c, &r->deleted)) return false;
      fl.has_deleted = true;
    } else {
      *because = kWhyUnknownField;
      return false;
    }

    skip_ws(c);
    if (eat(c, ',')) continue;
    if (eat(c, '}')) break;
    return false;
  }

  if (!fl.has_key) return false;
  // 名字先过板子的规矩。这里拒绝整份清单而不是跳过这一条：跳过的那条在同步看来
  // 就是"云端没有"，本地那份会被推上去，正好盖掉云端刚写的那一版。
  if (!cl_key_ok(r->key, strlen(r->key))) {
    *because = kWhyName;
    return false;
  }
  // 版本号是判断"谁更新"的唯一凭据，缺了就没法决定，只能整份拒绝。
  if (!fl.has_version || !fl.has_mtime) return false;

  if (r->deleted) {
    // 墓碑：云端存的是空 hash 和 0 字节。正文抹掉，但版本和 mtime 要留着——
    // 它们是"谁先删的"唯一的证据。
    r->hash = 0;
    r->bytes = 0;
    r->used = true;
    return true;
  }
  if (!fl.has_hash || fl.hash_text[0] == '\0') {
    *because = kWhyNoHash;
    return false;
  }
  if (strlen(fl.hash_text) != 64) {
    *because = kWhyHash;
    return false;
  }
  if (!hash_of_hex(fl.hash_text, 64, &r->hash)) {
    *because = kWhyHash;
    return false;
  }
  r->used = true;
  return true;
}

// 配额：四个数缺一个就当没有配额。"缺了"和"是 0"不能混——前者只是不知道上限，
// 后者会让人以为一点空间都没有了。
typedef struct {
  uint32_t objects;
  uint32_t objects_max;
  uint64_t bytes;
  uint64_t bytes_max;
  bool has_objects;
  bool has_bytes;
  bool has_objects_max;
  bool has_bytes_max;
} cl_quota_t;

static bool quota_member(cl_cur_t* c, const char* name, cl_quota_t* q) {
  uint64_t v = 0;
  if (strcmp(name, "objects") == 0) {
    if (q->has_objects) return false;
    if (!read_uint(c, 0xffffffffull, &v, NULL)) return false;
    q->objects = (uint32_t)v;
    q->has_objects = true;
    return true;
  }
  if (strcmp(name, "objectsMax") == 0) {
    if (q->has_objects_max) return false;
    if (!read_uint(c, 0xffffffffull, &v, NULL)) return false;
    q->objects_max = (uint32_t)v;
    q->has_objects_max = true;
    return true;
  }
  if (strcmp(name, "bytes") == 0) {
    if (q->has_bytes) return false;
    if (!read_uint(c, UINT64_MAX, &v, NULL)) return false;
    q->bytes = v;
    q->has_bytes = true;
    return true;
  }
  if (strcmp(name, "bytesMax") == 0) {
    if (q->has_bytes_max) return false;
    if (!read_uint(c, UINT64_MAX, &v, NULL)) return false;
    q->bytes_max = v;
    q->has_bytes_max = true;
    return true;
  }
  // 配额里多出来的字段跳过：以后云端加了 "files" 也不该让这份清单作废。
  return skip_value(c);
}

static bool read_quota_members(cl_cur_t* c, cl_quota_t* q) {
  for (;;) {
    skip_ws(c);
    if (eat(c, '}')) return true;

    size_t off = 0;
    size_t nlen = 0;
    if (!read_raw_string(c, &off, &nlen)) return false;
    char name[16];
    if (nlen >= sizeof(name)) return false;
    memcpy(name, c->s + off, nlen);
    name[nlen] = '\0';

    skip_ws(c);
    if (!eat(c, ':')) return false;
    skip_ws(c);
    if (!quota_member(c, name, q)) return false;

    skip_ws(c);
    if (eat(c, ',')) continue;
    if (eat(c, '}')) return true;
    return false;
  }
}

static bool read_quota_obj(cl_cur_t* c, cl_quota_t* q) {
  memset(q, 0, sizeof(*q));
  if (!eat(c, '{')) return false;
  if (!read_quota_members(c, q)) return false;
  return q->has_objects && q->has_bytes && q->has_objects_max && q->has_bytes_max;
}

static bool refuse_list(cl_list_t* out, char* why, size_t why_cap, const char* text) {
  cl_init(out);
  set_why(why, why_cap, text);
  return false;
}

bool cl_parse_list(const char* json, size_t len, cl_list_t* out, char* why, size_t why_cap) {
  if (out != NULL) cl_init(out);
  if (why != NULL && why_cap > 0) why[0] = '\0';
  if (out == NULL) return false;
  if (json == NULL || len == 0) return refuse_list(out, why, why_cap, kWhyEmpty);

  cl_cur_t c;
  cur_init(&c, json, len);
  skip_ws(&c);
  if (!eat(&c, '{')) return refuse_list(out, why, why_cap, kWhyShape);

  bool ok_seen = false;
  bool ok_value = false;
  bool list_seen = false;
  bool truncated = false;
  char fail_text[CL_WHY_MAX];
  fail_text[0] = '\0';

  for (;;) {
    skip_ws(&c);
    if (eat(&c, '}')) break;

    size_t off = 0;
    size_t nlen = 0;
    if (!read_raw_string(&c, &off, &nlen)) return refuse_list(out, why, why_cap, kWhyShape);
    char name[16];
    if (nlen >= sizeof(name)) return refuse_list(out, why, why_cap, kWhyShape);
    memcpy(name, c.s + off, nlen);
    name[nlen] = '\0';

    skip_ws(&c);
    if (!eat(&c, ':')) return refuse_list(out, why, why_cap, kWhyShape);
    skip_ws(&c);

    if (strcmp(name, "ok") == 0) {
      if (!read_bool(&c, &ok_value)) return refuse_list(out, why, why_cap, kWhyShape);
      ok_seen = true;
    } else if (strcmp(name, "message") == 0) {
      // 云端失败时那句话原样带回给调用方，比"格式不对"有用得多。
      bool ovf = false;
      size_t got = 0;
      if (!read_string(&c, fail_text, sizeof(fail_text), &got, &ovf)) {
        return refuse_list(out, why, why_cap, kWhyShape);
      }
    } else if (strcmp(name, "truncated") == 0) {
      if (!read_bool(&c, &truncated)) return refuse_list(out, why, why_cap, kWhyShape);
    } else if (strcmp(name, "objects") == 0) {
      if (list_seen) return refuse_list(out, why, why_cap, kWhyShape);
      list_seen = true;
      skip_ws(&c);
      if (!eat(&c, '[')) return refuse_list(out, why, why_cap, kWhyNoList);
      size_t idx = 0;
      for (;;) {
        skip_ws(&c);
        if (eat(&c, ']')) break;
        if (idx > 0 && !eat(&c, ',')) return refuse_list(out, why, why_cap, kWhyHalfEntry);
        skip_ws(&c);
        if (out->count >= CL_REMOTE_MAX) return refuse_list(out, why, why_cap, kWhyFull);
        const char* because = kWhyHalfEntry;
        if (!read_entry(&c, &out->items[out->count], &because)) {
          return refuse_list(out, why, why_cap, because);
        }
        ++out->count;
        ++idx;
      }
        } else if (strcmp(name, "quota") == 0) {
      if (read_literal(&c, "null")) {
        // "quota":null 当作这次没给配额
      } else if (at(&c) == '{') {
        cl_quota_t q;
        if (!read_quota_obj(&c, &q)) return refuse_list(out, why, why_cap, kWhyQuota);
        out->objects_used = q.objects;
        out->objects_max = q.objects_max;
        out->bytes_used = q.bytes;
        out->bytes_max = q.bytes_max;
        out->quota_known = true;
      } else {
        return refuse_list(out, why, why_cap, kWhyQuota);
      }
    } else if (!skip_value(&c)) {
      // count / server / now：一律跳过。count 和数组长度不一致是允许的，
      // 数组才是事实，绝不能拿 count 去分配或者截断。
      return refuse_list(out, why, why_cap, kWhyShape);
    }

    skip_ws(&c);
    if (eat(&c, ',')) continue;
    if (eat(&c, '}')) break;
    return refuse_list(out, why, why_cap, kWhyShape);
  }

  if (ok_seen && !ok_value) {
    return refuse_list(out, why, why_cap, fail_text[0] != '\0' ? fail_text : kWhyFailed);
  }
  if (!list_seen) return refuse_list(out, why, why_cap, kWhyNoList);
  // 截断的清单等于"云端少了那些对象"——板子会把自己那几份推上去、把别人的删掉。
  // 宁可整轮不做，也不能拿着半张清单去做决定。
  if (truncated) return refuse_list(out, why, why_cap, kWhyTruncated);
  return true;
}

const cl_remote_t* cl_find(const cl_list_t* l, const char* key, size_t len) {
  if (l == NULL || key == NULL || len == 0) return NULL;
  for (uint16_t i = 0; i < l->count && i < CL_REMOTE_MAX; ++i) {
    const cl_remote_t* r = &l->items[i];
    if (!r->used) continue;
    if (strlen(r->key) != len) continue;  // 比长度比 bytes 便宜，也避开 keys 里的 NUL
    if (memcmp(r->key, key, len) != 0) continue;
    return r;
  }
  return NULL;
}

size_t cl_encode_key(const char* key, size_t len, char* out, size_t cap) {
  if (out == NULL || cap == 0) return 0;
  out[0] = '\0';
  if (key == NULL || len == 0) return 0;

  size_t n = 0;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char ch = (unsigned char)key[i];
    char enc[3];
    size_t need = 1;
    if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
        ch == '-' || ch == '_' || ch == '.' || ch == '~') {
      enc[0] = (char)ch;
    } else {
      enc[0] = '%';
      enc[1] = kHexUpper[ch >> 4];
      enc[2] = kHexUpper[ch & 0x0f];
      need = 3;
    }
    if (n + need > cap - 1) {
      out[0] = '\0';  // 装不下就整条不要：半截 URL 比没有更危险
      return 0;
    }
    memcpy(out + n, enc, need);
    n += need;
  }
  out[n] = '\0';
  return n;
}

// ---------------------------------------------------------------------------
// 回包
// ---------------------------------------------------------------------------

// 在对象里找 "version"，只为 409 那一份用。不认识的字段跳过，因为 remote 里
// 是完整的 object_meta（key/hash/bytes/version/mtime/deleted 六件套）。
static int32_t version_in_object(cl_cur_t* c) {
  int32_t found = -1;
  if (!eat(c, '{')) return -1;
  for (;;) {
    skip_ws(c);
    if (eat(c, '}')) return found;

    size_t off = 0;
    size_t nlen = 0;
    if (!read_raw_string(c, &off, &nlen)) return -1;
    const bool is_version = (nlen == 7 && memcmp(c->s + off, "version", 7) == 0);

    skip_ws(c);
    if (!eat(c, ':')) return -1;
    skip_ws(c);

    if (is_version) {
      int32_t v = 0;
      if (!read_version(c, &v)) return -1;
      found = v;
    } else if (!skip_value(c)) {
      return -1;
    }

    skip_ws(c);
    if (eat(c, ',')) continue;
    if (eat(c, '}')) return found;
    return -1;
  }
}

int32_t cl_parse_remote_version(const char* json, size_t len) {
  if (json == NULL || len == 0) return -1;
  cl_cur_t c;
  cur_init(&c, json, len);
  skip_ws(&c);
  if (!eat(&c, '{')) return -1;

  for (;;) {
    skip_ws(&c);
    if (eat(&c, '}')) return -1;

    size_t off = 0;
    size_t nlen = 0;
    if (!read_raw_string(&c, &off, &nlen)) return -1;
    const bool is_remote = (nlen == 6 && memcmp(c.s + off, "remote", 6) == 0);

    skip_ws(&c);
    if (!eat(&c, ':')) return -1;
    skip_ws(&c);

    if (is_remote) {
      // remote 是 null 说明云端手上也没有这一条（删除的 409 就是这么回的）
      if (read_literal(&c, "null")) return -1;
      if (at(&c) != '{') return -1;
      return version_in_object(&c);
    }
    if (!skip_value(&c)) return -1;

    skip_ws(&c);
    if (eat(&c, ',')) continue;
    return -1;
  }
}

bool cl_parse_put_reply(const char* json, size_t len, int32_t* version, bool* unchanged, char* why,
                        size_t why_cap) {
  if (version != NULL) *version = 0;
  if (unchanged != NULL) *unchanged = false;
  if (why != NULL && why_cap > 0) why[0] = '\0';
  if (json == NULL || len == 0) return refuse_why(why, why_cap, kWhyEmpty);

  cl_cur_t c;
  cur_init(&c, json, len);
  skip_ws(&c);
  if (!eat(&c, '{')) return refuse_why(why, why_cap, kWhyShape);

  bool ok_seen = false;
  bool ok_value = false;
  bool ver_seen = false;
  int32_t ver = 0;
  bool unch = false;
  char fail_text[CL_WHY_MAX];
  fail_text[0] = '\0';

  for (;;) {
    skip_ws(&c);
    if (eat(&c, '}')) break;

    size_t off = 0;
    size_t nlen = 0;
    if (!read_raw_string(&c, &off, &nlen)) return refuse_why(why, why_cap, kWhyShape);
    char name[16];
    if (nlen >= sizeof(name)) return refuse_why(why, why_cap, kWhyShape);
    memcpy(name, c.s + off, nlen);
    name[nlen] = '\0';

    skip_ws(&c);
    if (!eat(&c, ':')) return refuse_why(why, why_cap, kWhyShape);
    skip_ws(&c);

    if (strcmp(name, "ok") == 0) {
      if (!read_bool(&c, &ok_value)) return refuse_why(why, why_cap, kWhyShape);
      ok_seen = true;
    } else if (strcmp(name, "version") == 0) {
      if (!read_version(&c, &ver)) return refuse_why(why, why_cap, kWhyBadVersion);
      ver_seen = true;
    } else if (strcmp(name, "unchanged") == 0) {
      // 只有"内容本来就和云端一样"时云端才带这个字段，缺省就是 false
      if (!read_literal(&c, "null") && !read_bool(&c, &unch)) {
        return refuse_why(why, why_cap, kWhyShape);
      }
    } else if (strcmp(name, "message") == 0) {
      bool ovf = false;
      size_t got = 0;
      if (!read_string(&c, fail_text, sizeof(fail_text), &got, &ovf)) {
        return refuse_why(why, why_cap, kWhyShape);
      }
    } else if (!skip_value(&c)) {
      // key / hash / bytes / quota：写成功时这些是给我们看的，不是判断依据
      return refuse_why(why, why_cap, kWhyShape);
    }

    skip_ws(&c);
    if (eat(&c, ',')) continue;
    if (eat(&c, '}')) break;
    return refuse_why(why, why_cap, kWhyShape);
  }

  if (!ok_seen) return refuse_why(why, why_cap, kWhyShape);
  if (!ok_value) return refuse_why(why, why_cap, fail_text[0] != '\0' ? fail_text : kWhyFailed);
  // 写成功却没有版本号：板上就没法记 base，下一次必然冲突。宁可当失败。
  if (!ver_seen) return refuse_why(why, why_cap, kWhyNoVersion);
  if (version != NULL) *version = ver;
  if (unchanged != NULL) *unchanged = unch;
  return true;
}

// ---------------------------------------------------------------------------
// 决定
// ---------------------------------------------------------------------------

uint8_t cl_plan(const sync_record_t* local, const cl_remote_t* remote) {
  // 云端这一条摊成 sync_record_t 的右半边，本地的原样搬进左半边，剩下的交给
  // sync_decide()。决定表只有那一份：这里再写一遍，两处迟早会对不上。
  sync_record_t r;
  memset(&r, 0, sizeof(r));
  r.used = true;

  if (local != NULL) {
    r.local_hash = local->local_hash;
    r.local_mtime = local->local_mtime;
    r.local_deleted = local->local_deleted;
    r.base_hash = local->base_hash;
    r.bytes = local->bytes;
    if (local->key[0] != '\0') copy_utf8(r.key, sizeof(r.key), local->key, strlen(local->key));
  }

  if (remote != NULL && remote->used) {
    r.remote_hash = remote->hash;
    r.remote_mtime = remote->mtime;
    r.remote_deleted = remote->deleted;
    // 云端给的正文大小比本地更权威（拉下来的时候要用它显示进度）
    if (!remote->deleted && remote->bytes > 0) r.bytes = remote->bytes;
    if (r.key[0] == '\0' && remote->key[0] != '\0') {
      copy_utf8(r.key, sizeof(r.key), remote->key, strlen(remote->key));
    }
  }

  return (uint8_t)sync_decide(&r);
}

// ---------------------------------------------------------------------------
// 配额
// ---------------------------------------------------------------------------

bool cl_parse_quota(const char* json, size_t len, uint32_t* objects_used, uint32_t* objects_max,
                    uint64_t* bytes_used, uint64_t* bytes_max) {
  if (objects_used != NULL) *objects_used = 0;
  if (objects_max != NULL) *objects_max = 0;
  if (bytes_used != NULL) *bytes_used = 0;
  if (bytes_max != NULL) *bytes_max = 0;
  if (json == NULL || len == 0) return false;

  cl_cur_t c;
  cur_init(&c, json, len);
  skip_ws(&c);
  if (!eat(&c, '{')) return false;

  // 两种形状都认：GET /api/v1/quota 的平铺，和 413/507 把配额塞在 "quota" 里的。
  cl_quota_t nested;
  memset(&nested, 0, sizeof(nested));
  bool have_nested = false;
  cl_quota_t flat;
  memset(&flat, 0, sizeof(flat));

  for (;;) {
    skip_ws(&c);
    if (eat(&c, '}')) break;

    size_t off = 0;
    size_t nlen = 0;
    if (!read_raw_string(&c, &off, &nlen)) return false;
    char name[16];
    if (nlen >= sizeof(name)) return false;
    memcpy(name, c.s + off, nlen);
    name[nlen] = '\0';

    skip_ws(&c);
    if (!eat(&c, ':')) return false;
    skip_ws(&c);

    if (strcmp(name, "quota") == 0 && at(&c) == '{') {
      have_nested = true;
      if (!read_quota_obj(&c, &nested)) return false;
    } else if (!quota_member(&c, name, &flat)) {
      return false;
    }

    skip_ws(&c);
    if (eat(&c, ',')) continue;
    if (eat(&c, '}')) break;
    return false;
  }

  const cl_quota_t* use = have_nested ? &nested : &flat;
  if (!use->has_objects || !use->has_bytes || !use->has_objects_max || !use->has_bytes_max) {
    return false;
  }
  if (objects_used != NULL) *objects_used = use->objects;
  if (objects_max != NULL) *objects_max = use->objects_max;
  if (bytes_used != NULL) *bytes_used = use->bytes;
  if (bytes_max != NULL) *bytes_max = use->bytes_max;
  return true;
}
