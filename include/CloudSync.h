#pragma once

#include <Arduino.h>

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

String statusJson();
}  // namespace CloudSync
