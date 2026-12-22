#include <esp_attr.h>
#include "KnowledgeStore.h"

#include <stdarg.h>
#include <string.h>
#include <memory>
#include <new>

#include "StorageService.h"

namespace {

constexpr int kMaxUsers = 4;
constexpr uint32_t kLockWaitMs = 4000;
constexpr const char* kIndexPrefix = "kbi";
constexpr const char* kChunkPrefix = "kbc";
// 索引是"一个 storage 值"，所以上限就是 storage 的值上限里我们愿意用的部分。
constexpr size_t KB_INDEX_MAX_VALUE = 8 * 1024;

SemaphoreHandle_t gMutex = nullptr;
CaptureLog* gLog = nullptr;
bool gReady = false;
bool gPersistent = false;

// 一次只驻留一个账号的索引。曾经这里是 gIndex[4]，四份索引常驻，静态 RAM
// 多花 11 KB —— 而空闲堆只有 68 KB 的时候，一次 TLS 握手就会失败。
// 账号切换时重读（索引每次改动都立刻落盘，所以丢掉它不会丢数据）。
EXT_RAM_BSS_ATTR kb_state_t gIndex;
int gIndexUser = -1;

// 检索时一次只读一块，所以这些缓冲是复用的。它们都在 .bss 里，
// 不在栈上——4 KB 的栈数组在这块板子上就是一次崩溃。
EXT_RAM_BSS_ATTR char gChunkBuf[KB_CHUNK_BYTES + 8];
// tf 用 uint8 就够：一块 4 KB 的正文里同一个词出现超过 255 次，BM25 早就饱和了。
EXT_RAM_BSS_ATTR uint8_t gTf[KB_MAX_CHUNKS][KB_TERMS_MAX];
EXT_RAM_BSS_ATTR uint16_t gDl[KB_MAX_CHUNKS];

struct Lock {
  explicit Lock(uint32_t ticks)
      : held(gMutex != nullptr && xSemaphoreTakeRecursive(gMutex, ticks) == pdTRUE) {}
  ~Lock() {
    if (held) xSemaphoreGiveRecursive(gMutex);
  }
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
  bool held;
};

void logLine(const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  gLog->add(CAP_HTTP, String("kb"), String("knowledge"), 0, String(buf), 0);
}

void whySet(char* why, size_t cap, const char* text) {
  if (why == nullptr || cap == 0) return;
  snprintf(why, cap, "%s", text != nullptr ? text : "");
}

void indexName(int user, char* out, size_t cap) { snprintf(out, cap, "%s%d", kIndexPrefix, user); }

void chunkName(int user, const kb_doc_t& doc, int n, char* out, size_t cap) {
  snprintf(out, cap, "%s%d%s%s%02d", kChunkPrefix, user, doc.id, doc.bank ? "-" : "", n);
}

void eraseChunks(int user, const kb_doc_t& doc, int count) {
  for (int i = 0; i < count; ++i) {
    char name[32];
    chunkName(user, doc, i, name, sizeof(name));
    const storage_status_t st = StorageService::instance().erase(name);
    if (st != STORAGE_OK) logLine("chunk %s erase failed (%d)", name, static_cast<int>(st));
  }
}

void jsonEscape(String& out, const char* text, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    switch (c) {
      case '"': out += F("\\\""); break;
      case '\\': out += F("\\\\"); break;
      case '\n': out += F("\\n"); break;
      case '\r': out += F("\\r"); break;
      case '\t': out += F("\\t"); break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
}

void jsonQuote(String& out, const char* text, size_t len) {
  out += '"';
  jsonEscape(out, text, len);
  out += '"';
}

bool saveIndexLocked(int user, const kb_state_t& index) {
  if (gIndexUser != user) return false;  // 索引属于别人：先加载，再改
  char name[16];
  indexName(user, name, sizeof(name));
  const size_t cap = KB_INDEX_MAX_VALUE;
  char* text = static_cast<char*>(malloc(cap));
  if (text == nullptr) {
    logLine("serialize buffer: no memory for user %d", user);
    return false;
  }
  const size_t len = kb_serialize(&index, text, cap);
  if (len == 0) {
    free(text);
    logLine("serialize failed for user %d", user);
    return false;
  }
  const storage_status_t st = StorageService::instance().put(name, text, len);
  free(text);
  if (st != STORAGE_OK) {
    logLine("save index %s failed (%d)", name, (int)(st));
    return false;
  }
  return true;
}

bool loadIndexLocked(int user) {
  if (gIndexUser == user) return true;
  gIndexUser = -1;
  kb_init(&gIndex);

  char name[16];
  indexName(user, name, sizeof(name));
  const size_t cap = KB_INDEX_MAX_VALUE;
  char* text = static_cast<char*>(malloc(cap + 64));
  if (text == nullptr) return false;
  size_t len = 0;
  const storage_status_t st = StorageService::instance().get(name, text, cap + 64, &len);
  bool ok = st == STORAGE_ERR_NOT_FOUND;
  if (st == STORAGE_OK) {
    char why[KB_WHY_MAX];
    const kb_status_t parsed = kb_parse(text, len, &gIndex, why, sizeof(why));
    ok = parsed == KB_OK;
    if (!ok) {
      logLine("index for user %d unreadable (%s): %s", user, kb_status_name(parsed), why);
    }
  }
  free(text);
  if (ok) gIndexUser = user;
  return ok;
}

// 找一个不超过 limit 的切点，且不把 UTF-8 字符切开；能落在换行上更好——
// 一块从半句话开始的正文，引用出来读着别扭。
size_t cutPoint(const char* text, size_t len, size_t limit) {
  if (len <= limit) return len;
  size_t at = limit;
  while (at > 0 && ((static_cast<unsigned char>(text[at])) & 0xC0) == 0x80) --at;
  if (at == 0) at = limit;
  // 往回找最多 512 字节内的最后一个换行
  const size_t floor = at > 512 ? at - 512 : 0;
  for (size_t i = at; i > floor; --i) {
    if (text[i - 1] == '\n') return i;
  }
  return at;
}

}  // namespace

namespace KnowledgeStore {

bool begin(CaptureLog* log) {
  gLog = log;
  if (gMutex == nullptr) gMutex = xSemaphoreCreateRecursiveMutex();
  kb_init(&gIndex);
  gIndexUser = -1;
  gPersistent = StorageService::instance().mounted();
  gReady = gMutex != nullptr && gPersistent;
  return gReady;
}

bool ready() { return gReady; }
bool persistent() { return gPersistent; }

// 恢复备份之后调用：下一次访问会重新从 flash 读索引。
// 不这么做，板子会一直用旧的那张表回答，直到重启。
void reload() {
  Lock lock(pdMS_TO_TICKS(kLockWaitMs));
  if (!lock.held) return;
  kb_init(&gIndex);
  gIndexUser = -1;
}

size_t docCount(int user) {
  if (!gReady || user < 0 || user >= kMaxUsers) return 0;
  Lock lock(pdMS_TO_TICKS(kLockWaitMs));
  if (!lock.held) return 0;
  if (!loadIndexLocked(user)) return 0;
  return static_cast<size_t>(kb_doc_count(&gIndex));
}

bool addText(int user, const String& id, const String& title, kb_type_t type, const char* text,
             size_t len, char* why, size_t whyCap) {
  if (!gReady || user < 0 || user >= kMaxUsers) {
    whySet(why, whyCap, "知识库还没准备好");
    return false;
  }
  if (text == nullptr || len == 0) {
    whySet(why, whyCap, "正文是空的");
    return false;
  }
  if (len > KB_DOC_BYTES) {
    whySet(why, whyCap, "单篇最多 256 KB");
    return false;
  }
  if (!kb_id_ok(id.c_str(), id.length())) {
    whySet(why, whyCap, "文档 id 要是 6-12 位小写字母或数字");
    return false;
  }

  Lock lock(pdMS_TO_TICKS(kLockWaitMs));
  if (!lock.held) {
    whySet(why, whyCap, "知识库正忙，稍后再试");
    return false;
  }
  if (!loadIndexLocked(user)) {
    whySet(why, whyCap, "知识库索引读取失败");
    return false;
  }
  std::unique_ptr<kb_state_t> next(new (std::nothrow) kb_state_t(gIndex));
  if (!next) {
    whySet(why, whyCap, "内存不足，无法更新资料");
    return false;
  }
  const int old = kb_doc_find(&gIndex, id.c_str());
  const kb_doc_t previous = old >= 0 ? gIndex.docs[old] : kb_doc_t{};
  if (old >= 0) kb_doc_remove(next.get(), id.c_str());

  char docWhy[KB_WHY_MAX];
  const kb_status_t added =
      kb_doc_add(next.get(), id.c_str(), title.length() > 0 ? title.c_str() : nullptr, type,
                 static_cast<uint32_t>(len), static_cast<uint32_t>(millis() / 1000), docWhy,
                 sizeof(docWhy));
  if (added != KB_OK) {
    whySet(why, whyCap, docWhy);
    return false;
  }
  const int doc = kb_doc_find(next.get(), id.c_str());
  kb_doc_t& prepared = next->docs[doc];
  prepared.bank = old >= 0 ? 1 - previous.bank : 0;

  // Validate the full piece count before staging any new bodies.
  for (size_t offset = 0; offset < len;) {
    const size_t take = cutPoint(text + offset, len - offset, KB_CHUNK_BYTES);
    const uint32_t tokens = kb_count_tokens(text + offset, take);
    const kb_status_t status = kb_chunk_add(
        next.get(), doc, static_cast<uint32_t>(offset), static_cast<uint32_t>(take),
        static_cast<uint16_t>(tokens > UINT16_MAX ? UINT16_MAX : tokens), docWhy, sizeof(docWhy));
    if (status != KB_OK) {
      whySet(why, whyCap, docWhy);
      return false;
    }
    offset += take;
  }

  int chunkNo = 0;
  for (; chunkNo < prepared.chunks; ++chunkNo) {
    const kb_chunk_t& piece = next->chunks[kb_chunk_at(next.get(), doc, chunkNo)];
    char name[32];
    chunkName(user, prepared, chunkNo, name, sizeof(name));
    const storage_status_t put =
        StorageService::instance().put(name, text + piece.offset, piece.bytes);
    if (put != STORAGE_OK) {
      logLine("chunk %s write failed (%d)", name, static_cast<int>(put));
      eraseChunks(user, prepared, chunkNo);
      whySet(why, whyCap, "flash 写不进去了（可能满了）");
      return false;
    }
  }

  if (!saveIndexLocked(user, *next)) {
    eraseChunks(user, prepared, chunkNo);
    whySet(why, whyCap, "索引写盘失败（flash 满了？）");
    return false;
  }
  gIndex = *next;
  if (old >= 0) eraseChunks(user, previous, previous.chunks);
  logLine("user %d added %s: %u bytes, %d chunks", user, id.c_str(),
          static_cast<unsigned>(len), chunkNo);
  whySet(why, whyCap, "");
  return true;
}

bool removeDoc(int user, const String& id, char* why, size_t whyCap) {
  if (!gReady || user < 0 || user >= kMaxUsers) {
    whySet(why, whyCap, "知识库还没准备好");
    return false;
  }
  Lock lock(pdMS_TO_TICKS(kLockWaitMs));
  if (!lock.held) {
    whySet(why, whyCap, "知识库正忙，稍后再试");
    return false;
  }
  if (!loadIndexLocked(user)) {
    whySet(why, whyCap, "知识库索引读取失败");
    return false;
  }
  const int doc = kb_doc_find(&gIndex, id.c_str());
  if (doc < 0) {
    whySet(why, whyCap, "没有这个文档");
    return false;
  }
  std::unique_ptr<kb_state_t> next(new (std::nothrow) kb_state_t(gIndex));
  if (!next) {
    whySet(why, whyCap, "内存不足，无法删除资料");
    return false;
  }
  const kb_doc_t previous = gIndex.docs[doc];
  kb_doc_remove(next.get(), id.c_str());
  if (!saveIndexLocked(user, *next)) {
    whySet(why, whyCap, "索引写盘失败");
    return false;
  }
  gIndex = *next;
  eraseChunks(user, previous, previous.chunks);
  whySet(why, whyCap, "");
  logLine("user %d removed %s", user, id.c_str());
  return true;
}

String listJson(int user) {
  if (!gReady || user < 0 || user >= kMaxUsers) return String(F("{\"ok\":false,\"docs\":[]}"));
  Lock lock(pdMS_TO_TICKS(kLockWaitMs));
  if (!lock.held) return String(F("{\"ok\":false,\"docs\":[]}"));
  if (!loadIndexLocked(user)) return String(F("{\"ok\":false,\"message\":\"知识库索引读取失败\"}"));
  const kb_state_t* s = &gIndex;

  String out(F("{\"ok\":true,\"persistent\":"));
  out += gPersistent ? F("true") : F("false");
  out += F(",\"bytes\":");
  out += String(static_cast<unsigned long>(s->total_bytes));
  out += F(",\"docs\":[");
  bool first = true;
  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    const kb_doc_t* d = &s->docs[i];
    if (!d->used) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"id\":");
    jsonQuote(out, d->id, strlen(d->id));
    out += F(",\"title\":");
    jsonQuote(out, d->title, strlen(d->title));
    out += F(",\"type\":\"");
    out += kb_type_name(static_cast<kb_type_t>(d->type));
    out += F("\",\"chunks\":");
    out += String(static_cast<unsigned long>(d->chunks));
    out += F(",\"bytes\":");
    out += String(static_cast<unsigned long>(d->bytes));
    out += F(",\"seen\":");
    out += String(static_cast<unsigned long>(d->mtime));
    out += '}';
  }
  out += F("]}");
  return out;
}

String searchJson(int user, const String& query, size_t maxBytes) {
  const uint32_t started = millis();
  if (!gReady || user < 0 || user >= kMaxUsers) {
    return String(F("{\"ok\":false,\"message\":\"知识库还没准备好\"}"));
  }
  Lock lock(pdMS_TO_TICKS(kLockWaitMs));
  if (!lock.held) return String(F("{\"ok\":false,\"message\":\"知识库正忙\"}"));
  if (!loadIndexLocked(user)) return String(F("{\"ok\":false,\"message\":\"知识库索引读取失败\"}"));
  const kb_state_t* s = &gIndex;

  kb_term_t terms[KB_TERMS_MAX];
  const size_t termCount = kb_query_terms(query.c_str(), query.length(), terms, KB_TERMS_MAX);
  if (termCount == 0) {
    return String(F("{\"ok\":true,\"terms\":0,\"hits\":[],\"note\":\"这个查询没有可用的词（太短或全是标点）\"}"));
  }

  // 一遍扫完：每块的 tf 和 dl 都记下来，df 和 avgdl 就能当场算，
  // 不用为了 idf 再读一遍 flash。
  memset(gTf, 0, sizeof(gTf));
  int scanned = 0;
  uint64_t dlSum = 0;
  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    gDl[i] = 0;
    const kb_chunk_t* c = &s->chunks[i];
    if (!c->used) continue;
    const kb_doc_t* d = &s->docs[c->doc];
    if (!d->used) continue;
    // 块号是"这个文档的第几块"，不是 chunks[] 的下标：下标里夹着别的文档的块。
    int nth = 0;
    for (int k = 0; k < i; ++k) {
      if (s->chunks[k].used && s->chunks[k].doc == c->doc) ++nth;
    }
    char name[32];
    chunkName(user, *d, nth, name, sizeof(name));
    size_t len = 0;
    const storage_status_t got =
        StorageService::instance().get(name, gChunkBuf, sizeof(gChunkBuf) - 1, &len);
    if (got != STORAGE_OK) continue;
    gChunkBuf[len] = '\0';
    uint16_t counts[KB_TERMS_MAX];
    kb_count_terms(gChunkBuf, len, terms, termCount, counts);
    for (size_t t = 0; t < termCount; ++t) gTf[i][t] = counts[t];
    gDl[i] = c->tokens;
    dlSum += c->tokens;
    ++scanned;
  }
  if (scanned == 0) {
    return String(F("{\"ok\":true,\"terms\":0,\"hits\":[],\"note\":\"库里还没有文档\"}"));
  }

  const float avgdl = static_cast<float>(dlSum) / static_cast<float>(scanned);
  float idf[KB_TERMS_MAX];
  for (size_t t = 0; t < termCount; ++t) {
    int df = 0;
    for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
      if (gTf[i][t] > 0) ++df;
    }
    idf[t] = kb_idf(static_cast<float>(scanned), static_cast<float>(df));
  }

  kb_hit_t hits[KB_HITS_MAX];
  size_t hitCount = 0;
  for (int i = 0; i < KB_MAX_CHUNKS; ++i) {
    if (!s->chunks[i].used) continue;
    float score = 0.0f;
    uint16_t matched = 0;
    for (size_t t = 0; t < termCount; ++t) {
      if (gTf[i][t] == 0) continue;
      ++matched;
      score += kb_bm25(static_cast<float>(gTf[i][t]), static_cast<float>(gDl[i]), avgdl, idf[t]);
    }
    if (score <= 0.0f) continue;
    kb_hits_push(hits, &hitCount, KB_HITS_MAX, s->chunks[i].doc,
                 static_cast<uint16_t>(i), score, matched);
  }

  String out(F("{\"ok\":true,\"terms\":"));
  out += String(static_cast<unsigned long>(termCount));
  out += F(",\"scanned\":");
  out += String(static_cast<unsigned long>(scanned));
  out += F(",\"hits\":[");
  for (size_t h = 0; h < hitCount; ++h) {
    const kb_hit_t* hit = &hits[h];
    const kb_doc_t* d = &s->docs[hit->doc];
    if (!d->used) continue;
    // 引用要能落地：文档 id、标题、块号、以及块里的原文片段。
    int nth = 0;
    for (int k = 0; k < static_cast<int>(hit->chunk); ++k) {
      if (s->chunks[k].used && s->chunks[k].doc == hit->doc) ++nth;
    }
    char name[32];
    chunkName(user, *d, nth, name, sizeof(name));
    size_t len = 0;
    String snippet;
    if (StorageService::instance().get(name, gChunkBuf, sizeof(gChunkBuf) - 1, &len) == STORAGE_OK) {
      // 片段从第一个命中的词开始，前后各留一点上下文；边界按 UTF-8 对齐。
      size_t at = 0;
      for (size_t t = 0; t < termCount && at == 0; ++t) {
        if (gTf[hit->chunk][t] == 0) continue;
        for (size_t i = 0; i + terms[t].len <= len; ++i) {
          if (memcmp(gChunkBuf + i, terms[t].term, terms[t].len) == 0) {
            at = i;
            break;
          }
        }
      }
      size_t start = at > 80 ? at - 80 : 0;
      while (start > 0 && ((static_cast<unsigned char>(gChunkBuf[start])) & 0xC0) == 0x80) --start;
      size_t take = 200;
      if (start + take > len) take = len - start;
      while (take > 0 && ((static_cast<unsigned char>(gChunkBuf[start + take])) & 0xC0) == 0x80) --take;
      snippet.reserve(take + 8);
      if (start > 0) snippet += "…";
      jsonEscape(snippet, gChunkBuf + start, take);
      if (start + take < len) snippet += "…";
    }
    if (h > 0) out += ',';
    out += F("{\"doc\":");
    jsonQuote(out, d->id, strlen(d->id));
    out += F(",\"title\":");
    jsonQuote(out, d->title, strlen(d->title));
    out += F(",\"type\":\"");
    out += kb_type_name(static_cast<kb_type_t>(d->type));
    out += F("\",\"chunk\":");
    out += String(nth);
    out += F(",\"score\":");
    out += String(static_cast<double>(hit->score), 2);
    out += F(",\"matched\":");
    out += String(static_cast<unsigned long>(hit->hits));
    out += F(",\"snippet\":\"");
    // snippet 已经在上面转义过（不能二次转义，否则反斜杠会翻倍）
    out += snippet;
    out += F("\"}");
    if (out.length() > maxBytes) break;
  }
  out += F("],\"ms\":");
  out += String(static_cast<unsigned long>(millis() - started));
  out += '}';
  return out;
}

}  // namespace KnowledgeStore
