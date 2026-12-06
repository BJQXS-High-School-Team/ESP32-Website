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

String statusJson();
}  // namespace CloudSync
