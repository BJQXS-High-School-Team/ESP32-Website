#pragma once

#include "NativeText.h"

#include "PsramString.h"

// Pages live on the relay host (esp32.zuoqirun.top) so they survive a power cut.
// The board is the editor: it pulls a page into PSRAM, serves it from /p/<name>,
// and pushes whatever it changed back. Everything below is synchronous and
// blocking - call it from a request handler, not from the render path.
namespace Cloud {
struct Item {
  String name;
  size_t bytes = 0;
  uint32_t updated = 0;
};

// False when no key was compiled in, so the UI can say so instead of timing out.
// 开机调一次：建那把串行化云端请求的互斥锁（两个任务共用一条 TLS 连接）。
void begin();

bool configured();

// GET /api/pages  →  fills `out` with at most `max` entries, newest first.
bool list(Item* out, size_t max, size_t& count, String& err);

// GET /api/pages/<name>  →  the page source, via PSRAM.
bool pull(const String& name, PsramString& out, String& err);

// PUT /api/pages/<name>  →  body is the page itself.
bool push(const String& name, const char* html, size_t len, String& err);

// DELETE /api/pages/<name>
bool drop(const String& name, String& err);

// GET /api/fw/latest  ->  the newest firmware the relay holds for this env.
bool fwLatest(String& version, String& url, String& sha, size_t& bytes, String& err);

// POST /api/fw/result  ->  tell the relay how an update went.
bool fwReport(const String& version, bool ok, const String& message, String& err);

// GET /api/search?q=…&n=…  →  the relay's JSON answer, untouched.
bool search(const String& query, int count, PsramString& out, String& err);

// 空闲的会话要放掉。一条 TLS 会话常驻四十多 KB **内部堆**（mbedTLS 的收发缓冲 +
// 证书校验的工作区），可它在两次云端请求之间一点用都没有 —— 实测它把板子压到
// `heap.free 13380 / min 308`，而 /api/agent 的准入线是 45 KB（AI_AGENT_MIN_FREE_HEAP），
// 于是"云端可用"和"agent 能用"变成了二选一。由 loop 每 5 秒叫一次：拿不到锁说明
// 有请求正在跑，那就别打扰，等下一轮。
void idle();

// ---- the cloud API (/api/v1/…), authenticated by a device token -------------
//
// 上面那一组用共享的 X-Board-Key：那份 key 编译在每一块板子里、只够读公开页面。
// 同步和备份动的是一块板子自己的数据，所以走按设备签发的令牌：能单独吊销，
// 丢了一块板子不必让所有板子换 key。令牌在 include/Secrets.h 的
// SECRET_CLOUD_DEVICE_TOKEN（那台服务器上 `main.py device-add` 打印过它）。
bool apiConfigured();
bool apiGet(const String& path, PsramString& out, int& status, String& err);
bool apiPut(const String& path, const char* body, size_t len, PsramString& out, int& status,
            String& err);
bool apiPost(const String& path, const char* body, size_t len, PsramString& out, int& status,
             String& err);
bool apiDelete(const String& path, PsramString& out, int& status, String& err);
}  // namespace Cloud
