#include "backup_core.h"

#include <stdio.h>
#include <string.h>

static const char* const kStatusNames[] = {"ok",     "format", "version", "entries", "name",
                                    "value",  "hash",   "state",   "size"};

static const char kStatusText[][64] = {
    "成功",
    "这不是一块板子的备份（开头不对）",
    "备份的格式版本不认识",
    "条目数对不上（写了一半？）",
    "备份里有个名字不合法",
    "某一条的长度超出上限",
    "某一条的校验对不上（内容被改过或没写完）",
    "备份状态不对",
    "备份比缓冲区大",
};

static const char* const kActionNames[] = {"skip", "add", "overwrite"};


// 十六进制解码只认小写和大写两种，长度不对就当格式错误——不做"尽量读"。
static bool hex32(const char* s, size_t len, uint32_t* out) {
  if (len != 8) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < len; ++i) {
    const char c = s[i];
    unsigned d;
    if (c >= '0' && c <= '9') {
      d = (unsigned)(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      d = (unsigned)(c - 'a') + 10u;
    } else if (c >= 'A' && c <= 'F') {
      d = (unsigned)(c - 'A') + 10u;
    } else {
      return false;
    }
    v = (v << 4) | d;
  }
  *out = v;
  return true;
}

static bool num32(const char* s, size_t len, uint32_t* out) {
  if (len == 0 || len > 10) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < len; ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10u + (uint32_t)(s[i] - '0');
  }
  *out = v;
  return true;
}

// 一行三字段 `key value` / `key value` 的容器：返回下一个空格的跨度。
typedef struct {
  size_t at;
  size_t len;
} field_t;

static bool split_on(const char* line, size_t len, size_t* pos, char sep, field_t* f) {
  if (*pos > len) return false;
  size_t start = *pos;
  while (*pos < len && line[*pos] != sep) ++*pos;
  f->at = start;
  f->len = *pos - start;
  if (*pos < len) ++*pos;  // 吃掉分隔符
  return true;
}

static bool next_field(const char* line, size_t len, size_t* pos, field_t* f) {
  return split_on(line, len, pos, ' ', f);
}

static bool next_pipe(const char* line, size_t len, size_t* pos, field_t* f) {
  return split_on(line, len, pos, '|', f);
}

static bool copy_name(char* dst, size_t cap, const char* src, size_t len) {
  if (len == 0 || len > cap - 1) return false;
  memcpy(dst, src, len);
  dst[len] = '\0';
  return true;
}

void bk_init(bk_archive_t* a) {
  if (a == NULL) return;
  memset(a, 0, sizeof(*a));
}

const char* bk_status_name(bk_status_t s) {
  const unsigned i = (unsigned)s;
  if (i >= sizeof(kStatusNames) / sizeof(kStatusNames[0])) return "?";
  return kStatusNames[i];
}

const char* bk_status_text(bk_status_t s) {
  const unsigned i = (unsigned)s;
  if (i >= sizeof(kStatusText) / sizeof(kStatusText[0])) return kStatusText[0];
  return kStatusText[i];
}

const char* bk_action_name(bk_action_t a) {
  const unsigned i = (unsigned)a;
  if (i >= sizeof(kActionNames) / sizeof(kActionNames[0])) return "?";
  return kActionNames[i];
}

bool bk_name_ok(const char* name, size_t len) {
  if (name == NULL || len == 0 || len > BK_NAME_MAX) return false;
  // 规则必须与 storage_core 的 storage_name_valid 完全一致，不能更窄：
  // 备份里装不下的名字，在恢复时会被悄悄丢掉，而"少了一个对象"这件事
  // 只有到用的时候才会发现。曾经用 "@" 命名的同步冲突存档就是这样丢的。
  if (name[0] == '.' || name[0] == '/') return false;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = (unsigned char)name[i];
    if (c == '/' || c == '\\') return false;
    if (c == '.' && name[i + 1] == '.') return false;
    if (c < 0x20 || c > 0x7E) return false;
    if (c == ' ' || c == '*') return false;
  }
  return true;
}

uint32_t bk_hash(const char* data, size_t len) {
  // FNV-1a 32：和 workspace_core 用的是同一个函数，所以一条记录在导出前后
  // 与工作区索引里的哈希可以直接比较。
  uint32_t h = 2166136261u;
  if (data == NULL) return h;
  for (size_t i = 0; i < len; ++i) {
    h ^= (uint8_t)data[i];
    h *= 16777619u;
  }
  return h;
}

bool bk_entry_add(bk_archive_t* a, const char* name, size_t len, uint32_t bytes, uint32_t hash,
                  size_t at, bk_status_t* st) {
  if (st != NULL) *st = BK_OK;
  if (a == NULL || name == NULL) {
    if (st != NULL) *st = BK_ERR_STATE;
    return false;
  }
  if (!bk_name_ok(name, len)) {
    if (st != NULL) *st = BK_ERR_NAME;
    return false;
  }
  if (bytes > BK_VALUE_MAX) {
    if (st != NULL) *st = BK_ERR_VALUE;
    return false;
  }
  if (bk_find(a, name, len) != NULL) {
    if (st != NULL) *st = BK_ERR_STATE;  // 同一个名字两次：导出逻辑有 bug
    return false;
  }
  for (int i = 0; i < BK_MAX_ENTRIES; ++i) {
    if (a->entries[i].used) continue;
    bk_entry_t* e = &a->entries[i];
    memset(e, 0, sizeof(*e));
    e->used = true;
    copy_name(e->name, sizeof(e->name), name, len);
    e->bytes = bytes;
    e->hash = hash;
    e->at = at;
    if (a->count < BK_MAX_ENTRIES) ++a->count;
    a->total_bytes += bytes;
    return true;
  }
  if (st != NULL) *st = BK_ERR_ENTRIES;
  return false;
}

const bk_entry_t* bk_find(const bk_archive_t* a, const char* name, size_t len) {
  if (a == NULL || name == NULL) return NULL;
  for (int i = 0; i < BK_MAX_ENTRIES; ++i) {
    if (!a->entries[i].used) continue;
    if (strlen(a->entries[i].name) == len && memcmp(a->entries[i].name, name, len) == 0) {
      return &a->entries[i];
    }
  }
  return NULL;
}

size_t bk_serialize(const bk_archive_t* a, const char* const* values, const uint32_t* lengths,
                    char* out, size_t cap) {
  if (out == NULL || cap == 0) return 0;
  out[0] = '\0';
  if (a == NULL || values == NULL || lengths == NULL) return 0;

  // 头先写进一个本地缓冲：snprintf 会把超长内容截断着写进调用方的缓冲区，而
  // "iflytek-backup/" 这半行如果留在那里，看起来就像一个只有头的备份。
  char head_buf[192];
  const int head = snprintf(head_buf, sizeof(head_buf),
                            "%s\ncreated %lu\nboard %s\nentries %u\nbytes %lu\n",
                            BK_MAGIC, (unsigned long)a->created,
                            a->board[0] != '\0' ? a->board : "esp32",
                            (unsigned)a->count, (unsigned long)a->total_bytes);
  if (head < 0 || (size_t)head >= sizeof(head_buf) || (size_t)head >= cap) return 0;
  size_t used = 0;
  memcpy(out, head_buf, (size_t)head);
  used = (size_t)head;

  for (int i = 0; i < BK_MAX_ENTRIES; ++i) {
    const bk_entry_t* e = &a->entries[i];
    if (!e->used) continue;
    // `B|名字|字节数|哈希\n` 然后恰好 `字节数` 个原始字节然后一个换行。多一个换行
    // 是为了让人用文本编辑器看这份文件时，值不会和下一个标签黏在一起。
    const int line = snprintf(out + used, cap - used, "B|%s|%lu|%08lx\n", e->name,
                              (unsigned long)lengths[i], (unsigned long)e->hash);
    if (line < 0 || used + (size_t)line >= cap) {
      out[0] = '\0';
      return 0;
    }
    used += (size_t)line;
    if (used + lengths[i] + 1 >= cap) {
      out[0] = '\0';
      return 0;
    }
    if (lengths[i] > 0) memcpy(out + used, values[i], lengths[i]);
    used += lengths[i];
    out[used++] = '\n';
  }
  out[used] = '\0';
  return used;
}

bk_status_t bk_parse(const char* text, size_t len, bk_archive_t* a, char* why, size_t why_cap) {
  if (why != NULL && why_cap > 0) why[0] = '\0';
  if (a == NULL) return BK_ERR_STATE;
  bk_init(a);
  if (text == NULL || len == 0) {
    if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", "备份是空的");
    return BK_ERR_FORMAT;
  }

  const size_t magic_len = strlen(BK_MAGIC);
  if (len < magic_len + 1 || memcmp(text, BK_MAGIC, magic_len) != 0 ||
      (text[magic_len] != '\n' && text[magic_len] != '\r')) {
    if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", bk_status_text(BK_ERR_FORMAT));
    return BK_ERR_FORMAT;
  }

  size_t pos = magic_len;
  while (pos < len && text[pos] != '\n') ++pos;
  if (pos < len) ++pos;

  uint32_t declared_entries = 0;
  uint32_t declared_bytes = 0;
  bool have_entries = false;

  // 头：一直读到以 `B|` 开头的行为止。头里出现不认识的键就跳过——备份来自更新的
  // 固件时，多一个字段不该让整份备份作废。
  while (pos < len) {
    if (len - pos >= 2 && text[pos] == 'B' && text[pos + 1] == '|') break;
    size_t end = pos;
    while (end < len && text[end] != '\n') ++end;
    const char* line = text + pos;
    size_t line_len = end - pos;
    if (line_len > 0 && line[line_len - 1] == '\r') --line_len;
    size_t cursor = 0;
    field_t key;
    field_t value;
    if (next_field(line, line_len, &cursor, &key) && next_field(line, line_len, &cursor, &value)) {
      if (key.len == 7 && memcmp(line + key.at, "created", 7) == 0) {
        num32(line + value.at, value.len, &a->created);
      } else if (key.len == 5 && memcmp(line + key.at, "board", 5) == 0) {
        copy_name(a->board, sizeof(a->board), line + value.at,
                  value.len > BK_BOARD_MAX ? BK_BOARD_MAX : value.len);
      } else if (key.len == 7 && memcmp(line + key.at, "entries", 7) == 0) {
        if (!num32(line + value.at, value.len, &declared_entries)) {
          if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", "条目数不是数字");
          return BK_ERR_FORMAT;
        }
        have_entries = true;
      } else if (key.len == 5 && memcmp(line + key.at, "bytes", 5) == 0) {
        num32(line + value.at, value.len, &declared_bytes);
      }
    }
    pos = end < len ? end + 1 : len;
  }
  if (!have_entries) {
    if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", "备份头里没有条目数");
    return BK_ERR_FORMAT;
  }
  if (declared_entries > BK_MAX_ENTRIES) {
    if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", bk_status_text(BK_ERR_ENTRIES));
    return BK_ERR_ENTRIES;
  }

  // 条目：长度先行，值按字节数原样拷贝，值之后必须有一个换行。
  while (pos < len && a->count < declared_entries) {
    if (len - pos < 2 || text[pos] != 'B' || text[pos + 1] != '|') break;
    size_t end = pos;
    while (end < len && text[end] != '\n') ++end;
    if (end >= len) {
      if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", bk_status_text(BK_ERR_FORMAT));
      bk_init(a);
      return BK_ERR_FORMAT;
    }
    const char* line = text + pos + 2;
    const size_t line_len = end - (pos + 2);
    size_t cursor = 0;
    field_t f_name;
    field_t f_bytes;
    field_t f_hash;
    if (!next_pipe(line, line_len, &cursor, &f_name) ||
        !next_pipe(line, line_len, &cursor, &f_bytes) ||
        !next_pipe(line, line_len, &cursor, &f_hash)) {
      if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", "条目头字段不够");
      bk_init(a);
      return BK_ERR_FORMAT;
    }
    uint32_t bytes = 0;
    uint32_t hash = 0;
    if (!num32(line + f_bytes.at, f_bytes.len, &bytes) ||
        !hex32(line + f_hash.at, f_hash.len, &hash)) {
      if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", "条目的长度或校验不是数字");
      bk_init(a);
      return BK_ERR_FORMAT;
    }
    const size_t value_at = end + 1;
    if (value_at + bytes + 1 > len) {
      if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", "备份到这里就断了（值不完整）");
      bk_init(a);
      return BK_ERR_FORMAT;
    }
    if (bk_hash(text + value_at, bytes) != hash) {
      if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", bk_status_text(BK_ERR_HASH));
      bk_init(a);
      return BK_ERR_HASH;
    }
    bk_status_t st = BK_OK;
    if (!bk_entry_add(a, line + f_name.at, f_name.len, bytes, hash, value_at, &st)) {
      if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", bk_status_text(st));
      bk_init(a);
      return st;
    }
    pos = value_at + bytes + 1;  // 值后面那个换行
  }

  if (a->count != declared_entries) {
    if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", bk_status_text(BK_ERR_ENTRIES));
    bk_init(a);
    return BK_ERR_ENTRIES;
  }
  if (declared_bytes != 0 && declared_bytes != a->total_bytes) {
    if (why != NULL && why_cap > 0) snprintf(why, why_cap, "%s", "总字节数和条目对不上");
    bk_init(a);
    return BK_ERR_ENTRIES;
  }
  return BK_OK;
}

bool bk_value(const bk_archive_t* a, const char* text, size_t len, size_t index,
              const char** out, size_t* outLen) {
  if (a == NULL || text == NULL || index >= (size_t)a->count || out == NULL || outLen == NULL) {
    return false;
  }
  const bk_entry_t* e = &a->entries[index];
  if (!e->used || e->at + e->bytes > len) return false;
  *out = text + e->at;
  *outLen = e->bytes;
  return true;
}

bk_action_t bk_decide(bool exists, uint32_t existing_hash, uint32_t archive_hash) {
  if (!exists) return BK_ADD;
  return existing_hash == archive_hash ? BK_SKIP : BK_OVERWRITE;
}

void bk_plan_begin(bk_plan_t* p) {
  if (p == NULL) return;
  memset(p, 0, sizeof(*p));
}

void bk_plan_note(bk_plan_t* p, bk_action_t action) {
  if (p == NULL) return;
  switch (action) {
    case BK_ADD: ++p->add; break;
    case BK_OVERWRITE: ++p->overwrite; break;
    case BK_SKIP: ++p->skip; break;
    default: ++p->refused; break;
  }
}
