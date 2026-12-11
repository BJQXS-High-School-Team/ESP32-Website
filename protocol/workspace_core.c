// 工作区核心：纯逻辑，无堆、无 IO、无时钟。
#include "workspace_core.h"

#include <string.h>

// ------------------------------------------------------------------ 小工具

static bool is_lower(char c) { return c >= 'a' && c <= 'z'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_alnum(char c) { return is_lower(c) || is_digit(c); }

static char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static bool contains_ci(const char* hay, size_t hay_len, const char* needle, size_t needle_len) {
  if (needle_len == 0 || needle_len > hay_len) return false;
  for (size_t i = 0; i + needle_len <= hay_len; ++i) {
    size_t j = 0;
    while (j < needle_len && lower_ascii(hay[i + j]) == lower_ascii(needle[j])) ++j;
    if (j == needle_len) return true;
  }
  return false;
}

static void copy_field(char* dst, size_t cap, const char* src, size_t len) {
  if (dst == NULL || cap == 0) return;
  if (len >= cap) {
    len = cap - 1;
    // 退到字符边界：把半个汉字写进标题，页面上就是一个替换符。
    while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) --len;
  }
  if (src != NULL) memcpy(dst, src, len);
  dst[len] = '\0';
}

static void set_why(char* why, size_t cap, const char* text) {
  if (why != NULL && cap > 0) copy_field(why, cap, text, strlen(text));
}

uint32_t ws_hash(const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; ++i) {
    h ^= p[i];
    h *= 16777619u;
  }
  return h;
}

// ------------------------------------------------------------------ 文案

const char* ws_status_name(ws_status_t st) {
  switch (st) {
    case WS_OK: return "ok";
    case WS_ERR_FULL: return "full";
    case WS_ERR_EXISTS: return "exists";
    case WS_ERR_NOT_FOUND: return "not_found";
    case WS_ERR_INVALID: return "invalid";
    case WS_ERR_PATH: return "path";
    case WS_ERR_VERSION: return "version";
    case WS_ERR_FILES: return "files";
    case WS_ERR_TOO_BIG: return "too_big";
    case WS_ERR_STATE: return "state";
  }
  return "unknown";
}

const char* ws_status_text(ws_status_t st) {
  switch (st) {
    case WS_OK: return "好";
    case WS_ERR_FULL: return "项目已经用满 4 个，先删一个";
    case WS_ERR_EXISTS: return "同名的已经有了";
    case WS_ERR_NOT_FOUND: return "没找到";
    case WS_ERR_INVALID: return "参数不合法";
    case WS_ERR_PATH: return "路径不合法：不能有 ..、不能以 / 开头，每段只能是字母数字和 . _ -";
    case WS_ERR_VERSION: return "没有这个版本";
    case WS_ERR_FILES: return "这个项目的文件已经满 24 个";
    case WS_ERR_TOO_BIG: return "内容太大，装不下";
    case WS_ERR_STATE: return "索引坏了";
  }
  return "说不清的错误";
}

const char* ws_patch_name(ws_patch_t r) {
  switch (r) {
    case WS_PATCH_OK: return "ok";
    case WS_PATCH_NOT_FOUND: return "not_found";
    case WS_PATCH_AMBIGUOUS: return "ambiguous";
    case WS_PATCH_EMPTY: return "empty";
    case WS_PATCH_TOO_BIG: return "too_big";
  }
  return "unknown";
}

const char* ws_patch_text(ws_patch_t r) {
  switch (r) {
    case WS_PATCH_OK: return "改好了";
    case WS_PATCH_NOT_FOUND: return "文件里找不到这段原文，先读一遍再改";
    case WS_PATCH_AMBIGUOUS: return "这段原文出现了不止一处，多给几行上下文让它只出现一次";
    case WS_PATCH_EMPTY: return "要替换的原文是空的";
    case WS_PATCH_TOO_BIG: return "改完会超出这个文件的上限";
  }
  return "说不清的错误";
}

// ------------------------------------------------------------------ 校验

bool ws_project_name_ok(const char* name, size_t len) {
  if (name == NULL || len == 0 || len > WS_NAME_MAX) return false;
  if (!is_lower(name[0])) return false;
  for (size_t i = 0; i < len; ++i) {
    if (!is_alnum(name[i]) && name[i] != '-') return false;
  }
  return name[len - 1] != '-';
}

bool ws_path_ok(const char* path, size_t len) {
  if (path == NULL || len == 0 || len > WS_PATH_MAX) return false;
  if (path[0] == '/') return false;
  size_t seg = 0;
  for (size_t i = 0; i < len; ++i) {
    const char c = path[i];
    if (c == '/') {
      if (seg == 0) return false;  // 空段（开头或连续的 '//'）
      seg = 0;
      if (i + 1 == len) return false;  // 结尾的 '/'
      continue;
    }
    const bool ok = is_lower(c) || is_digit(c) || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' ||
                    c == '-';
    if (!ok) return false;
    if (++seg > WS_SEG_MAX) return false;
    if (c == '.' && seg == 1) {
      if (i + 1 == len || path[i + 1] == '/') return false;  // 段就是 "."
      if (i + 2 <= len && path[i + 1] == '.' && (i + 2 == len || path[i + 2] == '/')) return false;
    }
  }
  return seg > 0;
}

// 一条清单行。返回 1 = 文件行且合法，0 = 空行或格式头（跳过），-1 = 坏行。
static int manifest_line(const char* s, size_t n, ws_file_t* f, uint32_t max_bytes) {
  if (n == 0) return 0;
  if (n == 2 && s[0] == 'v' && s[1] == '1') return 0;
  const char* bar = (const char*)memchr(s, '|', n);
  if (bar == NULL) return -1;
  const size_t path_len = (size_t)(bar - s);
  if (!ws_path_ok(s, path_len)) return -1;
  // 路径里不能出现 '|'，否则 split 出来的就不是三个字段（ws_path_ok 已经挡住）。
  const char* h = bar + 1;
  const char* sep = (const char*)memchr(h, '|', n - (size_t)(h - s));
  if (sep == NULL) return -1;

  const size_t hex_len = (size_t)(sep - h);
  if (hex_len == 0 || hex_len > 8) return -1;
  uint32_t hash = 0;
  for (size_t i = 0; i < hex_len; ++i) {
    const char ch = h[i];
    uint32_t v;
    if (ch >= '0' && ch <= '9') {
      v = (uint32_t)(ch - '0');
    } else if (ch >= 'a' && ch <= 'f') {
      v = (uint32_t)(ch - 'a' + 10);
    } else if (ch >= 'A' && ch <= 'F') {
      v = (uint32_t)(ch - 'A' + 10);
    } else {
      return -1;
    }
    hash = (hash << 4) | v;
  }
  if (hash == 0) return -1;

  const char* num = sep + 1;
  const size_t num_len = n - (size_t)(num - s);
  if (num_len == 0 || num_len > 10) return -1;
  uint64_t bytes = 0;
  for (size_t i = 0; i < num_len; ++i) {
    const char ch = num[i];
    if (ch < '0' || ch > '9') return -1;
    bytes = bytes * 10u + (uint64_t)(ch - '0');
    if (bytes > (uint64_t)max_bytes) return -1;
  }

  memset(f, 0, sizeof(*f));
  f->used = true;
  memcpy(f->path, s, path_len);
  f->path[path_len] = '\0';
  f->hash = hash;
  f->bytes = (uint32_t)bytes;
  return 1;
}

int ws_manifest_parse(const char* text, size_t len, ws_file_t* out, int max_files,
                      uint32_t max_bytes) {
  if (text == NULL || out == NULL || max_files <= 0) return -1;
  int count = 0;
  size_t line = 0;
  while (line < len) {
    size_t end = line;
    while (end < len && text[end] != '\n') ++end;
    ws_file_t one;
    const int r = manifest_line(text + line, end - line, &one, max_bytes);
    if (r < 0) return -1;
    if (r > 0) {
      if (count >= max_files) return -1;
      for (int i = 0; i < count; ++i) {
        if (strcmp(out[i].path, one.path) == 0) return -1;  // 同路径两行
      }
      out[count++] = one;
    }
    line = end + 1;
  }
  return count;
}

int ws_manifest_lookup(const char* text, size_t len, const char* path, size_t path_len,
                       uint32_t* hash, uint32_t* bytes) {
  if (text == NULL || path == NULL) return -1;
  size_t line = 0;
  while (line < len) {
    size_t end = line;
    while (end < len && text[end] != '\n') ++end;
    ws_file_t one;
    const int r = manifest_line(text + line, end - line, &one, 0xFFFFFFFFu);
    if (r < 0) return -1;
    if (r > 0 && strlen(one.path) == path_len && memcmp(one.path, path, path_len) == 0) {
      if (hash != NULL) *hash = one.hash;
      if (bytes != NULL) *bytes = one.bytes;
      return 1;
    }
    line = end + 1;
  }
  return 0;
}

bool ws_manifest_has_hash(const char* text, size_t len, uint32_t hash) {
  if (text == NULL || hash == 0) return false;
  size_t line = 0;
  while (line < len) {
    size_t end = line;
    while (end < len && text[end] != '\n') ++end;
    ws_file_t one;
    if (manifest_line(text + line, end - line, &one, 0xFFFFFFFFu) > 0 && one.hash == hash) {
      return true;
    }
    line = end + 1;
  }
  return false;
}

const char* ws_content_type(const char* path, size_t len) {
  static const struct {
    const char* ext;
    const char* type;
  } kTypes[] = {
      {".html", "text/html; charset=utf-8"},
      {".htm", "text/html; charset=utf-8"},
      {".css", "text/css; charset=utf-8"},
      {".js", "application/javascript; charset=utf-8"},
      {".mjs", "application/javascript; charset=utf-8"},
      {".json", "application/json; charset=utf-8"},
      {".svg", "image/svg+xml"},
      {".md", "text/markdown; charset=utf-8"},
      {".txt", "text/plain; charset=utf-8"},
      {".xml", "application/xml; charset=utf-8"},
      {".csv", "text/csv; charset=utf-8"},
      {".png", "image/png"},
      {".jpg", "image/jpeg"},
      {".jpeg", "image/jpeg"},
      {".gif", "image/gif"},
      {".webp", "image/webp"},
      {".ico", "image/x-icon"},
      {".woff2", "font/woff2"},
  };
  if (path == NULL) return "application/octet-stream";
  for (size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); ++i) {
    const size_t el = strlen(kTypes[i].ext);
    if (len > el) {
      size_t j = 0;
      while (j < el && lower_ascii(path[len - el + j]) == kTypes[i].ext[j]) ++j;
      if (j == el) return kTypes[i].type;
    }
  }
  // 认不出来就按二进制流给：把一个来路不明的文件当 html 返回，
  // 等于让它在门户的来源下执行。
  return "application/octet-stream";
}

// ------------------------------------------------------------------ 项目

void ws_init(ws_state_t* s) {
  if (s != NULL) memset(s, 0, sizeof(*s));
}

int ws_find(const ws_state_t* s, const char* name, size_t len) {
  if (s == NULL || name == NULL || len == 0 || len > WS_NAME_MAX) return -1;
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    if (!s->items[i].used) continue;
    if (strlen(s->items[i].name) == len && memcmp(s->items[i].name, name, len) == 0) return i;
  }
  return -1;
}

int ws_count(const ws_state_t* s) {
  int n = 0;
  if (s == NULL) return 0;
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    if (s->items[i].used) ++n;
  }
  return n;
}

int ws_create(ws_state_t* s, const char* name, size_t len, const char* title, size_t title_len,
              uint32_t now, char* why, size_t why_cap) {
  if (why != NULL && why_cap > 0) why[0] = '\0';
  if (s == NULL) return -1;
  if (!ws_project_name_ok(name, len)) {
    set_why(why, why_cap, "项目名只能是小写字母、数字和 -，1-20 字节，不能以 - 结尾");
    return -1;
  }
  if (ws_find(s, name, len) >= 0) {
    set_why(why, why_cap, "项目已存在");
    return -1;
  }
  int slot = -1;
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    if (!s->items[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    set_why(why, why_cap, "项目已满（4 个）");
    return -1;
  }
  ws_project_t* p = &s->items[slot];
  memset(p, 0, sizeof(*p));
  p->used = true;
  copy_field(p->name, sizeof(p->name), name, len);
  if (title != NULL && title_len > 0) {
    copy_field(p->title, sizeof(p->title), title, title_len);
  } else {
    copy_field(p->title, sizeof(p->title), name, len);
  }
  copy_field(p->root, sizeof(p->root), "index.html", 10);
  p->created = now;
  p->updated = now;
  return slot;
}

ws_status_t ws_set_title(ws_project_t* p, const char* title, size_t len) {
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  if (title == NULL || len == 0 || len > WS_TITLE_MAX) return WS_ERR_INVALID;
  copy_field(p->title, sizeof(p->title), title, len);
  return WS_OK;
}

ws_status_t ws_set_root(ws_project_t* p, const char* root, size_t len) {
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  if (!ws_path_ok(root, len)) return WS_ERR_PATH;
  copy_field(p->root, sizeof(p->root), root, len);
  return WS_OK;
}

ws_status_t ws_remove(ws_state_t* s, const char* name, size_t len) {
  if (s == NULL || name == NULL) return WS_ERR_INVALID;
  const int i = ws_find(s, name, len);
  if (i < 0) return WS_ERR_NOT_FOUND;
  memset(&s->items[i], 0, sizeof(s->items[i]));
  return WS_OK;
}

// ------------------------------------------------------------------ 文件

int ws_file_find(const ws_project_t* p, const char* path, size_t len) {
  if (p == NULL || !p->used || path == NULL || len == 0 || len > WS_PATH_MAX) return -1;
  for (int i = 0; i < WS_MAX_FILES; ++i) {
    if (!p->files[i].used) continue;
    if (strlen(p->files[i].path) == len && memcmp(p->files[i].path, path, len) == 0) return i;
  }
  return -1;
}

uint32_t ws_project_bytes(const ws_project_t* p) {
  uint32_t total = 0;
  if (p == NULL) return 0;
  for (int i = 0; i < WS_MAX_FILES; ++i) {
    if (p->files[i].used) total += p->files[i].bytes;
  }
  return total;
}

ws_status_t ws_file_put(ws_project_t* p, const char* path, size_t len, uint32_t bytes, uint32_t hash,
                        uint32_t now, bool* changed) {
  if (changed != NULL) *changed = false;
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  if (!ws_path_ok(path, len)) return WS_ERR_PATH;
  int slot = ws_file_find(p, path, len);
  if (slot < 0) {
    for (int i = 0; i < WS_MAX_FILES; ++i) {
      if (!p->files[i].used) {
        slot = i;
        break;
      }
    }
    if (slot < 0) return WS_ERR_FILES;
    memset(&p->files[slot], 0, sizeof(p->files[slot]));
    p->files[slot].used = true;
    copy_field(p->files[slot].path, sizeof(p->files[slot].path), path, len);
    p->files[slot].bytes = bytes;
    p->files[slot].hash = hash;
    p->files[slot].mtime = now;
    p->updated = now;
    if (changed != NULL) *changed = true;
    return WS_OK;
  }
  if (p->files[slot].bytes == bytes && p->files[slot].hash == hash) {
    // 一模一样：不刷新 mtime，否则"什么都没改的保存"会让版本表看起来一直在动。
    return WS_OK;
  }
  p->files[slot].bytes = bytes;
  p->files[slot].hash = hash;
  p->files[slot].mtime = now;
  p->updated = now;
  if (changed != NULL) *changed = true;
  return WS_OK;
}

ws_status_t ws_file_remove(ws_project_t* p, const char* path, size_t len) {
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  const int i = ws_file_find(p, path, len);
  if (i < 0) return WS_ERR_NOT_FOUND;
  memset(&p->files[i], 0, sizeof(p->files[i]));
  return WS_OK;
}

ws_status_t ws_file_rename(ws_project_t* p, const char* from, size_t from_len, const char* to,
                           size_t to_len) {
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  const int i = ws_file_find(p, from, from_len);
  if (i < 0) return WS_ERR_NOT_FOUND;
  if (!ws_path_ok(to, to_len)) return WS_ERR_PATH;
  if (ws_file_find(p, to, to_len) >= 0) return WS_ERR_EXISTS;
  copy_field(p->files[i].path, sizeof(p->files[i].path), to, to_len);
  return WS_OK;
}

size_t ws_search(const ws_state_t* s, const char* needle, size_t len, ws_hit_t* out, size_t cap) {
  if (s == NULL) return 0;
  size_t found = 0;
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    const ws_project_t* p = &s->items[i];
    if (!p->used) continue;
    for (int f = 0; f < WS_MAX_FILES; ++f) {
      if (!p->files[f].used) continue;
      const size_t plen = strlen(p->files[f].path);
      if (len > 0 && !contains_ci(p->files[f].path, plen, needle, len)) continue;
      if (out != NULL && found < cap) {
        copy_field(out[found].project, sizeof(out[found].project), p->name, strlen(p->name));
        copy_field(out[found].path, sizeof(out[found].path), p->files[f].path, plen);
        out[found].hits = 1;
      }
      ++found;
    }
  }
  return found;
}

// ------------------------------------------------------------------ 补丁

size_t ws_patch_count(const char* text, size_t len, const char* find, size_t find_len) {
  if (text == NULL || find == NULL || find_len == 0 || find_len > len) return 0;
  size_t n = 0;
  for (size_t i = 0; i + find_len <= len; ++i) {
    if (memcmp(text + i, find, find_len) == 0) ++n;
  }
  return n;
}

ws_patch_t ws_patch_apply(const char* text, size_t len, const char* find, size_t find_len,
                          const char* repl, size_t repl_len, char* out, size_t cap,
                          size_t* out_len, size_t* hits) {
  if (out_len != NULL) *out_len = 0;
  if (hits != NULL) *hits = 0;
  if (text == NULL || find == NULL || out == NULL || cap == 0) return WS_PATCH_TOO_BIG;
  if (find_len == 0) return WS_PATCH_EMPTY;
  const size_t found = ws_patch_count(text, len, find, find_len);
  if (hits != NULL) *hits = found;
  if (found == 0) return WS_PATCH_NOT_FOUND;
  if (found > 1) return WS_PATCH_AMBIGUOUS;
  if (repl == NULL) repl_len = 0;
  size_t at = 0;
  while (at + find_len <= len && memcmp(text + at, find, find_len) != 0) ++at;
  const size_t total = len - find_len + repl_len;
  if (total + 1 > cap) return WS_PATCH_TOO_BIG;
  memcpy(out, text, at);
  if (repl_len > 0) memcpy(out + at, repl, repl_len);
  const size_t tail_at = at + find_len;
  memcpy(out + at + repl_len, text + tail_at, len - tail_at);
  out[total] = '\0';
  if (out_len != NULL) *out_len = total;
  return WS_PATCH_OK;
}

// ------------------------------------------------------------------ 版本

int ws_version_find(const ws_project_t* p, const char* id, size_t len) {
  if (p == NULL || !p->used || id == NULL || len == 0 || len > WS_VERSION_MAX) return -1;
  for (int i = 0; i < WS_MAX_VERSIONS; ++i) {
    if (!p->versions[i].used) continue;
    if (strlen(p->versions[i].id) == len && memcmp(p->versions[i].id, id, len) == 0) return i;
  }
  return -1;
}

static bool version_id_ok(const char* id, size_t len) {
  if (id == NULL || len == 0 || len > WS_VERSION_MAX) return false;
  for (size_t i = 0; i < len; ++i) {
    if (!is_alnum(id[i])) return false;
  }
  return true;
}

ws_status_t ws_version_add(ws_project_t* p, const char* label, size_t label_len, const char* id,
                           size_t id_len, uint32_t now) {
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  if (!version_id_ok(id, id_len)) return WS_ERR_INVALID;
  if (ws_version_find(p, id, id_len) >= 0) return WS_ERR_EXISTS;
  int slot = -1;
  for (int i = 0; i < WS_MAX_VERSIONS; ++i) {
    if (!p->versions[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    // 满了要顶掉一份，但绝不能顶掉正在线上的那份——那等于悄悄下线一个应用。
    int victim = -1;
    const size_t pub_len = strlen(p->published);
    for (int i = 0; i < WS_MAX_VERSIONS; ++i) {
      if (!p->versions[i].used) continue;
      if (pub_len > 0 && strlen(p->versions[i].id) == pub_len &&
          memcmp(p->published, p->versions[i].id, pub_len) == 0) {
        continue;
      }
      victim = i;
      break;
    }
    if (victim < 0) return WS_ERR_FULL;
    memset(&p->versions[victim], 0, sizeof(p->versions[victim]));
    slot = victim;
  }
  ws_version_t* v = &p->versions[slot];
  memset(v, 0, sizeof(*v));
  v->used = true;
  copy_field(v->id, sizeof(v->id), id, id_len);
  if (label != NULL && label_len > 0) copy_field(v->label, sizeof(v->label), label, label_len);
  v->created = now;
  uint16_t files = 0;
  for (int i = 0; i < WS_MAX_FILES; ++i) {
    if (p->files[i].used) ++files;
  }
  v->files = files;
  v->bytes = ws_project_bytes(p);
  // 重新数一遍：顶掉旧版本时如果靠 ++/-- 记账，迟早会和表里的实际条数不一致。
  uint16_t live = 0;
  for (int i = 0; i < WS_MAX_VERSIONS; ++i) {
    if (p->versions[i].used) ++live;
  }
  p->version_count = live;
  return WS_OK;
}

ws_status_t ws_publish(ws_project_t* p, const char* id, size_t len) {
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  if (len == 0) {
    // 下线不是"回到没发布过"：留一个标记，否则 readPublished 会把草稿
    // 当成线上内容继续发给所有人。
    copy_field(p->published, sizeof(p->published), WS_OFFLINE_MARK, 1);
    return WS_OK;
  }
  if (ws_version_find(p, id, len) < 0) return WS_ERR_VERSION;
  copy_field(p->published, sizeof(p->published), id, len);
  return WS_OK;
}

ws_status_t ws_unpublish(ws_project_t* p) {
  if (p == NULL || !p->used) return WS_ERR_NOT_FOUND;
  copy_field(p->published, sizeof(p->published), WS_OFFLINE_MARK, 1);
  return WS_OK;
}

bool ws_published_offline(const ws_project_t* p) {
  return p != NULL && p->published[0] == WS_OFFLINE_MARK[0] && p->published[1] == '\0';
}

// ------------------------------------------------------------------ 落盘

static size_t put_str(char* out, size_t cap, size_t at, const char* s) {
  const size_t n = strlen(s);
  if (at + n < cap) memcpy(out + at, s, n);
  return at + n;
}

static size_t put_uint(char* out, size_t cap, size_t at, unsigned long v) {
  char buf[16];
  size_t n = 0;
  if (v == 0) {
    buf[n++] = '0';
  } else {
    char rev[16];
    size_t r = 0;
    while (v > 0 && r < sizeof(rev)) {
      rev[r++] = (char)('0' + (v % 10));
      v /= 10;
    }
    while (r > 0) buf[n++] = rev[--r];
  }
  if (at + n < cap) memcpy(out + at, buf, n);
  return at + n;
}

static size_t count_lines(const ws_state_t* s) {
  size_t lines = 0;
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    const ws_project_t* p = &s->items[i];
    if (!p->used) continue;
    ++lines;
    for (int f = 0; f < WS_MAX_FILES; ++f) {
      if (p->files[f].used) ++lines;
    }
    for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
      if (p->versions[v].used) ++lines;
    }
  }
  return lines;
}

size_t ws_serialize(const ws_state_t* s, char* out, size_t cap) {
  if (s == NULL || out == NULL || cap == 0) return 0;
  out[0] = '\0';
  size_t at = 0;
  at = put_str(out, cap, at, "ws1|");
  at = put_uint(out, cap, at, (unsigned long)count_lines(s));
  at = put_str(out, cap, at, "\n");
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    const ws_project_t* p = &s->items[i];
    if (!p->used) continue;
    at = put_str(out, cap, at, "P|");
    at = put_str(out, cap, at, p->name);
    at = put_str(out, cap, at, "|");
    at = put_str(out, cap, at, p->root);
    at = put_str(out, cap, at, "|");
    at = put_str(out, cap, at, p->published);
    at = put_str(out, cap, at, "|");
    at = put_uint(out, cap, at, p->created);
    at = put_str(out, cap, at, "|");
    at = put_uint(out, cap, at, p->updated);
    // 标题放最后：里面有 '|' 也不会打乱前面的字段。
    at = put_str(out, cap, at, "|");
    at = put_str(out, cap, at, p->title);
    at = put_str(out, cap, at, "\n");
    for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
      if (!p->versions[v].used) continue;
      at = put_str(out, cap, at, "V|");
      at = put_str(out, cap, at, p->versions[v].id);
      at = put_str(out, cap, at, "|");
      at = put_uint(out, cap, at, p->versions[v].created);
      at = put_str(out, cap, at, "|");
      at = put_uint(out, cap, at, p->versions[v].files);
      at = put_str(out, cap, at, "|");
      at = put_uint(out, cap, at, p->versions[v].bytes);
      at = put_str(out, cap, at, "|");
      at = put_str(out, cap, at, p->versions[v].label);
      at = put_str(out, cap, at, "\n");
    }
    for (int f = 0; f < WS_MAX_FILES; ++f) {
      if (!p->files[f].used) continue;
      at = put_str(out, cap, at, "F|");
      at = put_str(out, cap, at, p->files[f].path);
      at = put_str(out, cap, at, "|");
      at = put_uint(out, cap, at, p->files[f].bytes);
      at = put_str(out, cap, at, "|");
      at = put_uint(out, cap, at, p->files[f].mtime);
      at = put_str(out, cap, at, "|");
      at = put_uint(out, cap, at, p->files[f].hash);
      at = put_str(out, cap, at, "\n");
    }
  }
  if (at + 1 > cap) {
    out[0] = '\0';
    return 0;  // 写不下就什么都不留，别留下半截索引
  }
  // 成功也留个结尾：调用者是按长度落盘的，不需要这个 0，但同一份缓冲区
  // 一旦被当字符串用（String(buf)、strlen、日志里 %s），没有它就是读出界。
  // wf_serialize / kb_serialize 一直这么做，这里补齐，三个序列化器一个规矩。
  out[at] = '\0';
  return at;
}

// 一行的切片：起点 + 长度。一行不可能比 WS_INDEX_MAX 长，所以 size_t 够。
typedef struct {
  size_t at;
  size_t len;
} span_t;

static size_t next_line(const char* text, size_t len, size_t at, size_t* line_end) {
  size_t i = at;
  while (i < len && text[i] != '\n') ++i;
  size_t end = i;
  if (end > at && text[end - 1] == '\r') --end;
  *line_end = end;
  return i < len ? i + 1 : i;
}

// 按 '|' 切 [at,end)。返回真实段数（可能大于 max，这时只填了前 max 段，
// 调用方必须先比较段数再读 fields）。
static size_t split_spans(const char* text, size_t at, size_t end, span_t* spans, size_t max) {
  size_t n = 0;
  size_t start = at;
  for (size_t i = at; i <= end; ++i) {
    if (i == end || text[i] == '|') {
      if (n < max) {
        spans[n].at = start;
        spans[n].len = i - start;
      }
      ++n;
      start = i + 1;
    }
  }
  return n;
}

static uint32_t span_uint(const char* text, span_t s) {
  uint32_t v = 0;
  for (size_t i = 0; i < s.len; ++i) {
    const char c = text[s.at + i];
    if (c < '0' || c > '9') break;
    v = v * 10u + (uint32_t)(c - '0');
  }
  return v;
}

ws_status_t ws_parse(const char* text, size_t len, ws_state_t* out, char* why, size_t why_cap) {
  if (why != NULL && why_cap > 0) why[0] = '\0';
  if (out == NULL) return WS_ERR_INVALID;
  ws_init(out);
  if (text == NULL || len == 0) {
    set_why(why, why_cap, "空的索引");
    return WS_ERR_STATE;
  }
  // 每个写入者都在每行末尾写 \n，所以一份写完的文件必然以 \n 结尾。不以此为准
  // 的话，截断在最后一行中间的文件会被当成"记录少一条"的合法索引收下——断电时
  // 正好会留下这种文件，而调用者看不出少了东西。
  if (text[len - 1] != '\n') {
    set_why(why, why_cap, "索引最后一行没写完（写到一半断电？）");
    return WS_ERR_STATE;
  }
  size_t line_end = 0;
  size_t next = next_line(text, len, 0, &line_end);
  if (line_end < 4 || memcmp(text, "ws1|", 4) != 0) {
    set_why(why, why_cap, "不是工作区索引");
    return WS_ERR_STATE;
  }
  if (line_end <= 4) {
    // "ws1|" 后面一个数字都没有：不是"零个项目"，是头部被截断了。
    set_why(why, why_cap, "头部行没有项目数");
    return WS_ERR_STATE;
  }
  unsigned long declared = 0;
  for (size_t i = 4; i < line_end; ++i) {
    if (text[i] < '0' || text[i] > '9') {
      set_why(why, why_cap, "头部行数不是数字");
      return WS_ERR_STATE;
    }
    declared = declared * 10 + (unsigned long)(text[i] - '0');
  }
  ws_project_t* cur = NULL;
  unsigned long seen = 0;
  size_t at = next;
  while (at < len) {
    size_t line_end2 = 0;
    const size_t after = next_line(text, len, at, &line_end2);
    if (line_end2 == at) {
      at = after;
      continue;
    }
    ++seen;
    const char kind = text[at];
    const size_t body = at + 2;
    if (line_end2 <= body) {
      set_why(why, why_cap, "空记录");
      goto bad;
    }
    if (kind == 'P') {
      span_t f[6];
      const size_t n = split_spans(text, body, line_end2, f, 6);
      if (n < 6) {
        set_why(why, why_cap, "项目行字段数不对");
        goto bad;
      }
      int slot = -1;
      for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
        if (!out->items[i].used) {
          slot = i;
          break;
        }
      }
      if (slot < 0) {
        set_why(why, why_cap, "项目比上限多");
        goto bad;
      }
      cur = &out->items[slot];
      memset(cur, 0, sizeof(*cur));
      cur->used = true;
      copy_field(cur->name, sizeof(cur->name), text + f[0].at, f[0].len);
      copy_field(cur->root, sizeof(cur->root), text + f[1].at, f[1].len);
      copy_field(cur->published, sizeof(cur->published), text + f[2].at, f[2].len);
      cur->created = span_uint(text, f[3]);
      cur->updated = span_uint(text, f[4]);
      // 标题是最后一个字段，所以它到行尾为止——标题里有 '|' 也不会被切开。
      copy_field(cur->title, sizeof(cur->title), text + f[5].at, line_end2 - f[5].at);
    } else if (kind == 'V' && cur != NULL) {
      span_t f[5];
      const size_t n = split_spans(text, body, line_end2, f, 5);
      if (n < 5) {
        set_why(why, why_cap, "版本行字段数不对");
        goto bad;
      }
      int slot = -1;
      for (int i = 0; i < WS_MAX_VERSIONS; ++i) {
        if (!cur->versions[i].used) {
          slot = i;
          break;
        }
      }
      if (slot < 0) {
        set_why(why, why_cap, "版本比上限多");
        goto bad;
      }
      ws_version_t* v = &cur->versions[slot];
      memset(v, 0, sizeof(*v));
      v->used = true;
      copy_field(v->id, sizeof(v->id), text + f[0].at, f[0].len);
      v->created = span_uint(text, f[1]);
      v->files = (uint16_t)span_uint(text, f[2]);
      v->bytes = span_uint(text, f[3]);
      copy_field(v->label, sizeof(v->label), text + f[4].at, line_end2 - f[4].at);
      ++cur->version_count;
    } else if (kind == 'F' && cur != NULL) {
      span_t f[4];
      const size_t n = split_spans(text, body, line_end2, f, 4);
      if (n < 4) {
        set_why(why, why_cap, "文件行字段数不对");
        goto bad;
      }
      int slot = -1;
      for (int i = 0; i < WS_MAX_FILES; ++i) {
        if (!cur->files[i].used) {
          slot = i;
          break;
        }
      }
      if (slot < 0) {
        set_why(why, why_cap, "文件比上限多");
        goto bad;
      }
      ws_file_t* file = &cur->files[slot];
      memset(file, 0, sizeof(*file));
      file->used = true;
      copy_field(file->path, sizeof(file->path), text + f[0].at, f[0].len);
      file->bytes = span_uint(text, f[1]);
      file->mtime = span_uint(text, f[2]);
      file->hash = span_uint(text, f[3]);
    } else {
      set_why(why, why_cap, "不认识的记录类型");
      goto bad;
    }
    at = after;
  }
  if (seen != declared) {
    set_why(why, why_cap, "行数对不上（写了一半？）");
    goto bad;
  }
  return WS_OK;

bad:
  // 半截的东西比没有更危险：调用方会以为读到了什么。
  ws_init(out);
  return WS_ERR_STATE;
}
