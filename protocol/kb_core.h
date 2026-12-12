// 知识库的纯逻辑：文档索引、分块、切词和 BM25 打分。
//
// 分工写在最前面，因为它决定了这个文件里"没有"什么：
//   - 解析（PDF/DOCX/图片 OCR）不在这里，也不在板子上。GOAL §14 要求大文件解析、
//     OCR 和复杂计算放到浏览器或获准的服务器，板子只做索引、元数据、分块、
//     检索、上下文组织和引用。
//   - 正文不进这里：分块的字节存在 `storage_core` 里，这张表只记"第几个文档的
//     第几块、在正文里从哪到哪、多少字节、切出多少词"。
//   - 打分只算数学，不做 IO。调用方把一块正文切好词、数好词频，再问这里要分。
//
// 中文检索用**二元组**（bigram）而不是分词：板子上没有词典，而 bigram 不需要
// 词典就能让"内存不足"命中"内存"和"存不"，召回够用、代价可控。代价是词表变长，
// 所以每块的词数上限（KB_CHUNK_TOKENS）是有意义的近似值，不是精确值。
//
// 所有数组都是固定大小：一块要跑几周的板子，不该在检索时问堆要内存。
#ifndef PROTOCOL_KB_CORE_H_
#define PROTOCOL_KB_CORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KB_MAX_DOCS 16
#define KB_MAX_CHUNKS 96
#define KB_ID_MAX 12
#define KB_TITLE_MAX 48
#define KB_TERM_MAX 20      // 一个词最长 20 字节（ASCII 词或 10 个汉字的 bigram 串不现实，够用）
#define KB_TERMS_MAX 8      // 一次查询最多 8 个词：再多，BM25 的权重就被噪声主导
#define KB_CHUNK_BYTES (4 * 1024)
#define KB_DOC_BYTES (256 * 1024)
#define KB_HITS_MAX 6
#define KB_SNIPPET_MAX 240
#define KB_WHY_MAX 96

// 文档类型。检索不区分解析，但引用要写清楚"这是 Markdown 还是 PDF"。
typedef enum {
  KB_TYPE_TEXT = 0,
  KB_TYPE_MARKDOWN = 1,
  KB_TYPE_JSON = 2,
  KB_TYPE_PDF = 3,
  KB_TYPE_DOCX = 4,
  KB_TYPE_IMAGE = 5,
  KB_TYPE_HTML = 6,
  KB_TYPE_COUNT
} kb_type_t;

typedef enum {
  KB_OK = 0,
  KB_ERR_FULL = 1,
  KB_ERR_EXISTS = 2,
  KB_ERR_NOT_FOUND = 3,
  KB_ERR_INVALID = 4,
  KB_ERR_TOO_BIG = 5,
  KB_ERR_CHUNKS = 6,
  KB_ERR_STATE = 7
} kb_status_t;

typedef struct {
  bool used;
  char id[KB_ID_MAX + 1];
  char title[KB_TITLE_MAX + 1];
  uint8_t type;
  uint8_t bank;      // 替换正文时交替使用两组存储名。
  uint16_t chunks;
  uint32_t bytes;
  uint32_t mtime;
} kb_doc_t;

typedef struct {
  bool used;
  uint8_t doc;
  uint32_t offset;   // 正文里的起始字节
  uint32_t bytes;
  uint16_t tokens;   // 切出来的词数（BM25 的 dl）
} kb_chunk_t;

typedef struct {
  kb_doc_t docs[KB_MAX_DOCS];
  kb_chunk_t chunks[KB_MAX_CHUNKS];
  uint32_t total_bytes;
} kb_state_t;

typedef struct {
  char term[KB_TERM_MAX + 1];
  uint8_t len;
} kb_term_t;

typedef struct {
  uint8_t doc;
  uint16_t chunk;
  float score;
  uint16_t hits;     // 这块里命中了查询的几个词，用来给"为什么是它"一个说法
} kb_hit_t;

void kb_init(kb_state_t* s);
const char* kb_status_name(kb_status_t st);
const char* kb_status_text(kb_status_t st);
const char* kb_type_name(kb_type_t t);
kb_type_t kb_type_from_name(const char* name, size_t len);
const char* kb_type_mime(kb_type_t t);

// id 是全小写的 6..12 位 [a-z0-9]，由调用方生成（板子上的随机数够用）。
bool kb_id_ok(const char* id, size_t len);

int kb_doc_find(const kb_state_t* s, const char* id);
int kb_doc_count(const kb_state_t* s);
uint32_t kb_doc_chunks_bytes(const kb_state_t* s, int doc);

// 加一个文档（不含正文）。id 重复返回 KB_ERR_EXISTS 并给出现成的下标。
kb_status_t kb_doc_add(kb_state_t* s, const char* id, const char* title, kb_type_t type,
                       uint32_t bytes, uint32_t mtime, char* why, size_t why_cap);
// 删文档同时删掉它的所有块；别处的块下标保持不变。
kb_status_t kb_doc_remove(kb_state_t* s, const char* id);
kb_status_t kb_doc_touch(kb_state_t* s, const char* id, uint32_t bytes, uint32_t mtime);

// 给第 doc 个文档加一块。块按加入顺序排在文档的块序列末尾。
kb_status_t kb_chunk_add(kb_state_t* s, int doc, uint32_t offset, uint32_t bytes, uint16_t tokens,
                         char* why, size_t why_cap);
// 第 doc 个文档的第 n 块在 chunks[] 里的下标；没有返回 -1。
int kb_chunk_at(const kb_state_t* s, int doc, int n);

// 切词：ASCII 词按字母数字串切、转小写、长度 >= 2；中文按相邻两个汉字组成 bigram
// （UTF-8 下一个汉字 3 字节，所以按"字符"而不是按"字节"配对，否则生成的全是跨字节
// 的垃圾）。这是"宁可多召回"的取舍，不是精确分词。返回写进 out 的词数（不合并重复，
// 到 cap 就停 —— 它是词流，不是词表）。
size_t kb_tokenize(const char* text, size_t len, kb_term_t* out, size_t cap);
// 一段正文有多少个词（BM25 的 dl）。只数不存，所以不占内存。
uint32_t kb_count_tokens(const char* text, size_t len);
// 清点一段正文里 terms[i] 各出现几次；返回命中的不同词数。单个汉字的词（长 3 字节的
// UTF-8 字符）走子串查找：bigram 建不了这种词，可"内存 堆"就是这么问的。
size_t kb_count_terms(const char* text, size_t len, const kb_term_t* terms, size_t term_count,
                      uint16_t* counts);
// 查询串切成最多 KB_TERMS_MAX 个**不重复**的词；返回词数（0 表示这个查询没有可用词）。
size_t kb_query_terms(const char* query, size_t len, kb_term_t* out, size_t cap);

// BM25。idf 用 ln(1 + (N - df + 0.5) / (df + 0.5))，永远为正，避免公共词把分数压成负数。
float kb_idf(float n_docs, float df);
float kb_bm25(float tf, float dl, float avgdl, float idf);
// 把一条命中按分数从高到低插进 hits[]（长度 *count，容量 cap），返回是否插入。
bool kb_hits_push(kb_hit_t* hits, size_t* count, size_t cap, uint8_t doc, uint16_t chunk,
                  float score, uint16_t hits_matched);

// 序列化：`kb1|<行数>\n` 然后 D|… / C|… 一行一个。最后一段字段读到行尾，
// 所以标题里带 `|` 不会错位。解析失败一律清空 state（半截的索引比没有更危险）。
size_t kb_serialize(const kb_state_t* s, char* out, size_t cap);
kb_status_t kb_parse(const char* text, size_t len, kb_state_t* out, char* why, size_t why_cap);

#ifdef __cplusplus
}
#endif

#endif  // PROTOCOL_KB_CORE_H_
