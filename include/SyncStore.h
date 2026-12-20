// 同步的本机那一半：把板上存着的东西列成"可同步对象"，导出成一份能搬走的包，
// 导入时按 sync_core 的决定表应用，冲突留档而不是选边。
//
// 为什么是"包"而不是"直连"：这块板子今天没有云侧端点。`esp32.zuoqirun.top`
// 只有页面中继（`/api/pages`、`/api/search`、`/healthz`），没有账号、没有会话、
// 没有同步接口，云侧要加的东西不在这个仓库里。所以能交付、能验证的那一半是
// "决定谁该动 + 冲突怎么留档 + 断网时排哪条队"，传输以后接任何一种都只是把
// 这些字节搬过去。
//
// 三条边界写在这里：
//   1. 不是所有 storage 值都同步。应用令牌 `wst*` **绝不同步**：它是本机凭证，
//      搬到另一台设备等于给别人冒充这个应用的权力。技能配置 `skl`、日志流也不动。
//   2. 一次最多搬 SYNC_BUNDLE_BODY_MAX 的正文。响应体在堆上，32 × 64 KB 会把
//      一块只剩 78 KB 堆的板子直接打崩；搬不完的条数如实报出来。
//   3. mtime 来自同步表，不来自文件系统：LittleFS 没有可用的 mtime，重启即归零。
//      扫描时发现"内容和上次记的不一样"才把 local_mtime 推到现在，这样
//      sync_decide 的墓碑比较才有意义。
#ifndef SYNCSTORE_H
#define SYNCSTORE_H

#include "NativeText.h"

#include "PsramString.h"
#include "sync_core.h"

class CaptureLog;

namespace SyncStore {

// 一次导出最多带多少正文（字节）。不是配额，是"这一份包能不能放进一个响应"：
// 响应体是 String，堆上一次只肯给这么一块连续内存；搬不完的条数如实报出来。
// 256 KB, not 16 KB. The budget is the SUM of every body in one bundle, so at
// 16 KB a single 30 KB workspace file could never be exported at all - it was
// dropped without a word, and the sync table counted it as "not sent" forever.
// The bundle lives in PSRAM (8 MB) and leaves through the raw response path, so
// a bigger budget costs memory nobody else is using.
constexpr size_t kBundleBodyMax = 256 * 1024;

bool begin(CaptureLog* log);
bool ready();

// 这个名字该不该同步。白名单，不是黑名单：新加的 store 默认不同步。
bool syncable(const char* name, size_t len);

// {"ok":true,"ready":true,"records":N,"bytes":B,"queued":Q,"lastSync":T,...}
// scan=false reports the table as it stands and touches no files. That is
// the whole point: a status endpoint that re-hashes every syncable object
// took 14.7 s on this board (47 objects, three flash metadata reads each)
// and nobody could tell a slow board from a wedged one. Deciding "who
// changed" belongs to export/import, where the answer gets used.
String statusJson(bool scan = false);

// 把可同步对象导出成一份包（文本：状态头 + "#BODIES\n" + 按记录顺序的正文）。
// records = 实际带上的条数，leftOut = 因为正文预算没带上的条数。
bool exportBundle(PsramString* out, size_t* records, size_t* leftOut, char* why, size_t whyCap);

// 把一份包应用进来。applied = 写到本地的条数，conflicts = 留档的条数，
// queued = 排进离线队列等下一份包带走的条数，skipped = 什么都不用做的条数。
// ---- 云端那一半（Phase 6.8）用的接口 --------------------------------------
//
// 分工：云端的决定（谁该动、谁冲突）由 protocol/cloudlink_core 与 sync_core 的
// 决定表算，这里只负责"改本地、记结果"。四个 note* 都是原子的：先动存储，再改
// 表，最后落盘；任何一步失败都返回 false，而且不会留下半条记录——下一次同步
// 会重新算出来，而不是基于一个编出来的状态继续。
// 同步之前先把本地重算一遍：表里的 local_hash 只有 scan 过才准，而新写的
// 对象根本还没进表。同步一次就是一次扫描——这是唯一能发现"本地多了一条"的
// 地方（导出/备份那条路只在被调用时顺带扫）。
bool rescan();
const sync_state_t* snapshot();
bool readObject(const char* key, PsramString* out);
bool eraseObject(const char* key);
bool notePulled(const char* key, const char* data, size_t len, uint32_t hash, int32_t version,
                uint32_t mtime);
bool notePushed(const char* key, uint32_t hash, uint32_t bytes, int32_t version, uint32_t mtime);
bool noteRemoteDeleted(const char* key, int32_t version, uint32_t mtime);
bool notePushedDeleted(const char* key, int32_t version, uint32_t mtime);

bool importBundle(const char* text, size_t len, size_t* applied, size_t* conflicts, size_t* queued,
                  size_t* skipped, char* why, size_t whyCap);

}  // namespace SyncStore

#endif  // SYNCSTORE_H
