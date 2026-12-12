// 工作区（Phase 5：Artifacts 与 App Studio）的纯逻辑。
//
// 这里只做"能算出来的事"：名字和路径合不合法、一个补丁该不该打、版本表怎么排、
// 索引怎么落到一段文本里再读回来。文件内容不在这里——它属于存储层，索引只记大小
// 和指纹。一个 7 MB 的 flash 装不下"把整个项目读进内存再改"的做法，而索引是几 KB。
//
// 为什么补丁是"找一段文字、换一段文字"，而不是完整的 unified diff：板子上的补丁
// 是模型写出来的。模型写 unified diff 时行号和上下文经常差一行，而差一行的补丁
// 要么打歪、要么被拒；"这段原文换成这段新文"只有一个失败模式——找不到或者
// 找到多处——而这两种都能说清楚，用户改一下就能重试。多处必须拒绝：悄悄改第一处
// 是最坏的结果，因为文件看起来"改成功了"。
#ifndef WORKSPACE_CORE_H
#define WORKSPACE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 口头禅：板子上的上限都是"够用且说得清"。4 个项目 × 24 个文件是
// 7 MB flash 里还能留住照片和会话的规模；版本 6 份是因为一份快照要么是
// 全量副本（那就得算进配额），要么只是一个可回滚的标记（那就不该多）。
#define WS_MAX_PROJECTS 4
#define WS_MAX_FILES 24
#define WS_MAX_VERSIONS 6
#define WS_NAME_MAX 20      // 项目名
#define WS_TITLE_MAX 32     // 项目标题（可以带中文）
#define WS_PATH_MAX 64      // 相对路径，含子目录
#define WS_SEG_MAX 24       // 单段目录名/文件名
#define WS_VERSION_MAX 12   // 版本 id
#define WS_WHY_MAX 96
#define WS_SEARCH_MAX 16
#define WS_PATCH_MAX (96 * 1024)
// ws1 需要容纳 4 个项目、96 个最长路径及 24 个版本条目。
#define WS_INDEX_MAX (12 * 1024)

typedef struct {
  bool used;
  char path[WS_PATH_MAX + 1];
  uint32_t bytes;
  uint32_t mtime;
  uint32_t hash;  // FNV-1a，用来判断"内容真的变了没有"
} ws_file_t;

typedef struct {
  bool used;
  char id[WS_VERSION_MAX + 1];
  char label[WS_TITLE_MAX + 1];
  uint32_t created;
  uint16_t files;
  uint32_t bytes;
} ws_version_t;

typedef struct {
  bool used;
  char name[WS_NAME_MAX + 1];    // 也是 URL 段，所以只能是小写字母/数字/连字符
  char title[WS_TITLE_MAX + 1];  // 给人看的，可以是中文
  char root[WS_PATH_MAX + 1];    // 入口文件，默认 index.html
  char published[WS_VERSION_MAX + 1];  // 线上版本 id，空 = 未发布
  uint32_t created;
  uint32_t updated;
  uint16_t version_count;
  ws_file_t files[WS_MAX_FILES];
  ws_version_t versions[WS_MAX_VERSIONS];
} ws_project_t;

typedef struct {
  ws_project_t items[WS_MAX_PROJECTS];
} ws_state_t;

typedef enum {
  WS_OK = 0,
  WS_ERR_FULL,       // 项目名额满了
  WS_ERR_EXISTS,     // 同名项目/文件已存在
  WS_ERR_NOT_FOUND,
  WS_ERR_INVALID,    // 名字或参数不合法
  WS_ERR_PATH,       // 路径不合法（含 ..、绝对路径、空段、太长）
  WS_ERR_VERSION,    // 版本不存在
  WS_ERR_FILES,      // 文件数满了
  WS_ERR_TOO_BIG,
  WS_ERR_STATE       // 序列化/解析的状态不对
} ws_status_t;

const char* ws_status_name(ws_status_t st);
const char* ws_status_text(ws_status_t st);

// 项目名：小写字母开头，只能有 a-z 0-9 和 '-'，1..20 字节。它既是目录名也是 URL 段，
// 大写会在大小写不敏感的文件系统上变成两个项目。
bool ws_project_name_ok(const char* name, size_t len);

// 相对路径：用 '/' 分段，每段 1..24 字节，[A-Za-z0-9._-]，不许空段、不许 '.'/'..'、
// 不许开头 '/'、不许结尾 '/'、不许反斜杠和控制字符。总长约 64 字节。
// 大写是允许的（前端项目里 Readme.md 很常见），比较时按字节精确比较。
bool ws_path_ok(const char* path, size_t len);

// ---- 版本清单 ----------------------------------------------------------
// 发布时 writeManifestLocked() 把"这一刻每个文件的路径、内容哈希、字节数"
// 写成一个值：第一行是格式头 "v1"，之后每行 `路径|十六进制 hash|字节数`。
// 解析它原本有三个地方各写一遍（线上首页、回收正文前的检查、回滚），
// 三份的严格程度还不一样——回滚那份是把表头当成坏行，所以 2026-12-09
// 之前 workspace_rollback 在任何真实清单上都会回"清单读不懂"。
//
// 现在只有这一份：格式头、空行跳过；其余每一行都必须过 ws_path_ok()、
// 哈希必须是非零的 1-8 位十六进制、字节数必须不超过 max_bytes；
// 路径不许重复（重复会让一个项目出现两个同路径的文件，后续读写都会错乱）。
// 返回文件数；格式不对返回 -1。
int ws_manifest_parse(const char* text, size_t len, ws_file_t* out, int max_files,
                      uint32_t max_bytes);

// 只找一条：返回 1 找到、0 没有、-1 清单读不懂。
int ws_manifest_lookup(const char* text, size_t len, const char* path, size_t path_len,
                       uint32_t* hash, uint32_t* bytes);

// 清单里有没有这个正文哈希（回收 blob 之前要问，见 src/WorkspaceStore.cpp）。
bool ws_manifest_has_hash(const char* text, size_t len, uint32_t hash);

// 扩展名到 Content-Type。返回的是静态字符串，不需要释放。
const char* ws_content_type(const char* path, size_t len);

void ws_init(ws_state_t* s);

uint32_t ws_hash(const void* data, size_t len);

int ws_find(const ws_state_t* s, const char* name, size_t len);
int ws_count(const ws_state_t* s);

// now 是"当前秒"，0 表示没有时钟（板子刚启动、NTP 还没对）。核心不猜时间。
int ws_create(ws_state_t* s, const char* name, size_t len, const char* title, size_t title_len,
              uint32_t now, char* why, size_t why_cap);
ws_status_t ws_set_title(ws_project_t* p, const char* title, size_t len);
ws_status_t ws_set_root(ws_project_t* p, const char* root, size_t len);
ws_status_t ws_remove(ws_state_t* s, const char* name, size_t len);

int ws_file_find(const ws_project_t* p, const char* path, size_t len);
uint32_t ws_project_bytes(const ws_project_t* p);

// 写一个文件的索引条目。changed 告诉你内容是不是真的变了（大小和指纹都一样就不变），
// 因为"保存了一次但一个字没改"不该产生新版本，也不该刷新 mtime。
ws_status_t ws_file_put(ws_project_t* p, const char* path, size_t len, uint32_t bytes, uint32_t hash,
                        uint32_t now, bool* changed);
ws_status_t ws_file_remove(ws_project_t* p, const char* path, size_t len);
ws_status_t ws_file_rename(ws_project_t* p, const char* from, size_t from_len, const char* to,
                           size_t to_len);

typedef struct {
  char project[WS_NAME_MAX + 1];
  char path[WS_PATH_MAX + 1];
  uint32_t hits;
} ws_hit_t;

// 内容搜索：只按文件名找（正文在存储层，核心看不到），大小写不敏感的 ASCII 子串。
// 返回命中数；out 可以传 NULL 只问数量。
size_t ws_search(const ws_state_t* s, const char* needle, size_t len, ws_hit_t* out, size_t cap);

typedef enum {
  WS_PATCH_OK = 0,
  WS_PATCH_NOT_FOUND,   // 那段原文找不到
  WS_PATCH_AMBIGUOUS,   // 找到了不止一处
  WS_PATCH_EMPTY,       // find 是空的（空串会匹配每一处）
  WS_PATCH_TOO_BIG      // 结果超出缓冲区
} ws_patch_t;

const char* ws_patch_name(ws_patch_t r);
const char* ws_patch_text(ws_patch_t r);

size_t ws_patch_count(const char* text, size_t len, const char* find, size_t find_len);
ws_patch_t ws_patch_apply(const char* text, size_t len, const char* find, size_t find_len,
                          const char* repl, size_t repl_len, char* out, size_t cap,
                          size_t* out_len, size_t* hits);

// 版本：add 记一份"当前所有文件"的形状（不是内容——内容由存储层按 id 落盘），
// 满了就顶掉最早的一份，因为最新的一份才可能被回滚回去。
ws_status_t ws_version_add(ws_project_t* p, const char* label, size_t label_len, const char* id,
                           size_t id_len, uint32_t now);
int ws_version_find(const ws_project_t* p, const char* id, size_t len);
ws_status_t ws_publish(ws_project_t* p, const char* id, size_t len);

// 明确下线的标记：`published` 里放它而不是空串，才能把"从没发布过"和"发布过、
// 后来被拿下来了"分开 —— 前者把草稿给作者看（这是建完项目到发布之间的唯一视图），
// 后者对任何人都是 404。版本 id 只用字母数字（见 ws_version_new），
// 所以 "-" 永远撞不上真版本。
#define WS_OFFLINE_MARK "-"
bool ws_published_offline(const ws_project_t* p);
ws_status_t ws_unpublish(ws_project_t* p);

// 索引的落盘格式：一行一个项目，行内 '|' 分段，末尾是标题（所以标题里有 '|' 也无所谓）。
// 第一行是魔数 + 记录条数，用来发现半截写入。
size_t ws_serialize(const ws_state_t* s, char* out, size_t cap);
ws_status_t ws_parse(const char* text, size_t len, ws_state_t* out, char* why, size_t why_cap);

#ifdef __cplusplus
}
#endif

#endif  // WORKSPACE_CORE_H
