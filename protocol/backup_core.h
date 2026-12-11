#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 备份归档（Phase 6.5）：一个文件装下这块板子的全部可恢复状态。
//
// 和 6.2 的同步不是一回事：
//  - 同步解决的是"两边都有、谁该动"，一条记录一条记录地决定，可以长期不同步；
//  - 备份解决的是"这块板子现在是什么样"，一次性、要么整份要么不动，用来换机、
//    重刷固件后恢复。
// 所以这里的格式不需要合并规则，需要的是一条硬约束：**长度先行、逐条校验**。
// 值里可以有换行、可以是二进制（账号哈希），所以框架不能靠"读到行尾"来切分；
// 每一条都是 `B|名字|字节数|哈希` + 恰好那么多原始字节。解包时长度不对、哈希不对
// 都当场拒绝，绝不"尽量恢复"——半份备份比没有备份更糟。
//
// 名字沿用 storage_core 的规则（≤48 字节），这样导出/导入可以和存储层一一对应。
#define BK_MAGIC "iflytek-backup/1"
// 一块板子上现在有 69 个可备份对象（48 个同步对象 + 页面 + 会话 + 工作区 + 知识库 + 工作流），
// 64 这个数字不是"够大"，是"刚好不够"：满了以后多出来的只会被记成 left out，而用户
// 看到的是一份"看起来完整"的包。上限要比现实高一个量级才有意义。
// 表里的条目数。2026-12-12 实测这块板子有 137 个可备份对象（128 个服务的会话、
// 页面、工作区、知识库都算在内），原来 128 格刚好在"备份看起来成功、其实少了
// 东西"的那条线上：丢掉的正是 `wsp`（工作区索引）。256 格在 PSRAM 里约 18 KB。
#define BK_MAX_ENTRIES 256
#define BK_NAME_MAX 48
#define BK_VALUE_MAX (64 * 1024)
#define BK_EXPORT_MAX (192 * 1024)
#define BK_BOARD_MAX 32
#define BK_WHY_MAX 96

typedef enum {
  BK_OK = 0,
  BK_ERR_FORMAT = 1,
  BK_ERR_VERSION = 2,
  BK_ERR_ENTRIES = 3,
  BK_ERR_NAME = 4,
  BK_ERR_VALUE = 5,
  BK_ERR_HASH = 6,
  BK_ERR_STATE = 7,
  BK_ERR_SIZE = 8
} bk_status_t;

// 一条记录在归档里的位置：`at` 是值的第一字节在整份文本里的下标。
typedef struct {
  bool used;
  char name[BK_NAME_MAX + 1];
  uint32_t bytes;
  uint32_t hash;
  size_t at;
} bk_entry_t;

typedef struct {
  bk_entry_t entries[BK_MAX_ENTRIES];
  uint16_t count;
  uint32_t created;
  uint32_t total_bytes;
  char board[BK_BOARD_MAX + 1];
} bk_archive_t;

// 导入时对一条记录该做什么。名字已经存在且内容一样就跳过——重刷固件后恢复时，
// 大部分记录其实没变，把它们全写一遍只是给 flash 增加磨损。
typedef enum { BK_SKIP = 0, BK_ADD = 1, BK_OVERWRITE = 2 } bk_action_t;

void bk_init(bk_archive_t* a);
const char* bk_status_name(bk_status_t s);
const char* bk_status_text(bk_status_t s);
const char* bk_action_name(bk_action_t a);

bool bk_name_ok(const char* name, size_t len);
uint32_t bk_hash(const char* data, size_t len);
bool bk_entry_add(bk_archive_t* a, const char* name, size_t len, uint32_t bytes, uint32_t hash,
                  size_t at, bk_status_t* st);
const bk_entry_t* bk_find(const bk_archive_t* a, const char* name, size_t len);

// 先写头（条目数、总字节、板子标识），再写每条记录。`bk_serialize` 一次写完；
// 缓冲区不够就整体失败并写 out[0]='\0'——半份备份不能被当成备份。
size_t bk_serialize(const bk_archive_t* a, const char* const* values, const uint32_t* lengths,
                    char* out, size_t cap);

// 解包：校验魔数、头字段、每条的长度与哈希。成功时 `a` 里带上每条值的偏移，
// `bk_value()` 才取得到字节。任何一条不对就清空 `a` 并返回错误。
bk_status_t bk_parse(const char* text, size_t len, bk_archive_t* a, char* why, size_t why_cap);
bool bk_value(const bk_archive_t* a, const char* text, size_t len, size_t index,
              const char** out, size_t* outLen);

bk_action_t bk_decide(bool exists, uint32_t existing_hash, uint32_t archive_hash);

// 恢复前的预演：把"会新增几条、覆盖几条、跳过几条"算清楚给人看，
// 因为恢复是一次性动作，用户按下去之前有权知道会发生什么。
typedef struct {
  uint16_t add;
  uint16_t overwrite;
  uint16_t skip;
  uint16_t refused;
} bk_plan_t;

void bk_plan_begin(bk_plan_t* p);
void bk_plan_note(bk_plan_t* p, bk_action_t action);

#ifdef __cplusplus
}  // extern "C"
#endif
