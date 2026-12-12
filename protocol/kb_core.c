#include "kb_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ------------------------------ 小工具 ------------------------------

static void copy_field(char* dst, size_t cap, const char* src, size_t len) {
  if (dst == NULL || cap == 0) return;
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  // 截断时不要把一个汉字砍成半个：半截的 UTF-8 在页面上是乱码，
  // 而"标题短一个字节"没人看得出来。
  while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) --len;
  if (len >= cap) {
    len = cap - 1;
    while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) --len;
  }
  memcpy(dst, src, len);
  dst[len] = '\0';
}

static size_t append_str(char* out, size_t cap, size_t used, const char* text) {
  const size_t len = strlen(text);
  if (used >= cap || len >= cap - used) return cap;
  memcpy(out + used, text, len);
  return used + len;
}

static size_t append_uint(char* out, size_t cap, size_t used, unsigned long value) {
  char buf[12];
  snprintf(buf, sizeof(buf), "%lu", value);
  return append_str(out, cap, used, buf);
}

// ------------------------------ 状态表 ------------------------------

void kb_init(kb_state_t* s) { memset(s, 0, sizeof(*s)); }

const char* kb_status_name(kb_status_t st) {
  switch (st) {
    case KB_OK: return "ok";
    case KB_ERR_FULL: return "full";
    case KB_ERR_EXISTS: return "exists";
    case KB_ERR_NOT_FOUND: return "not-found";
    case KB_ERR_INVALID: return "invalid";
    case KB_ERR_TOO_BIG: return "too-big";
    case KB_ERR_CHUNKS: return "chunks";
    case KB_ERR_STATE: return "state";
  }
  return "unknown";
}

const char* kb_status_text(kb_status_t st) {
  switch (st) {
    case KB_OK: return "可以了";
    case KB_ERR_FULL: return "知识库满了（16 个文档），先删掉一个";
    case KB_ERR_EXISTS: return "这个文档已经在库里了";
    case KB_ERR_NOT_FOUND: return "没有这个文档";
    case KB_ERR_INVALID: return "参数不合法";
    case KB_ERR_TOO_BIG: return "文档太大（单篇 256 KB，分块 4 KB）";
    case KB_ERR_CHUNKS: return "分块满了（96 块），先删掉一些文档";
    case KB_ERR_STATE: return "索引读不回来（写了一半？）";
  }
  return "未知状态";
}

const char* kb_type_name(kb_type_t t) {
  switch (t) {
    case KB_TYPE_TEXT: return "text";
    case KB_TYPE_MARKDOWN: return "md";
    case KB_TYPE_JSON: return "json";
    case KB_TYPE_PDF: return "pdf";
    case KB_TYPE_DOCX: return "docx";
    case KB_TYPE_IMAGE: return "img";
    case KB_TYPE_HTML: return "html";
    default: return "text";
  }
}

static bool equals_ci(const char* a, const char* b, size_t len) {
  if (strlen(b) != len) return false;
  for (size_t i = 0; i < len; ++i) {
    char x = a[i];
    char y = b[i];
    if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
    if (x != y) return false;
  }
  return true;
}

kb_type_t kb_type_from_name(const char* name, size_t len) {
  for (int t = 0; t < KB_TYPE_COUNT; ++t) {
    if (equals_ci(name, kb_type_name((kb_type_t)(t)), len)) {
      return (kb_type_t)(t);
    }
  }
  // 后缀猜一下：调用方常常只有文件名。
  if (len > 3) {
    const char* ext = name + len - 3;
    if (equals_ci(ext, "pdf", 3)) return KB_TYPE_PDF;
    if (equals_ci(ext, "png", 3) || equals_ci(ext, "jpg", 3)) return KB_TYPE_IMAGE;
  }
  if (len > 4) {
    const char* ext = name + len - 4;
    if (equals_ci(ext, "docx", 4)) return KB_TYPE_DOCX;
    if (equals_ci(ext, "html", 4)) return KB_TYPE_HTML;
  }
  if (len > 2) {
    const char* ext = name + len - 2;
    if (equals_ci(ext, "md", 2)) return KB_TYPE_MARKDOWN;
  }
  if (len > 4 && equals_ci(name + len - 4, "json", 4)) return KB_TYPE_JSON;
  return KB_TYPE_TEXT;
}

const char* kb_type_mime(kb_type_t t) {
  switch (t) {
    case KB_TYPE_TEXT: return "text/plain; charset=utf-8";
    case KB_TYPE_MARKDOWN: return "text/markdown; charset=utf-8";
    case KB_TYPE_JSON: return "application/json; charset=utf-8";
    case KB_TYPE_PDF: return "application/pdf";
    case KB_TYPE_DOCX: return "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
    case KB_TYPE_IMAGE: return "application/octet-stream";
    case KB_TYPE_HTML: return "text/html; charset=utf-8";
    default: return "text/plain; charset=utf-8";
  }
}

bool kb_id_ok(const char* id, size_t len) {
  if (id == NULL || len < 6 || len > KB_ID_MAX) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = id[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (!ok) return false;
  }
  return true;
}

int kb_doc_find(const kb_state_t* s, const char* id) {
  if (s == NULL || id == NULL) return -1;
  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    if (s->docs[i].used && strcmp(s->docs[i].id, id) == 0) return i;
  }
  return -1;
}

int kb_doc_count(const kb_state_t* s) {
  if (s == NULL) return 0;
  int n = 0;
  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    if (s->docs[i].used) ++n;
  }
  return n;
}

uint32_t kb_doc_chunks_bytes(const kb_state_t* s, int doc) {
  if (s == NULL || doc < 0 || doc >= KB_MAX_DOCS) return 0;
  uint32_t total = 0;
  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    if (s->chunks[i].used && s->chunks[i].doc == doc) total += s->chunks[i].bytes;
  }
  return total;
}

static void why_set(char* why, size_t cap, const char* text) {
  if (why == NULL || cap == 0) return;
  copy_field(why, cap, text, strlen(text));
}

kb_status_t kb_doc_add(kb_state_t* s, const char* id, const char* title, kb_type_t type,
                       uint32_t bytes, uint32_t mtime, char* why, size_t why_cap) {
  if (s == NULL || id == NULL) {
    why_set(why, why_cap, "参数不合法");
    return KB_ERR_INVALID;
  }
  if (!kb_id_ok(id, strlen(id))) {
    why_set(why, why_cap, "文档 id 要是 6-12 位小写字母或数字");
    return KB_ERR_INVALID;
  }
  if (bytes > KB_DOC_BYTES) {
    why_set(why, why_cap, kb_status_text(KB_ERR_TOO_BIG));
    return KB_ERR_TOO_BIG;
  }
  const int existing = kb_doc_find(s, id);
  if (existing >= 0) {
    why_set(why, why_cap, kb_status_text(KB_ERR_EXISTS));
    return KB_ERR_EXISTS;
  }
  int slot = -1;
  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    if (!s->docs[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    why_set(why, why_cap, kb_status_text(KB_ERR_FULL));
    return KB_ERR_FULL;
  }
  kb_doc_t* doc = &s->docs[slot];
  memset(doc, 0, sizeof(*doc));
  doc->used = true;
  copy_field(doc->id, sizeof(doc->id), id, strlen(id));
  copy_field(doc->title, sizeof(doc->title), title != NULL ? title : "", title != NULL ? strlen(title) : 0);
  if (doc->title[0] == '\0') copy_field(doc->title, sizeof(doc->title), "未命名文档", strlen("未命名文档"));
  doc->type = (uint8_t)(type < KB_TYPE_COUNT ? type : KB_TYPE_TEXT);
  doc->bytes = bytes;
  doc->mtime = mtime;
  doc->chunks = 0;
  s->total_bytes += bytes;
  return KB_OK;
}

kb_status_t kb_doc_remove(kb_state_t* s, const char* id) {
  if (s == NULL || id == NULL) return KB_ERR_INVALID;
  const int doc = kb_doc_find(s, id);
  if (doc < 0) return KB_ERR_NOT_FOUND;
  // 块一起删。留下的死块会让下一次检索引用一个不存在的文档——
  // 这正是"读回来比没存更糟"的那类错误。
  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    if (s->chunks[i].used && s->chunks[i].doc == doc) memset(&s->chunks[i], 0, sizeof(s->chunks[i]));
  }
  if (s->docs[doc].bytes <= s->total_bytes) {
    s->total_bytes -= s->docs[doc].bytes;
  } else {
    s->total_bytes = 0;
  }
  memset(&s->docs[doc], 0, sizeof(s->docs[doc]));
  return KB_OK;
}

kb_status_t kb_doc_touch(kb_state_t* s, const char* id, uint32_t bytes, uint32_t mtime) {
  if (s == NULL || id == NULL) return KB_ERR_INVALID;
  const int doc = kb_doc_find(s, id);
  if (doc < 0) return KB_ERR_NOT_FOUND;
  if (bytes > KB_DOC_BYTES) return KB_ERR_TOO_BIG;
  kb_doc_t* d = &s->docs[doc];
  if (bytes >= d->bytes) {
    s->total_bytes += bytes - d->bytes;
  } else {
    s->total_bytes -= d->bytes - bytes;
  }
  d->bytes = bytes;
  d->mtime = mtime;
  return KB_OK;
}

kb_status_t kb_chunk_add(kb_state_t* s, int doc, uint32_t offset, uint32_t bytes, uint16_t tokens,
                         char* why, size_t why_cap) {
  if (s == NULL || doc < 0 || doc >= KB_MAX_DOCS || !s->docs[doc].used) {
    why_set(why, why_cap, kb_status_text(KB_ERR_NOT_FOUND));
    return KB_ERR_NOT_FOUND;
  }
  if (bytes == 0 || bytes > KB_CHUNK_BYTES) {
    why_set(why, why_cap, kb_status_text(KB_ERR_TOO_BIG));
    return KB_ERR_TOO_BIG;
  }
  int slot = -1;
  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    if (!s->chunks[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    why_set(why, why_cap, kb_status_text(KB_ERR_CHUNKS));
    return KB_ERR_CHUNKS;
  }
  kb_chunk_t* c = &s->chunks[slot];
  c->used = true;
  c->doc = (uint8_t)(doc);
  c->offset = offset;
  c->bytes = bytes;
  c->tokens = tokens;
  s->docs[doc].chunks = (uint16_t)(s->docs[doc].chunks + 1);
  return KB_OK;
}

int kb_chunk_at(const kb_state_t* s, int doc, int n) {
  if (s == NULL || doc < 0 || doc >= KB_MAX_DOCS || n < 0) return -1;
  int seen = 0;
  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    if (s->chunks[i].used && s->chunks[i].doc == doc) {
      if (seen == n) return i;
      ++seen;
    }
  }
  return -1;
}

// ------------------------------ 切词 ------------------------------

// UTF-8 首字节决定这个字符占几个字节。非法首字节按 1 字节跳过：
// 切词扫的是用户上传的正文，不能因为一个坏字节就死循环。
static size_t utf8_len(unsigned char lead) {
  if (lead < 0x80) return 1;
  if ((lead & 0xE0) == 0xC0) return 2;
  if ((lead & 0xF0) == 0xE0) return 3;
  if ((lead & 0xF8) == 0xF0) return 4;
  return 1;
}

static bool ascii_word_char(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

// 回调式扫描：每个词调一次 emit。这样"数词"和"存词"、"比对查询词"共用一套规则，
// 三处规则不一致会变成"BM25 说命中了，正文里却搜不到"。
typedef void (*term_fn)(void* ctx, const char* term, size_t len);

static void scan_terms(const char* text, size_t len, term_fn emit, void* ctx) {
  if (text == NULL) return;
  size_t i = 0;
  char word[KB_TERM_MAX + 1];
  size_t wordLen = 0;
  char prev[5];  // 上一个汉字（UTF-8 最多 4 字节）
  size_t prevLen = 0;

  while (i < len) {
    const unsigned char c = (unsigned char)(text[i]);
    if (c < 0x80) {
      prevLen = 0;  // ASCII 打断汉字串：bigram 不跨语言
      if (ascii_word_char(c)) {
        if (wordLen < KB_TERM_MAX) word[wordLen++] = lower_ascii((char)(c));
        ++i;
        continue;
      }
      if (wordLen >= 2) emit(ctx, word, wordLen);
      wordLen = 0;
      ++i;
      continue;
    }
    if (wordLen >= 2) emit(ctx, word, wordLen);
    wordLen = 0;
    const size_t clen = utf8_len(c);
    if (i + clen > len) break;  // 结尾截断的半个汉字，丢掉
    if (prevLen > 0 && prevLen + clen <= KB_TERM_MAX) {
      char bigram[KB_TERM_MAX + 1];
      memcpy(bigram, prev, prevLen);
      memcpy(bigram + prevLen, text + i, clen);
      emit(ctx, bigram, prevLen + clen);
    }
    memcpy(prev, text + i, clen);
    prevLen = clen;
    i += clen;
  }
  if (wordLen >= 2) emit(ctx, word, wordLen);
}

typedef struct {
  kb_term_t* out;
  size_t cap;
  size_t count;
} TokenSink;

static void emit_token(void* ctx, const char* term, size_t len) {
  TokenSink* sink = (TokenSink*)(ctx);
  if (sink->count >= sink->cap) return;
  kb_term_t* t = &sink->out[sink->count];
  if (len > KB_TERM_MAX) len = KB_TERM_MAX;
  memcpy(t->term, term, len);
  t->term[len] = '\0';
  t->len = (uint8_t)(len);
  ++sink->count;
}

size_t kb_tokenize(const char* text, size_t len, kb_term_t* out, size_t cap) {
  TokenSink sink = {out, cap, 0};
  scan_terms(text, len, emit_token, &sink);
  return sink.count;
}

static void count_token(void* ctx, const char* term, size_t len) {
  (void)term;
  (void)len;
  ++*(uint32_t*)(ctx);
}

uint32_t kb_count_tokens(const char* text, size_t len) {
  uint32_t n = 0;
  scan_terms(text, len, count_token, &n);
  return n;
}

typedef struct {
  const kb_term_t* terms;
  size_t count;
  uint16_t* counts;
  size_t matched;
} MatchSink;

static void match_token(void* ctx, const char* term, size_t len) {
  MatchSink* m = (MatchSink*)(ctx);
  for (size_t i = 0; i < m->count; ++i) {
    if (m->terms[i].len != len) continue;
    if (memcmp(m->terms[i].term, term, len) != 0) continue;
    if (m->counts[i] < 0xFFFF) ++m->counts[i];
    return;
  }
}

// 单个汉字没法用 bigram 表达（"堆"只有一个字），可是用户就是这么问的。
// 这种词直接在原文里找字节：索引仍然是 bigram，查询时才特判，代价只有几个 memcmp。
static bool single_char_term(const kb_term_t* t) {
  if (t == NULL || t->len < 2) return false;
  const unsigned char lead = (unsigned char)t->term[0];
  if (lead < 0x80) return false;
  return utf8_len(lead) == t->len;
}

static uint16_t count_substring(const char* text, size_t len, const kb_term_t* term) {
  uint32_t hits = 0;
  const size_t n = term->len;
  if (text == NULL || n == 0 || len < n) return 0;
  for (size_t i = 0; i + n <= len; ++i) {
    if (memcmp(text + i, term->term, n) == 0) {
      ++hits;
      // 同一个字连续出现（"堆堆"）算两次命中，但别让一个复读机文本把计数打满
      if (hits >= 0xFFFF) break;
    }
  }
  return (uint16_t)hits;
}

size_t kb_count_terms(const char* text, size_t len, const kb_term_t* terms, size_t term_count,
                      uint16_t* counts) {
  if (terms == NULL || counts == NULL || term_count == 0) return 0;
  for (size_t i = 0; i < term_count; ++i) counts[i] = 0;

  MatchSink m = {terms, term_count, counts, 0};
  scan_terms(text, len, match_token, &m);

  for (size_t i = 0; i < term_count; ++i) {
    if (single_char_term(&terms[i])) counts[i] = count_substring(text, len, &terms[i]);
    if (counts[i] > 0) ++m.matched;
  }
  return m.matched;
}

// 查询里孤零零的一个汉字也要能查（"堆"）。索引侧仍然只有 bigram，所以这里单独
// 把"只有一个字的汉字串"补成词——只影响查询，不改变索引，也不给"的"这类字建词项。
static size_t query_singles(const char* text, size_t len, kb_term_t* out, size_t cap,
                            size_t used) {
  size_t i = 0;
  char run[8];
  size_t runLen = 0;
  size_t runChars = 0;
  while (i < len && used < cap) {
    const unsigned char c = (unsigned char)text[i];
    const size_t clen = utf8_len(c);
    if (c < 0x80 || i + clen > len) {
      if (runChars == 1 && runLen > 0) {
        memcpy(out[used].term, run, runLen);
        out[used].term[runLen] = '\0';
        out[used].len = (uint8_t)runLen;
        ++used;
      }
      runLen = 0;
      runChars = 0;
      ++i;
      continue;
    }
    if (runLen + clen <= sizeof(run) - 1) {
      memcpy(run + runLen, text + i, clen);
      runLen += clen;
      ++runChars;
    }
    i += clen;
  }
  if (runChars == 1 && runLen > 0 && used < cap) {
    memcpy(out[used].term, run, runLen);
    out[used].term[runLen] = '\0';
    out[used].len = (uint8_t)runLen;
    ++used;
  }
  return used;
}

size_t kb_query_terms(const char* query, size_t len, kb_term_t* out, size_t cap) {
  if (out == NULL || cap == 0) return 0;
  if (cap > KB_TERMS_MAX) cap = KB_TERMS_MAX;
  kb_term_t raw[64];
  const size_t n = kb_tokenize(query, len, raw, sizeof(raw) / sizeof(raw[0]));
  size_t used = 0;
  for (size_t i = 0; i < n && used < cap; ++i) {
    bool dup = false;
    for (size_t k = 0; k < used; ++k) {
      if (out[k].len == raw[i].len && memcmp(out[k].term, raw[i].term, raw[i].len) == 0) {
        dup = true;
        break;
      }
    }
    if (!dup) out[used++] = raw[i];
  }
  // 单字补在最后：bigram 更能说明查询在问什么，单字是兜底
  const size_t withSingles = query_singles(query, len, out, cap, used);
  if (withSingles > used) {
    // 补进来的单字也要去重（"堆 堆"）
    size_t dedup = used;
    for (size_t i = used; i < withSingles; ++i) {
      bool dup = false;
      for (size_t k = 0; k < dedup; ++k) {
        if (out[k].len == out[i].len && memcmp(out[k].term, out[i].term, out[i].len) == 0) {
          dup = true;
          break;
        }
      }
      if (!dup) out[dedup++] = out[i];
    }
    used = dedup;
  }
  return used;
}

// ------------------------------ BM25 ------------------------------

float kb_idf(float n_docs, float df) {
  if (n_docs <= 0.0f) return 0.0f;
  if (df < 0.0f) df = 0.0f;
  if (df > n_docs) df = n_docs;
  // +1 在 log 里面：出现在每个文档里的词 idf 也只会趋近 0，不会变负。
  return logf(1.0f + (n_docs - df + 0.5f) / (df + 0.5f));
}

float kb_bm25(float tf, float dl, float avgdl, float idf) {
  if (tf <= 0.0f || idf <= 0.0f) return 0.0f;
  const float k1 = 1.2f;
  const float b = 0.75f;
  if (avgdl <= 0.0f) avgdl = 1.0f;
  const float norm = 1.0f - b + b * (dl / avgdl);
  return idf * (tf * (k1 + 1.0f)) / (tf + k1 * norm);
}

bool kb_hits_push(kb_hit_t* hits, size_t* count, size_t cap, uint8_t doc, uint16_t chunk,
                  float score, uint16_t hits_matched) {
  if (hits == NULL || count == NULL || cap == 0) return false;
  if (*count >= cap && hits[cap - 1].score >= score) return false;
  size_t at = *count < cap ? *count : cap - 1;
  while (at > 0 && hits[at - 1].score < score) {
    if (at < cap) hits[at] = hits[at - 1];
    --at;
  }
  hits[at].doc = doc;
  hits[at].chunk = chunk;
  hits[at].score = score;
  hits[at].hits = hits_matched;
  if (*count < cap) ++*count;
  return true;
}

// ------------------------------ 序列化 ------------------------------

typedef struct {
  size_t at;
  size_t len;
} kb_span_t;

// 按 `|` 切一行。返回字段数（最多 max），最后一个字段吃到行尾——
// 标题里的 `|` 因此不会把后面的字段挤错位。
static size_t kb_split(const char* line, size_t len, kb_span_t* out, size_t max) {
  size_t n = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len; ++i) {
    if (i == len || line[i] == '|') {
      if (n + 1 == max) {
        out[n].at = start;
        out[n].len = len - start;
        return n + 1;
      }
      if (n < max) {
        out[n].at = start;
        out[n].len = i - start;
        ++n;
      }
      start = i + 1;
    }
  }
  return n;
}

static unsigned long kb_num(const char* line, kb_span_t span) {
  unsigned long value = 0;
  for (size_t i = 0; i < span.len; ++i) {
    const char c = line[span.at + i];
    if (c < '0' || c > '9') return value;
    value = value * 10 + (unsigned long)(c - '0');
    if (value > 0xFFFFFFFFul) return 0xFFFFFFFFul;
  }
  return value;
}

size_t kb_serialize(const kb_state_t* s, char* out, size_t cap) {
  if (s == NULL || out == NULL || cap < 8) return 0;
  size_t used = 0;
  out[0] = '\0';

  size_t lines = 0;
  bool alternate = false;
  uint8_t dense[KB_MAX_DOCS];
  memset(dense, UINT8_MAX, sizeof(dense));
  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    if (!s->docs[i].used) continue;
    if (s->docs[i].bank > 1) return 0;
    alternate |= s->docs[i].bank != 0;
    dense[i] = (uint8_t)lines++;
  }
  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    if (s->chunks[i].used) ++lines;
  }

  used = append_str(out, cap, used, alternate ? "kb2|" : "kb1|");
  used = append_uint(out, cap, used, (unsigned long)(lines));
  used = append_str(out, cap, used, "\n");

  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    const kb_doc_t* d = &s->docs[i];
    if (!d->used) continue;
    used = append_str(out, cap, used, "D|");
    used = append_str(out, cap, used, d->id);
    used = append_str(out, cap, used, "|");
    used = append_uint(out, cap, used, d->type);
    used = append_str(out, cap, used, "|");
    used = append_uint(out, cap, used, d->chunks);
    used = append_str(out, cap, used, "|");
    used = append_uint(out, cap, used, d->bytes);
    used = append_str(out, cap, used, "|");
    used = append_uint(out, cap, used, d->mtime);
    used = append_str(out, cap, used, "|");
    if (alternate) {
      used = append_uint(out, cap, used, d->bank);
      used = append_str(out, cap, used, "|");
    }
    used = append_str(out, cap, used, d->title);
    used = append_str(out, cap, used, "\n");
  }

  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    const kb_chunk_t* c = &s->chunks[i];
    if (!c->used) continue;
    if (c->doc >= KB_MAX_DOCS || dense[c->doc] == UINT8_MAX) return 0;
    used = append_str(out, cap, used, "C|");
    used = append_uint(out, cap, used, dense[c->doc]);
    used = append_str(out, cap, used, "|");
    used = append_uint(out, cap, used, c->offset);
    used = append_str(out, cap, used, "|");
    used = append_uint(out, cap, used, c->bytes);
    used = append_str(out, cap, used, "|");
    used = append_uint(out, cap, used, c->tokens);
    used = append_str(out, cap, used, "\n");
  }

  if (used >= cap) {
    out[0] = '\0';
    return 0;
  }
  out[used] = '\0';
  return used;
}

kb_status_t kb_parse(const char* text, size_t len, kb_state_t* out, char* why, size_t why_cap) {
  if (out == NULL) return KB_ERR_INVALID;
  kb_init(out);
  if (text == NULL || len == 0) {
    why_set(why, why_cap, "空的索引");
    return KB_ERR_STATE;
  }
  // 行式格式：一份写完的索引必然以 \n 结尾。截在最后一行中间的文件否则会被当成
  // "记录少一条"收下（断电正好留下这种文件）。
  if (text[len - 1] != '\n') {
    why_set(why, why_cap, "索引最后一行没写完（写到一半断电？）");
    return KB_ERR_STATE;
  }

  size_t pos = 0;
  size_t header_end = len;
  for (size_t i = 0; i < len; ++i) {
    if (text[i] == '\n') {
      header_end = i;
      break;
    }
  }

  kb_span_t head[3];
  const size_t hn = kb_split(text, header_end, head, 3);
  if (hn < 2 || head[0].len != 3 || strncmp(text + head[0].at, "kb", 2) != 0 ||
      (text[head[0].at + 2] != '1' && text[head[0].at + 2] != '2')) {
    why_set(why, why_cap, "知识库索引版本不受支持");
    return KB_ERR_STATE;
  }
  const bool alternate = text[head[0].at + 2] == '2';
  const unsigned long declared = kb_num(text, head[1]);
  pos = header_end + 1;

  size_t seen_lines = 0;
  size_t seen_docs = 0;
  size_t seen_chunks = 0;

  while (pos < len) {
    size_t line_end = pos;
    while (line_end < len && text[line_end] != '\n') ++line_end;
    const size_t line_len = line_end - pos;
    if (line_len > 0) {
      const char* line = text + pos;
      kb_span_t f[8];
      const size_t title_field = alternate ? 7 : 6;
      const size_t fn = kb_split(line, line_len, f, title_field + 1);
      if (fn >= 1 && f[0].len == 1 && line[f[0].at] == 'D') {
        if (fn < 6) goto bad;
        if (seen_docs >= KB_MAX_DOCS) goto bad;
        kb_doc_t* d = &out->docs[seen_docs];
        memset(d, 0, sizeof(*d));
        d->used = true;
        copy_field(d->id, sizeof(d->id), line + f[1].at, f[1].len);
        if (!kb_id_ok(d->id, strlen(d->id))) goto bad;
        d->type = (uint8_t)(kb_num(line, f[2]) % KB_TYPE_COUNT);
        d->chunks = (uint16_t)(kb_num(line, f[3]) & 0xFFFFu);
        d->bytes = (uint32_t)(kb_num(line, f[4]));
        d->mtime = (uint32_t)(kb_num(line, f[5]));
        if (alternate) {
          if (fn != 8 || f[6].len != 1 || (line[f[6].at] != '0' && line[f[6].at] != '1')) goto bad;
          d->bank = (uint8_t)(line[f[6].at] - '0');
        }
        if (fn > title_field) {
          copy_field(d->title, sizeof(d->title), line + f[title_field].at, f[title_field].len);
        } else {
          copy_field(d->title, sizeof(d->title), "未命名文档", strlen("未命名文档"));
        }
        out->total_bytes += d->bytes;
        ++seen_docs;
        ++seen_lines;
      } else if (fn >= 1 && f[0].len == 1 && line[f[0].at] == 'C') {
        if (fn < 5) goto bad;
        if (seen_chunks >= KB_MAX_CHUNKS) goto bad;
        kb_chunk_t* c = &out->chunks[seen_chunks];
        memset(c, 0, sizeof(*c));
        c->used = true;
        const unsigned long doc = kb_num(line, f[1]);
        if (doc >= KB_MAX_DOCS) goto bad;
        c->doc = (uint8_t)(doc);
        c->offset = (uint32_t)(kb_num(line, f[2]));
        c->bytes = (uint32_t)(kb_num(line, f[3]));
        c->tokens = (uint16_t)(kb_num(line, f[4]) & 0xFFFFu);
        ++seen_chunks;
        ++seen_lines;
      } else {
        goto bad;
      }
    }
    pos = line_end + 1;
  }

  if (seen_lines != declared) {
    why_set(why, why_cap, "行数对不上（写了一半？）");
    kb_init(out);
    return KB_ERR_STATE;
  }
  // 老 kb1 写入的是内存槽号。按文档行顺序和块数恢复删除后留下的空洞。
  // kb2 和新版 kb1 都按文档行编号保存。
  {
    uint16_t chunks_by_slot[KB_MAX_DOCS] = {0};
    uint8_t by_slot[KB_MAX_DOCS];
    for (size_t i = 0; i < seen_chunks; ++i) ++chunks_by_slot[out->chunks[i].doc];
    size_t doc = 0;
    for (size_t slot = 0; slot < KB_MAX_DOCS; ++slot) {
      if (chunks_by_slot[slot] == 0) continue;
      while (doc < seen_docs && out->docs[doc].chunks == 0) ++doc;
      if (doc >= seen_docs || (alternate && doc != slot) ||
          out->docs[doc].chunks != chunks_by_slot[slot]) goto bad;
      by_slot[slot] = (uint8_t)doc++;
    }
    while (doc < seen_docs && out->docs[doc].chunks == 0) ++doc;
    if (doc != seen_docs) goto bad;
    for (size_t i = 0; i < seen_chunks; ++i) {
      out->chunks[i].doc = by_slot[out->chunks[i].doc];
    }
  }
  why_set(why, why_cap, "");
  return KB_OK;

bad:
  why_set(why, why_cap, kb_status_text(KB_ERR_STATE));
  kb_init(out);
  return KB_ERR_STATE;
}
