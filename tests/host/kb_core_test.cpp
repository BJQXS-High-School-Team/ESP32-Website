// kb_core 的宿主测试：切词、BM25、索引表和序列化。
//
// 这里刻意不测"检索质量"——那不是单元测试能回答的问题。它测的是那些
// 会悄悄错的地方：中文按字节配对会切出垃圾词、标题里的 `|` 会把索引挤错位、
// 删文档留下死块、BM25 冒出负分。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "kb_core.h"

static int failures = 0;
static int checks = 0;

static void check(bool cond, const char* what) {
  ++checks;
  if (!cond) {
    ++failures;
    std::printf("    FAIL %s\n", what);
  }
}

static void checkEq(long got, long want, const char* what) {
  ++checks;
  if (got != want) {
    ++failures;
    std::printf("    FAIL %s (got %ld, want %ld)\n", what, got, want);
  }
}

static void checkNear(float got, float want, const char* what) {
  ++checks;
  if (std::fabs(got - want) > 0.001f) {
    ++failures;
    std::printf("    FAIL %s (got %.4f, want %.4f)\n", what, static_cast<double>(got),
                static_cast<double>(want));
  }
}

static void checkStr(const std::string& got, const char* want, const char* what) {
  ++checks;
  if (got != want) {
    ++failures;
    std::printf("    FAIL %s (got [%s], want [%s])\n", what, got.c_str(), want);
  }
}

static std::string terms(const std::string& text) {
  kb_term_t out[128];
  const size_t n = kb_tokenize(text.data(), text.size(), out, 128);
  std::string joined;
  for (size_t i = 0; i < n; ++i) {
    if (!joined.empty()) joined += ',';
    joined.append(out[i].term, out[i].len);
  }
  return joined;
}

static void test_types() {
  checkStr(kb_type_name(KB_TYPE_MARKDOWN), "md", "markdown short name");
  checkStr(kb_type_mime(KB_TYPE_MARKDOWN), "text/markdown; charset=utf-8", "markdown mime");
  check(kb_type_mime(KB_TYPE_PDF) == std::string("application/pdf"), "pdf mime");
  // 未知类型故意给 octet-stream：猜错的 text/html 会让浏览器在门户源里执行它。
  checkStr(kb_type_mime(KB_TYPE_IMAGE), "application/octet-stream", "image is not served as html");

  checkEq(kb_type_from_name("PDF", 3), KB_TYPE_PDF, "type from name, uppercase");
  checkEq(kb_type_from_name("notes.md", 8), KB_TYPE_MARKDOWN, "type from extension");
  checkEq(kb_type_from_name("data.json", 9), KB_TYPE_JSON, "type from json");
  checkEq(kb_type_from_name("report.docx", 11), KB_TYPE_DOCX, "type from docx");
  checkEq(kb_type_from_name("scan.png", 8), KB_TYPE_IMAGE, "type from png");
  checkEq(kb_type_from_name("readme", 6), KB_TYPE_TEXT, "type defaults to text");

  check(kb_id_ok("abc123", 6), "six chars is ok");
  check(kb_id_ok("abcdefghijkl", 12), "twelve chars is ok");
  check(!kb_id_ok("abc12", 5), "five chars is too short");
  check(!kb_id_ok("abcdefghijklm", 13), "thirteen chars is too long");
  check(!kb_id_ok("abc123A", 7), "uppercase refused");
  check(!kb_id_ok("abc-123", 7), "dash refused");
  check(!kb_id_ok(nullptr, 6), "null id refused");
}

static void test_docs() {
  kb_state_t s;
  kb_init(&s);
  checkEq(kb_doc_count(&s), 0, "fresh state is empty");
  checkEq(s.total_bytes, 0, "fresh state has no bytes");

  char why[KB_WHY_MAX];
  checkEq(kb_doc_add(&s, "doc001", "第一篇", KB_TYPE_TEXT, 1000, 111, why, sizeof(why)), KB_OK,
          "add first doc");
  checkEq(kb_doc_count(&s), 1, "one doc");
  checkEq(s.total_bytes, 1000, "bytes counted");
  checkStr(s.docs[0].title, "第一篇", "title kept");

  // 同一个 id 再来一次不是错误，调用方重试时会遇到。
  checkEq(kb_doc_add(&s, "doc001", "别的标题", KB_TYPE_TEXT, 1000, 222, why, sizeof(why)),
          KB_ERR_EXISTS, "duplicate id refused");
  checkEq(kb_doc_find(&s, "doc001"), 0, "find by id");
  checkEq(kb_doc_find(&s, "doc999"), -1, "missing id finds nothing");

  checkEq(kb_doc_add(&s, "BAD", "x", KB_TYPE_TEXT, 10, 0, why, sizeof(why)), KB_ERR_INVALID,
          "invalid id refused");
  checkEq(kb_doc_add(&s, "", "", KB_TYPE_TEXT, 10, 0, why, sizeof(why)), KB_ERR_INVALID,
          "empty id refused");
  checkEq(kb_doc_add(&s, "doc002", "", KB_TYPE_TEXT, 10, 0, why, sizeof(why)), KB_OK,
          "empty title accepted");
  checkStr(s.docs[1].title, "未命名文档", "empty title gets a placeholder");
  checkEq(kb_doc_add(&s, "doc003", "big", KB_TYPE_TEXT, KB_DOC_BYTES + 1, 0, why, sizeof(why)),
          KB_ERR_TOO_BIG, "doc over the byte cap refused");

  checkEq(kb_doc_touch(&s, "doc001", 2500, 333), KB_OK, "touch grows the doc");
  checkEq(s.total_bytes, 2510, "bytes follow the touch");
  checkEq(s.docs[0].mtime, 333, "mtime follows the touch");
  checkEq(kb_doc_touch(&s, "doc001", 500, 444), KB_OK, "touch shrinks the doc");
  checkEq(s.total_bytes, 510, "bytes follow the shrink");
  checkEq(kb_doc_touch(&s, "nope01", 1, 0), KB_ERR_NOT_FOUND, "touch a missing doc");

  // 表满
  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    char id[16];
    std::snprintf(id, sizeof(id), "fill%03d", i);
    kb_doc_add(&s, id, "t", KB_TYPE_TEXT, 1, 0, why, sizeof(why));
  }
  char id[16];
  std::snprintf(id, sizeof(id), "over%03d", 0);
  checkEq(kb_doc_add(&s, "over999", "t", KB_TYPE_TEXT, 1, 0, why, sizeof(why)), KB_ERR_FULL,
          "a full table says so");
  check(why[0] != '\0', "a full table explains itself");

  checkEq(kb_doc_remove(&s, "doc001"), KB_OK, "remove a doc");
  checkEq(kb_doc_find(&s, "doc001"), -1, "removed doc is gone");
  checkEq(kb_doc_remove(&s, "doc001"), KB_ERR_NOT_FOUND, "removing twice is not found");
  checkEq(kb_doc_remove(&s, nullptr), KB_ERR_INVALID, "removing null is invalid");
}

static void test_chunks() {
  kb_state_t s;
  kb_init(&s);
  char why[KB_WHY_MAX];
  kb_doc_add(&s, "doc001", "分块", KB_TYPE_TEXT, 5000, 0, why, sizeof(why));

  checkEq(kb_chunk_add(&s, 0, 0, 2048, 300, why, sizeof(why)), KB_OK, "add first chunk");
  checkEq(kb_chunk_add(&s, 0, 2048, 2048, 310, why, sizeof(why)), KB_OK, "add second chunk");
  checkEq(s.docs[0].chunks, 2, "doc counts its chunks");
  checkEq(kb_chunk_at(&s, 0, 0), 0, "first chunk index");
  checkEq(kb_chunk_at(&s, 0, 1), 1, "second chunk index");
  checkEq(kb_chunk_at(&s, 0, 2), -1, "past the last chunk");
  checkEq(kb_doc_chunks_bytes(&s, 0), 4096, "chunk bytes add up");

  checkEq(kb_chunk_add(&s, 0, 0, 0, 0, why, sizeof(why)), KB_ERR_TOO_BIG, "zero-byte chunk refused");
  checkEq(kb_chunk_add(&s, 0, 0, KB_CHUNK_BYTES + 1, 0, why, sizeof(why)), KB_ERR_TOO_BIG,
          "oversized chunk refused");
  checkEq(kb_chunk_add(&s, 3, 0, 10, 1, why, sizeof(why)), KB_ERR_NOT_FOUND,
          "chunk on a missing doc refused");

  // 删文档必须连块一起删：留下的死块会让检索引用一个不存在的文档。
  checkEq(kb_doc_remove(&s, "doc001"), KB_OK, "remove the doc");
  checkEq(s.chunks[0].used, 0, "first chunk dropped with the doc");
  checkEq(s.chunks[1].used, 0, "second chunk dropped with the doc");
  checkEq(kb_chunk_at(&s, 0, 0), -1, "no chunks left");
}

static void test_tokens() {
  // ASCII：按字母数字串切、转小写、长度 >= 2
  checkStr(terms("Hello WORLD 42 a x1"), "hello,world,42,x1", "ascii words lowercased");
  checkStr(terms("one,two;three"), "one,two,three", "punctuation splits words");
  checkStr(terms("snake_case_name"), "snake_case_name", "underscore stays inside a word");
  checkStr(terms("a b c"), "", "single letters are dropped");

  // 中文：相邻两个汉字一个 bigram。三个字 → 两个 bigram。
  checkStr(terms("内存不足"), "内存,存不,不足", "three hanzi make two bigrams");
  checkStr(terms("内存"), "内存", "two hanzi make one bigram");
  checkStr(terms("内"), "", "one hanzi has no bigram");

  // 语言交界处不配 bigram，但 ASCII 词照常切出来
  checkStr(terms("内存KB不足"), "内存,kb,不足", "an ascii word breaks the hanzi run");

  // 结尾巴士就没切完的半个汉字：丢掉，不能生成跨字节的垃圾
  {
    const char* text = "\xE5\x86";  // 内 的前两个字节
    kb_term_t out[8];
    checkEq(static_cast<long>(kb_tokenize(text, 2, out, 8)), 0, "truncated utf-8 yields no term");
  }

  {
    const char* text = "内存不足 hello";
    checkEq(static_cast<long>(kb_count_tokens(text, std::strlen(text))), 4,
            "count_tokens agrees with tokenize");
  }
  checkEq(static_cast<long>(kb_count_tokens("", 0)), 0, "empty text has no tokens");

  // cap 是硬上限，超出就停——它保护的是调用方的栈，不是数据
  {
    kb_term_t out[2];
    checkEq(static_cast<long>(kb_tokenize("hello world again", 17, out, 2)), 2, "cap respected");
  }

  // 查询词：去重 + 上限
  {
    kb_term_t out[KB_TERMS_MAX];
    checkEq(static_cast<long>(kb_query_terms("内存 内存 hello HELLO", 20, out, KB_TERMS_MAX)), 2,
            "query terms dedupe");
    checkEq(static_cast<long>(kb_query_terms("内存", 6, out, KB_TERMS_MAX)), 1, "query bigram");
    checkEq(static_cast<long>(kb_query_terms("   ", 3, out, KB_TERMS_MAX)), 0, "blank query has no terms");
    checkEq(static_cast<long>(kb_query_terms("a b c", 5, out, KB_TERMS_MAX)), 0,
            "single letters are not query terms");

    kb_term_t many[16];
    const char* long_query = "one two three four five six seven eight nine ten";
    checkEq(static_cast<long>(kb_query_terms(long_query, std::strlen(long_query), many, 16)),
            KB_TERMS_MAX, "query terms capped at eight");
  }
}

static void test_count_terms() {
  const std::string text = "内存不足的时候先看堆，内存再泄漏就重启。";
  kb_term_t q[KB_TERMS_MAX];
  const size_t n = kb_query_terms("内存 堆", std::strlen("内存 堆"), q, KB_TERMS_MAX);
  checkEq(static_cast<long>(n), 2, "two query terms");

  uint16_t counts[KB_TERMS_MAX];
  const size_t matched = kb_count_terms(text.data(), text.size(), q, n, counts);
  checkEq(static_cast<long>(matched), 2, "both terms matched");
  // 内存不足 + 内存再 = 2 次；堆 = 1 次
  checkEq(counts[0], 2, "内存 appears twice");
  checkEq(counts[1], 1, "堆 appears once");

  kb_term_t miss[1];
  kb_query_terms("量子", std::strlen("量子"), miss, 1);
  uint16_t zero[1];
  checkEq(static_cast<long>(kb_count_terms(text.data(), text.size(), miss, 1, zero)), 0,
          "an unrelated term matches nothing");
  checkEq(zero[0], 0, "its count stays zero");
  checkEq(static_cast<long>(kb_count_terms(text.data(), text.size(), nullptr, 1, zero)), 0,
          "null terms do not crash");
}

static void test_bm25() {
  checkNear(kb_idf(0, 0), 0.0f, "no docs means no idf");
  const float common = kb_idf(10, 10);
  const float rare = kb_idf(10, 1);
  check(rare > common, "a rare term scores higher than a common one");
  check(common > 0.0f, "a term in every doc is still positive, never negative");
  checkNear(kb_idf(10, 99), kb_idf(10, 10), "df is clamped to n");

  const float idf = kb_idf(10, 2);
  checkNear(kb_bm25(0, 100, 100, idf), 0.0f, "tf zero scores zero");
  const float low = kb_bm25(1, 100, 100, idf);
  const float high = kb_bm25(5, 100, 100, idf);
  check(high > low, "more occurrences score higher");
  const float longChunk = kb_bm25(2, 300, 100, idf);
  const float shortChunk = kb_bm25(2, 100, 100, idf);
  check(shortChunk > longChunk, "the same count in a shorter chunk scores higher");
  checkNear(kb_bm25(2, 100, 0, idf), kb_bm25(2, 100, 1, idf), "avgdl zero is treated as one");

  // 饱和：k1 让 tf 再大也不会线性增长，否则一个复读机文档能压过所有相关文档
  const float tf100 = kb_bm25(100, 100, 100, idf);
  const float tf200 = kb_bm25(200, 100, 100, idf);
  check(tf200 - tf100 < (tf100 - low) / 10.0f, "bm25 saturates");
}

static void test_hits() {
  kb_hit_t hits[3];
  size_t count = 0;
  check(kb_hits_push(hits, &count, 3, 0, 0, 1.0f, 1), "push first");
  check(kb_hits_push(hits, &count, 3, 0, 1, 3.0f, 2), "push higher");
  check(kb_hits_push(hits, &count, 3, 0, 2, 2.0f, 1), "push middle");
  checkEq(static_cast<long>(count), 3, "three hits");
  checkNear(hits[0].score, 3.0f, "best first");
  checkNear(hits[1].score, 2.0f, "second next");
  checkNear(hits[2].score, 1.0f, "worst last");
  checkEq(hits[0].chunk, 1, "the best hit remembers which chunk it was");

  // 满了以后只有更好的才进得来
  check(!kb_hits_push(hits, &count, 3, 0, 9, 0.5f, 1), "a worse hit is dropped");
  checkEq(static_cast<long>(count), 3, "count unchanged when dropped");
  check(kb_hits_push(hits, &count, 3, 0, 9, 5.0f, 3), "a better hit displaces the worst");
  checkNear(hits[0].score, 5.0f, "new best is first");
  checkEq(hits[0].hits, 3, "hit count travels with the score");
  check(!kb_hits_push(hits, &count, 0, 0, 0, 1.0f, 1), "zero capacity never inserts");
}

static void test_serialize() {
  kb_state_t s;
  kb_init(&s);
  char why[KB_WHY_MAX];
  kb_doc_add(&s, "doc001", "标题|带竖线", KB_TYPE_MARKDOWN, 3000, 1700000000, why, sizeof(why));
  kb_doc_add(&s, "doc002", "第二篇", KB_TYPE_PDF, 1200, 1700000001, why, sizeof(why));
  kb_chunk_add(&s, 0, 0, 2048, 300, why, sizeof(why));
  kb_chunk_add(&s, 0, 2048, 952, 120, why, sizeof(why));
  kb_chunk_add(&s, 1, 0, 1200, 80, why, sizeof(why));

  char buf[4096];
  const size_t len = kb_serialize(&s, buf, sizeof(buf));
  check(len > 0, "serialize writes something");
  check(len < sizeof(buf), "serialize fits");
  check(std::strstr(buf, "kb1|5\n") != nullptr, "header declares five lines");

  kb_state_t back;
  checkEq(kb_parse(buf, len, &back, why, sizeof(why)), KB_OK, "parse its own output");
  checkEq(kb_doc_count(&back), 2, "two docs back");
  checkEq(back.total_bytes, 4200, "bytes back");
  checkStr(back.docs[0].title, "标题|带竖线", "a title with a bar survives");
  checkEq(back.docs[0].type, KB_TYPE_MARKDOWN, "type back");
  checkEq(back.docs[0].mtime, 1700000000L, "mtime back");
  checkEq(back.docs[0].chunks, 2, "chunk count back");
  checkEq(back.chunks[2].doc, 1, "chunk owner back");
  checkEq(back.chunks[2].bytes, 1200, "chunk bytes back");
  checkEq(back.chunks[1].offset, 2048, "chunk offset back");
  checkEq(back.chunks[1].tokens, 120, "chunk tokens back");

  // 空库也要能来回
  kb_state_t empty;
  kb_init(&empty);
  const size_t elen = kb_serialize(&empty, buf, sizeof(buf));
  kb_state_t eback;
  checkEq(kb_parse(buf, elen, &eback, why, sizeof(why)), KB_OK, "empty index round-trips");
  checkEq(kb_doc_count(&eback), 0, "empty index stays empty");

  // 拒绝的三种情况：不是 kb1、行数对不上、字段不足
  checkEq(kb_parse("hello\n", 6, &eback, why, sizeof(why)), KB_ERR_STATE, "garbage refused");
  checkEq(kb_doc_count(&eback), 0, "a refused index leaves an empty state");

  size_t cut = len / 2;
  while (cut > 0 && buf[cut - 1] != '\n') --cut;
  checkEq(kb_parse(buf, cut, &eback, why, sizeof(why)), KB_ERR_STATE, "a cut index refused");
  checkEq(kb_doc_count(&eback), 0, "a cut index clears the state");
  check(why[0] != '\0', "a cut index explains itself");
  checkEq(kb_parse(buf, len - 3, &eback, why, sizeof(why)), KB_ERR_STATE,
          "a cut in the middle of the last line is refused too");

  checkEq(kb_parse("kb1|1\nD|doc001|x\n", 18, &eback, why, sizeof(why)), KB_ERR_STATE,
          "a short line refused");
  // 头里声明了三行、实际只有一行：这是"写了一半"的典型样子
  {
    const char* half = "kb1|3\nD|doc001|0|0|0|0|t\n";
    checkEq(kb_parse(half, std::strlen(half), &eback, why, sizeof(why)), KB_ERR_STATE,
            "a header that promises more lines is refused");
    check(std::strstr(why, "行数") != nullptr, "it says the line count is wrong");
  }
  checkEq(kb_parse(nullptr, 0, &eback, why, sizeof(why)), KB_ERR_STATE, "null text refused");
  checkEq(kb_parse(buf, len, nullptr, why, sizeof(why)), KB_ERR_INVALID, "null out refused");

  // 缓冲区不够时什么都不写
  checkEq(static_cast<long>(kb_serialize(&s, buf, 4)), 0, "a tiny buffer writes nothing");
}

static void test_sparse_document_indexes() {
  kb_state_t index;
  kb_init(&index);
  char why[KB_WHY_MAX];
  checkEq(kb_doc_add(&index, "doc001", "已删除", KB_TYPE_TEXT, 3, 0, why, sizeof(why)),
          KB_OK, "add the first document");
  checkEq(kb_doc_add(&index, "doc002", "仍保留", KB_TYPE_TEXT, 6, 0, why, sizeof(why)),
          KB_OK, "add a later document");
  checkEq(kb_chunk_add(&index, 1, 0, 6, 2, why, sizeof(why)), KB_OK, "index the later document");
  checkEq(kb_doc_remove(&index, "doc001"), KB_OK, "remove the first document");

  kb_state_t restored;
  const char legacy[] = "kb1|2\nD|doc002|0|1|6|0|Legacy\nC|1|0|6|2\n";
  checkEq(kb_parse(legacy, sizeof(legacy) - 1, &restored, why, sizeof(why)), KB_OK,
          "repair a slot gap in a historical kb1 index");
  checkEq(kb_chunk_at(&restored, 0, 0), 0, "legacy chunk follows the remaining document");

  char text[512];
  size_t length = kb_serialize(&index, text, sizeof(text));
  checkEq(kb_parse(text, length, &restored, why, sizeof(why)), KB_OK, "new kb1 round-trips");
  checkEq(kb_chunk_at(&restored, 0, 0), 0, "serialized chunk uses a dense document index");
  index.docs[1].bank = 1;
  length = kb_serialize(&index, text, sizeof(text));
  check(std::strstr(text, "kb2|2\n") == text, "alternate bank has an explicit index version");
  checkEq(kb_parse(text, length, &restored, why, sizeof(why)), KB_OK, "new kb2 round-trips");
  checkEq(restored.docs[0].bank, 1, "reboot restores the active bank");
  checkEq(kb_chunk_at(&restored, 0, 0), 0, "kb2 chunk follows the remaining document");
  checkEq(kb_serialize(&index, text, 16), 0, "refuse a buffer that would leave a partial index");
  check(text[0] == '\0', "a partial index cannot leak out as success");
}

int main() {
  test_types();
  test_docs();
  test_chunks();
  test_tokens();
  test_count_terms();
  test_bm25();
  test_hits();
  test_serialize();
  test_sparse_document_indexes();

  if (failures == 0) {
    std::printf("PASS kb_core (%d checks)\n", checks);
    return 0;
  }
  std::printf("FAIL kb_core (%d of %d checks failed)\n", failures, checks);
  return 1;
}
