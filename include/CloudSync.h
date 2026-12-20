#pragma once

#include "NativeText.h"

#include "CaptureLog.h"

// 把这块板子上的东西和云端对齐（Phase 6.8）。
//
// 谁做决定：protocol/sync_core 的决定表（两边谁改过、谁该动）加上
// protocol/cloudlink_core 的清单解析。这里只做三件事：发请求、按决定动本地、
// 把结果记回同步表。所有网络调用都是阻塞的，一个请求一个连接。
namespace CloudSync {
struct Stats {
  int pushed = 0;     // 本地 → 云端
  int pulled = 0;     // 云端 → 本地
  int deleted = 0;    // 任意方向的删除，两种情况都算一条
  int skipped = 0;    // 两边一样，什么都不用做
  int conflicts = 0;  // 两边都改过：谁都不动，等人决定
  int objects = 0;    // 云端一共有多少条
  uint32_t at = 0;    // 这一轮开始的时间
  bool ok = false;
};

void begin(CaptureLog* log);
bool ready();  // 有设备令牌、同步表也起来了

// 跑一轮。失败时 why 是一句中文，且表里的东西不会被改成"已经同步"。
bool run(Stats* out, char* why, size_t whyCap);

// 排一轮同步（Phase 6.8h）。**不在这里跑**：一轮实测要 40–70 秒（TLS 握手 +
// 157 条逐条 GET/PUT），而 HTTP 请求要跨着这一整轮活着。中间隔着 C5 转发器，
// 它对"已经收到请求、还没写回一个字节"的连接只等 40 秒 —— 于是客户端拿到
// `RemoteDisconnected`，板子那边却还在老老实实地同步（日志里能看到
// `done: 36 pushed, …` 就在客户端断掉之后）。
//
// 所以路由只负责排队，真正跑在 taskCloud 那一拍里（每 5 秒一次）。结果看
// `GET /api/cloud` 的 `last`：`at/pushed/pulled/conflicts` 就是这一轮的账。
// 同一时刻只排一轮：已经在跑或已经排上，都回 false + 一句中文。
bool requestRun(char* why, size_t whyCap);

// 现在有没有一轮在跑、有没有排着的。给 statusJson 和测试用。
bool running();
bool queued();

// 把当前内容打成一个包推到云端（POST /api/v1/backups）。包的内容和
// /api/backup/export 下载的是同一份字节，只是不经过浏览器。
bool pushBackup(char* why, size_t whyCap, size_t* bytes, int* backupId);

// 云端有哪几份包（GET /api/v1/backups）。回的是服务器原样的 JSON：
// {"ok":true,"count":3,"backups":[{"id":9,"label":"board","bytes":9957,…}]}。
// 不在板上解析，因为这个回答只有人要看，机器要用的是下面的 restore()。
bool listBackups(String* json, char* why, size_t whyCap);

// 把云端某一份包取回来，喂进和页面上传同一条通道，再按 restore 的规矩落地。
// dryRun 只报数不动盘；apply 会先校验整包，任何一条不对就整体拒绝——"尽量恢复"
// 不是恢复，是一半旧一半新。
struct Restore {
  size_t bytes = 0;
  int added = 0;
  int overwritten = 0;
  int skipped = 0;
  int refused = 0;
  bool dryRun = false;
};
bool restore(int backupId, bool dryRun, Restore* out, char* why, size_t whyCap);

// 等决定的那几条：GET /api/cloud/conflicts 用。只报事实（哪一条、两边各多大、
// 各自的时间），不替人挑。判定用的是 sync_core 的决定表，与 run() 完全同一套，
// 所以这里列出来的就是 run() 会跳过的那几条。
//
// 用的是表里最后一次同步的结论，不重扫：重扫一次要逐条读正文（板上实测 18 秒），
// 而这页要在一秒内回答"有几条在等我"。
String conflictsJson();

// 替人执行一次决定，只动这一条：
//   keepLocal = true  → 把本地这一份推到云端（base 用表里记的 remote_version）
//   keepLocal = false → 把云端那一份取下来覆盖本地
// 别的记录一概不碰，所以它可以在整轮同步跑不了的情况下把一条死结解开。
bool resolve(const char* key, bool keepLocal, char* why, size_t whyCap);

// 一次解掉"此刻列在 /api/cloud/conflicts 上的每一条"（Phase 6.8g）。
//
// 为什么批量是安全的：它动的键不是调用方给的，是刚刚现取云端清单、再用与
// conflictsInto() 同一个 cl_plan() 算出来的那一批——也就是页面上正摆着让人
// 一条条看的那批。没有"藏起来的行"被顺手改掉。
//
// 返回值是解掉的条数；一条都没解掉而 failed > 0 时返回 0 并写 why。逐条失败
// 不中断，失败的条数记在 *failed 里（页面据此说"解了 3 条，2 条还在"）。
int resolveAll(bool keepLocal, int* failed, char* why, size_t whyCap);

// 定时同步（Phase 6.8c）。默认关闭：一轮同步要开一条 TLS 会话（约 38 KB 内部
// RAM），它得和模型回合、备份导出、上行流量一起分这点内存。让人先决定它值不值。
//
// 配置存在 `cauto` 这个对象里（一行十进制分钟数，0 = 关）。它不是可同步对象，
// 所以这个开关只属于这台板子——"我多久自己跑一次"不是数据，是使用方式。
uint32_t autoMinutes();
bool setAutoMinutes(uint32_t minutes, char* why, size_t whyCap);
// 距下一轮还有多少秒（0 = 没排），给 /api/cloud 用。
uint32_t autoNextInSeconds();
// 由 taskCloud 每 5 秒调一次：到点了就自己跑一轮，条件不满足就说明原因。
bool due();
void poll();

String statusJson();
}  // namespace CloudSync
