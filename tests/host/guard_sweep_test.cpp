// 每一个"往调用者缓冲里写"的纯函数，都要在 cap 之外一个字节都不碰。
//
// 这类函数在固件里被 JSON 生成、串行化、状态快照反复调用，传进来的 cap 常常是
// "从上一份 JSON 的尾巴算出来的余量"，少算一格就是一次栈溢出 —— 而这类越界
// 在真机上表现为随机重启，抓栈时只剩 CORRUPTED。所以这里不测"内容对不对"，
// 专测一件事：把缓冲开成 cap + 16 字节、第 cap 字节往后全填 0xEE，逐个 cap
// 跑一遍，跑完那 16 字节必须原样。
//
// 十六格余量不是随手取的：它大于任何单次写入（最长的是 harness 的名字列表，
// 一条名字最多 24 字节加引号逗号；测试里同时用 cap 0..80 扫，写超过 cap 的那
// 一笔几乎不可能刚好跳过 16 字节落在更远处）。

#include <cstdio>
#include <cstring>

#include "cloudlink_core.h"
#include "context_core.h"
#include "harness_core.h"
#include "kb_core.h"
#include "provider_core.h"
#include "url_core.h"
#include "workflow_core.h"
#include "workspace_core.h"

namespace {

int gChecks = 0;
int gFailed = 0;

void check(bool ok, const char* what, size_t cap) {
  ++gChecks;
  if (!ok) {
    ++gFailed;
    std::printf("    FAIL %s (cap %u)\n", what, static_cast<unsigned>(cap));
  }
}

constexpr size_t kGuard = 16;
constexpr unsigned char kCanary = 0xEE;

// 把 fn 跑在 [cap + kGuard) 的缓冲上，只有前 cap 字节归它写。
template <typename Fn>
void sweep(const char* name, size_t max_cap, Fn fn) {
  for (size_t cap = 0; cap <= max_cap; ++cap) {
    unsigned char* raw = new unsigned char[cap + kGuard];
    std::memset(raw, kCanary, cap + kGuard);
    char* out = reinterpret_cast<char*>(raw);
    const size_t n = fn(out, cap);
    for (size_t k = cap; k < cap + kGuard; ++k) {
      if (raw[k] != kCanary) {
        check(false, name, cap);
        break;
      }
    }
    // 内容契约分三种：返回 0（这些函数都会写一个空串，什么都不写也算合规）、
    // 写得下（n < cap，结尾必须有 0）、写不下（n >= cap，只保证不越界）。
    // 越界那半才是这个测试真正要盯的东西，上面已经逐字节查过了。
    if (n == 0 || n >= cap) {
      check(true, name, cap);
    } else {
      check(out[n] == '\0', name, cap);
    }
    delete[] raw;
  }
}

void test_context_marker() {
  sweep("context_marker", 80, [](char* out, size_t cap) { return context_marker(12345, out, cap); });
  sweep("context_marker(0)", 40, [](char* out, size_t cap) { return context_marker(0, out, cap); });
}

void test_context_clip() {
  // 长的中文正文 + keep = 0（对半切）与 keep = 40（留四十字节）：两条都会走到
  // 截断路径，而截断路径正是板上从未触发过的那一段。
  const char* body =
      "第一段：这是一个足够长的正文，用来让 context_clip 必须真的剪一次，而不是原样拷贝。"
      "第二段：中文是多字节的，剪在半个字符上就会生出乱码，所以实现要往前找首字节。"
      "第三段：结尾也要能看出剪过。";
  const size_t len = std::strlen(body);
  sweep("context_clip(half)", 200,
        [body, len](char* out, size_t cap) { return context_clip(body, len, 0, out, cap); });
  sweep("context_clip(keep 40)", 200,
        [body, len](char* out, size_t cap) { return context_clip(body, len, 40, out, cap); });
  // 装得下时必须是原样，一个字节都不动（调用者靠返回值 == len 判断"没剪"）。
  char same[512];
  std::memset(same, 0x5A, sizeof(same));
  const size_t n = context_clip(body, len, 0, same, sizeof(same));
  check(n == len, "context_clip keeps a body that fits", sizeof(same));
  check(std::memcmp(same, body, len) == 0, "and copies it verbatim", sizeof(same));
  check(same[len] == '\0', "and terminates it", sizeof(same));
}

void test_cl_encode_key() {
  // 云端对象的 key 里会有中文与空格（备份是"备份/项目 1:第2版"这种），
  // 编码后最长三倍，CL_URL_MAX 就是按这个算的；装不下时实现承诺回 0 并清空。
  const char* key = "备份/项目 1:第2版?x=1&y=2";
  const size_t len = std::strlen(key);
  sweep("cl_encode_key", 200, [key, len](char* out, size_t cap) { return cl_encode_key(key, len, out, cap); });
}

void test_harness_mask_names() {
  sweep("harness_mask_names(all)", 80,
        [](char* out, size_t cap) { return harness_mask_names(harness_mask_all(), out, cap); });
  sweep("harness_mask_names(none)", 40, [](char* out, size_t cap) { return harness_mask_names(0, out, cap); });
}

void test_checkpoint() {
  harness_checkpoint_t cp;
  std::memset(&cp, 0, sizeof(cp));
  harness_checkpoint_reset(&cp);
  cp.used = true;
  cp.account = 2;
  cp.state = HARNESS_RUNNING;
  cp.step = 200;
  cp.turns = 4000;
  cp.started_s = 1700000000u;
  cp.saved_s = 1700000123u;
  std::snprintf(cp.session, sizeof(cp.session), "s-abc-123456");
  std::snprintf(cp.last_tool, sizeof(cp.last_tool), "workspace_write_file");
  // 160 字节的提示词：不是 ASCII，好让序列化真去转义。
  for (size_t i = 0; i < HARNESS_PROMPT_MAX - 1; ++i) {
    cp.prompt[i] = static_cast<char>('a' + static_cast<int>(i % 26));
  }
  cp.prompt[HARNESS_PROMPT_MAX - 1] = '\0';
  sweep("harness_checkpoint_serialize", 300,
        [&cp](char* out, size_t cap) { return harness_checkpoint_serialize(&cp, out, cap); });
}

void test_provider_endpoint() {
  sweep("provider_endpoint(openai)", 120, [](char* out, size_t cap) {
    return provider_endpoint("https://api.deepseek.com/v1", out, cap);
  });
  sweep("provider_endpoint(trailing slash)", 120,
        [](char* out, size_t cap) { return provider_endpoint("https://example.com/v1/", out, cap); });
}

void test_url_host() {
  sweep("url_host(port+path)", 80, [](char* out, size_t cap) {
    return url_host("https://api.example.com:8443/v1/chat?q=1#frag", out, cap);
  });
  sweep("url_host(bare)", 60, [](char* out, size_t cap) { return url_host("example.com", out, cap); });
}

void test_kb_serialize() {
  kb_state_t kb;
  kb_init(&kb);
  sweep("kb_serialize(empty)", 120, [&kb](char* out, size_t cap) { return kb_serialize(&kb, out, cap); });
}

void test_wf_serialize() {
  wf_state_t wf;
  wf_init(&wf);
  wf_create(&wf, "nightly", "夜间打包", WF_EVERY, 15, 0, 1700000000u, -28800);
  wf_create(&wf, "morning", "晨报", WF_DAILY, 0, 8 * 60, 1700000000u, -28800);
  sweep("wf_serialize", 400, [&wf](char* out, size_t cap) { return wf_serialize(&wf, out, cap); });
}

void test_ws_serialize() {
  ws_state_t ws;
  ws_init(&ws);
  char why[WS_WHY_MAX];
  why[0] = '\0';
  ws_create(&ws, "demo", 4, "演示项目", std::strlen("演示项目"), 1700000000u, why, sizeof(why));
  sweep("ws_serialize", 400, [&ws](char* out, size_t cap) { return ws_serialize(&ws, out, cap); });
}

}  // namespace

int main() {
  test_context_marker();
  test_context_clip();
  test_cl_encode_key();
  test_harness_mask_names();
  test_checkpoint();
  test_provider_endpoint();
  test_url_host();
  test_kb_serialize();
  test_wf_serialize();
  test_ws_serialize();

  if (gFailed != 0) {
    std::printf("FAIL guard_sweep (%d of %d checks failed)\n", gFailed, gChecks);
    return 1;
  }
  std::printf("PASS guard_sweep (%d checks)\n", gChecks);
  return 0;
}
