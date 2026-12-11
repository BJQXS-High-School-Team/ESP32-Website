// 同步的纯逻辑：本地优先，谁该发给谁、谁跟谁冲突、断网时排哪条队。
//
// 这块板子先写本地，同步是"之后的、可选的、要用户点头的"（GOAL §13.4）。
// 所以这里没有网络代码，只有一张决定表：给定本地和远端各有什么、上次同步时
// 是什么，算出这一步该推、该拉、该删，还是该停下来问人。
//
// 三条原则写死在代码里：
//   1. 只有一边改过就没冲突。冲突的唯一定义是"上次同步之后，两边都变了"，
//      所以每条记录必须记住上次同步时的 hash（base_hash）——只比 mtime 会
//      在时钟不准的板子上把顺序判反。
//   2. 冲突不静默选边。远端那一份会被改名留档（<key>@conflict），本地那份
//      继续占着原名：用户手里的是板子，他改的东西不该被服务器悄悄盖掉；
//      而服务器上的那一份也不能丢，因为那可能是另一台设备刚写的。
//   3. 删除是一等动作，不是"内容变短了"。墓碑带着时间戳走，否则删掉的东西
//      会在下一次同步时被对面"补"回来。
#ifndef PROTOCOL_SYNC_CORE_H
#define PROTOCOL_SYNC_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 96 而不是 32：一张表得装得下"云端和我自己都有多少东西"。32 条时实测
// 板子上已经有 47 个可同步对象，多出来的那些永远进不了表，也就永远推不上去。
//
// 192 而不是 96：同样的道理第二次发生。2026-12-12 备份那边数出这块板子有 **137 个
// 可备份对象**（同步对象还要多几个），而这里还是 96 —— 日志里是
// `sync table full (96 records) - wsmrgp941-tpwfs0a has nowhere to go`，
// `/api/sync` 回 `records 96`、`conflicts 6`，一次同步 `stopped early after 42 pushed`。
// 128 格紧贴着 137 这个数字，留不出新对象的余量；192 在 PSRAM 里约 15 KB。
#define SYNC_MAX_RECORDS 192
#define SYNC_NAME_MAX 48      // 一条记录在同步层的名字（sess0 / wskb / page.demo）
#define SYNC_QUEUE_MAX 16
#define SYNC_WHY_MAX 96
#define SYNC_PATH_MAX 96      // 冲突留档名：原名 + "@conflict" + 时间
#define SYNC_EXPORT_MAX (4 * 1024)
#define SYNC_TOTAL_BYTES (512u * 1024u)
#define SYNC_RECORD_BYTES (64u * 1024u)
#define SYNC_RETRY_MAX 5

// 一条记录这一步该做什么。名字会进日志和 JSON，改名字等于改协议。
typedef enum {
  SYNC_SKIP = 0,
  SYNC_PUSH,          // 本地有、远端没有，或者本地改过而远端没动
  SYNC_PULL,          // 远端有、本地没有，或者远端改过而本地没动
  SYNC_CONFLICT,      // 上次同步后两边都改了
  SYNC_DELETE_LOCAL,  // 远端墓碑比本地新
  SYNC_DELETE_REMOTE, // 本地墓碑比远端新
  SYNC_ACTION_COUNT
} sync_action_t;

typedef enum {
  SYNC_OK = 0,
  SYNC_ERR_FULL,
  SYNC_ERR_EXISTS,
  SYNC_ERR_NOT_FOUND,
  SYNC_ERR_INVALID,
  SYNC_ERR_QUOTA,
  SYNC_ERR_TOO_BIG,
  SYNC_ERR_STATE
} sync_status_t;

typedef struct {
  bool used;
  char key[SYNC_NAME_MAX + 1];
  uint32_t local_hash;   // 0 表示本地没有这条
  uint32_t remote_hash;  // 0 表示远端没有这条
  uint32_t base_hash;    // 上次同步完成时的 hash：冲突判定的唯一依据
  uint32_t local_mtime;
  uint32_t remote_mtime;
  uint32_t bytes;
  bool local_deleted;    // 本地墓碑（内容已删，只留这个记号）
  bool remote_deleted;   // 远端墓碑
  // 云端这一条的版本号，0 = 还没在云端见过它。下一次 PUT/DELETE 要用它当
  // `base`：云端拒绝基于过期版本的写入，没有这个数字，板子就得为了问一个
  // 它其实已经见过的号码再下载一次。
  int32_t remote_version;
} sync_record_t;

typedef struct {
  sync_record_t items[SYNC_MAX_RECORDS];
  uint16_t count;
  uint32_t last_sync;
  uint32_t total_bytes;  // 本地这份数据占了多少：配额按它算
} sync_state_t;

typedef enum {
  SYNC_OP_PUSH = 0,
  SYNC_OP_PULL,
  SYNC_OP_DELETE_REMOTE,
  SYNC_OP_DELETE_LOCAL,
  SYNC_OP_COUNT
} sync_op_t;

typedef struct {
  bool used;
  uint8_t op;                // sync_op_t
  char key[SYNC_NAME_MAX + 1];
  uint32_t hash;
  uint8_t attempts;
  uint32_t next_try;         // epoch 秒；0 表示马上可以试
} sync_job_t;

typedef struct {
  sync_job_t jobs[SYNC_QUEUE_MAX];
  uint16_t count;
} sync_queue_t;

void sync_init(sync_state_t* s);
void sync_queue_init(sync_queue_t* q);

const char* sync_action_name(sync_action_t a);
const char* sync_op_name(sync_op_t op);
const char* sync_status_name(sync_status_t st);
const char* sync_status_text(sync_status_t st);

// 记录名：小写字母/数字/._-，1..SYNC_NAME_MAX，首字符不能是点（避免和隐藏名混淆）。
bool sync_name_ok(const char* name, size_t len);

// 一个远端地址不能同时被两条记录用：调用方拿它做键。
bool sync_key_taken(const sync_state_t* s, const char* key, size_t len);

sync_record_t* sync_find(sync_state_t* s, const char* key, size_t len);
const sync_record_t* sync_find_const(const sync_state_t* s, const char* key, size_t len);
sync_status_t sync_upsert(sync_state_t* s, const char* key, size_t len, sync_record_t** out);

// 决定表。纯函数：同样的输入永远同样的答案，这样才能写测试。
sync_action_t sync_decide(const sync_record_t* r);

// 计划：遍历所有记录，把非 SKIP 的动作按 key 字典序输出。返回条数。
size_t sync_plan(const sync_state_t* s, sync_action_t* actions, const char** keys,
                 size_t cap);

// 冲突留档名：<key>@conflict-<mtime 的 base36>。同一秒的两次冲突靠调用方去重。
bool sync_conflict_name(const sync_record_t* r, char* out, size_t cap);

// 配额：推一条之前问一次。bytes 是这条的大小，used 是已经推上去的。
sync_status_t sync_check_push(uint32_t bytes, uint32_t used);

// 队列：断网时把动作排进去，恢复后按顺序重放，失败按指数退避。
sync_status_t sync_queue_add(sync_queue_t* q, sync_op_t op, const char* key, size_t len,
                             uint32_t hash);
size_t sync_queue_due(const sync_queue_t* q, uint32_t now, sync_job_t* out, size_t cap);
bool sync_queue_done(sync_queue_t* q, const char* key, size_t len);
sync_status_t sync_queue_retry(sync_queue_t* q, const char* key, size_t len, uint32_t now);
size_t sync_queue_pending(const sync_queue_t* q);

// 导出：用户要能把自己的数据整份拿走（GOAL §13.4 的"数据导出"）。
size_t sync_export(const sync_state_t* s, const sync_queue_t* q, char* out, size_t cap);

// 状态可回放：掉电后要能说清"上次同步到哪了"。
size_t sync_serialize(const sync_state_t* s, const sync_queue_t* q, char* out, size_t cap);
sync_status_t sync_parse(const char* text, size_t len, sync_state_t* s, sync_queue_t* q,
                         char* why, size_t why_cap);

#ifdef __cplusplus
}
#endif

#endif  // PROTOCOL_SYNC_CORE_H
