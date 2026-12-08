// 六个"把落盘文本读回来"的解析器，喂进去的东西全是坏的时候会怎样。
//
// 上一套（`guard_sweep_test.cpp`）测的是写方向：cap 之外不许多写一个字节。
// 这一套测读方向。这些函数的输入来自 flash —— 断电时写了一半的文件、上一版
// 固件写的格式、被别的工具手改过的值。真机上读越界的表现是随机重启，抓栈只剩
// CORRUPTED，靠人眼读代码看不出来。能在设备上触发的缺陷，这里先让它触发一遍。
//
// 四件事：
//   1. 每一种合法样本，按长度 0..n 逐个截断喂进去 —— 除了完整那一份，其余必须
//      一律被拒（半份状态被当成状态，比读不出来更糟）；
//   2. 完整的样本必须能读回来，关键字段对得上；
//   3. 随机字节、以及"合法样本里翻掉一个字节"的变体：不崩、返回码在枚举范围内、
//      被拒时 `why` 里有话说、接受时每条记录的偏移都落在文本内；
//   4. 把"条数"那一栏改成一个荒谬的数字：结构完整、内容缺失，最容易让遍历过界。
//
// 随机数是自己写的 xorshift32：标准库的分布在不同实现上不一样，而这里要的
// 恰恰是"同一份种子在任何机器上跑出同一串输入"。

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "backup_core.h"
#include "harness_core.h"
#include "kb_core.h"
#include "sync_core.h"
#include "workflow_core.h"
#include "workspace_core.h"

namespace {

int gChecks = 0;
int gFailed = 0;

void check(bool ok, const char* what) {
  ++gChecks;
  if (!ok) {
    ++gFailed;
    std::printf("    FAIL %s\n", what);
  }
}

uint32_t gSeed = 0x9E3779B9u;

uint32_t nextRandom() {
  gSeed ^= gSeed << 13;
  gSeed ^= gSeed >> 17;
  gSeed ^= gSeed << 5;
  return gSeed;
}

// 随机正文用的字母表：故意收窄。纯随机字节会把 99% 的样本在第一个字节就顶掉，
// 走不到真正的分支；这里混进 `|`、数字、引号、中文首字节和 0xFF，好让解析器在
// "以为有字段"的地方被绊倒。
const char kAlphabet[] = {'0', '1', '9', '|', 'S', 'K', 'W', 'B', 'v', '{', '}', '"',
                          ':', ',', '-', '.', '/', ' ', '\n', '\t', '\0',
                          static_cast<char>(0xC3), static_cast<char>(0xFF)};

std::string randomText(size_t len) {
  std::string out;
  out.reserve(len);
  for (size_t i = 0; i < len; ++i) {
    out.push_back(kAlphabet[nextRandom() % (sizeof(kAlphabet) / sizeof(kAlphabet[0]))]);
  }
  return out;
}

// "条数改成 99999"：找到第一个 `|` 之后的第一段数字，换成 99999。格式无关，
// 六个格式里条数都写在靠前的位置。
std::string inflateFirstNumber(const std::string& sample) {
  std::string out = sample;
  const size_t bar = out.find('|');
  if (bar == std::string::npos) return out;
  size_t i = bar + 1;
  while (i < out.size() && (out[i] < '0' || out[i] > '9')) ++i;
  if (i >= out.size()) return out;
  size_t j = i;
  while (j < out.size() && out[j] >= '0' && out[j] <= '9') ++j;
  out.replace(i, j - i, "99999");
  return out;
}

// 解析之后状态的形状：数组里没有 `count`，每个槽自己带 `used`。被填上的槽必须
// 是自洽的（名字非空、长度在界内），否则下一次序列化会把垃圾写回 flash。
bool wsSane(const ws_state_t& s) {
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    if (!s.items[i].used) continue;
    if (s.items[i].name[0] == '\0') return false;
    if (std::strlen(s.items[i].name) > WS_NAME_MAX) return false;
  }
  return true;
}

int wsUsed(const ws_state_t& s) {
  int n = 0;
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    if (s.items[i].used) ++n;
  }
  return n;
}

bool wfSane(const wf_state_t& s) {
  for (int i = 0; i < WF_MAX; ++i) {
    if (!s.items[i].used) continue;
    if (s.items[i].name[0] == '\0') return false;
    if (std::strlen(s.items[i].name) > WF_NAME_MAX) return false;
  }
  return true;
}

int wfUsed(const wf_state_t& s) {
  int n = 0;
  for (int i = 0; i < WF_MAX; ++i) {
    if (s.items[i].used) ++n;
  }
  return n;
}

bool kbSane(const kb_state_t& s) {
  for (int i = 0; i < KB_MAX_DOCS; ++i) {
    if (!s.docs[i].used) continue;
    if (s.docs[i].id[0] == '\0') return false;
    if (std::strlen(s.docs[i].id) > KB_ID_MAX) return false;
  }
  return true;
}

bool syncSane(const sync_state_t& s) {
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    if (!s.items[i].used) continue;
    if (s.items[i].key[0] == '\0') return false;
    if (std::strlen(s.items[i].key) > SYNC_NAME_MAX) return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// 每种格式一份合法样本。样本都是用被测代码自己的构造函数造出来的，所以哪天格
// 式变了，这里跟着变，不会变成"过期的样本恰好也能过"。
// ---------------------------------------------------------------------------

std::string sampleWorkspace() {
  ws_state_t s;
  ws_init(&s);
  char why[WS_WHY_MAX];
  ws_create(&s, "demo", 4, "管道|标题", 13, 1000, why, sizeof(why));
  ws_create(&s, "second", 6, nullptr, 0, 2000, why, sizeof(why));
  bool changed = false;
  ws_file_put(&s.items[0], "index.html", 10, 500, 0xabcd1234u, 1100, &changed);
  ws_file_put(&s.items[0], "css/app.css", 11, 40, 0x999u, 1200, &changed);
  ws_version_add(&s.items[0], "v1 首发", 9, "a1", 2, 1300);
  ws_publish(&s.items[0], "a1", 2);
  char buf[WS_INDEX_MAX];
  const size_t n = ws_serialize(&s, buf, sizeof(buf));
  return std::string(buf, n);
}

std::string sampleWorkflow() {
  wf_state_t s;
  wf_init(&s);
  wf_create(&s, "nightly", "把内存水位写进日报", WF_EVERY, 30, 0, 1000, 0);
  wf_create(&s, "morning", "总结昨天的日志", WF_DAILY, 0, 8 * 60, 2000, 0);
  char buf[WF_INDEX_MAX];
  const size_t n = wf_serialize(&s, buf, sizeof(buf));
  return std::string(buf, n);
}

std::string sampleKnowledge() {
  kb_state_t s;
  kb_init(&s);
  char why[KB_WHY_MAX];
  kb_doc_add(&s, "doc001", "第一篇 内存不足", KB_TYPE_MARKDOWN, 1000, 111, why, sizeof(why));
  kb_doc_add(&s, "doc002", "", KB_TYPE_TEXT, 10, 222, why, sizeof(why));
  char buf[4096];
  const size_t n = kb_serialize(&s, buf, sizeof(buf));
  return std::string(buf, n);
}

std::string sampleSync() {
  sync_state_t s;
  sync_init(&s);
  sync_queue_t q;
  sync_queue_init(&q);
  sync_record_t* r = nullptr;
  sync_upsert(&s, "sess0", 5, &r);
  r->local_hash = 0x11111111u;
  r->remote_hash = 0x22222222u;
  r->base_hash = 0x11111111u;
  r->bytes = 4096;
  s.last_sync = 1700000000u;
  s.total_bytes = 4096;
  sync_queue_add(&q, SYNC_OP_PUSH, "sess0", 5, 1700000001u);
  char buf[SYNC_EXPORT_MAX];
  const size_t n = sync_serialize(&s, &q, buf, sizeof(buf));
  return std::string(buf, n);
}

std::string sampleCheckpoint() {
  harness_checkpoint_t cp;
  harness_checkpoint_reset(&cp);
  cp.used = true;
  cp.account = 1;
  cp.state = static_cast<uint8_t>(HARNESS_PAUSED);
  cp.step = 3;
  cp.turns = 12;
  cp.started_s = 1700000000u;
  cp.saved_s = 1700000123u;
  std::snprintf(cp.session, sizeof(cp.session), "s-42");
  std::snprintf(cp.last_tool, sizeof(cp.last_tool), "read_file");
  std::snprintf(cp.prompt, sizeof(cp.prompt), "看一下 | 这个目录");
  char buf[512];
  const size_t n = harness_checkpoint_serialize(&cp, buf, sizeof(buf));
  return std::string(buf, n);
}

std::string sampleBackup() {
  const char* values[2] = {"alpha", "beta\nbeta"};
  const uint32_t lengths[2] = {5, 9};
  bk_archive_t a;
  bk_init(&a);
  bk_status_t st = BK_OK;
  bk_entry_add(&a, "wsp", 3, lengths[0], bk_hash(values[0], lengths[0]), 0, &st);
  bk_entry_add(&a, "skills", 6, lengths[1], bk_hash(values[1], lengths[1]), 0, &st);
  std::vector<char> buf(8192);
  const size_t n = bk_serialize(&a, values, lengths, buf.data(), buf.size());
  return std::string(buf.data(), n);
}

// ---------------------------------------------------------------------------
// 1. 截断：除了完整长度，全都必须回错误。
// ---------------------------------------------------------------------------

void truncationWorkspace() {
  const std::string full = sampleWorkspace();
  check(!full.empty() && full[full.size() - 1] == '\n',
        "the workspace sample is a complete file");
  check(!full.empty(), "workspace sample is not empty");
  int rejected = 0;
  int explained = 0;
  for (size_t cut = 0; cut < full.size(); ++cut) {
    ws_state_t s;
    ws_init(&s);
    char why[WS_WHY_MAX] = {0};
    if (ws_parse(full.data(), cut, &s, why, sizeof(why)) != WS_OK) {
      ++rejected;
      if (why[0] != '\0') ++explained;
    }
  }
  check(rejected == static_cast<int>(full.size()), "every workspace truncation is refused");
  check(explained == rejected, "every refused workspace truncation says why");
  ws_state_t back;
  ws_init(&back);
  char why[WS_WHY_MAX] = {0};
  check(ws_parse(full.data(), full.size(), &back, why, sizeof(why)) == WS_OK,
        "the full workspace sample parses");
  check(wsUsed(back) == 2, "both projects came back");
  check(wsSane(back), "the parsed workspace is coherent");
}

void truncationWorkflow() {
  const std::string full = sampleWorkflow();
  check(!full.empty() && full[full.size() - 1] == '\n',
        "the workflow sample is a complete file");
  check(!full.empty(), "workflow sample is not empty");
  int rejected = 0;
  int explained = 0;
  for (size_t cut = 0; cut < full.size(); ++cut) {
    wf_state_t s;
    wf_init(&s);
    char why[WF_WHY_MAX] = {0};
    if (wf_parse(&s, full.data(), cut, why, sizeof(why)) != WF_OK) {
      ++rejected;
      if (why[0] != '\0') ++explained;
    }
  }
  check(rejected == static_cast<int>(full.size()), "every workflow truncation is refused");
  check(explained == rejected, "every refused workflow truncation says why");
  wf_state_t back;
  wf_init(&back);
  char why[WF_WHY_MAX] = {0};
  check(wf_parse(&back, full.data(), full.size(), why, sizeof(why)) == WF_OK,
        "the full workflow sample parses");
  check(wfUsed(back) == 2, "both workflows came back");
  check(wfSane(back), "the parsed workflow is coherent");
}

void truncationKnowledge() {
  const std::string full = sampleKnowledge();
  check(!full.empty() && full[full.size() - 1] == '\n',
        "the knowledge sample is a complete file");
  check(!full.empty(), "knowledge sample is not empty");
  int rejected = 0;
  for (size_t cut = 0; cut < full.size(); ++cut) {
    kb_state_t s;
    kb_init(&s);
    char why[KB_WHY_MAX] = {0};
    if (kb_parse(full.data(), cut, &s, why, sizeof(why)) != KB_OK) {
      ++rejected;
    }
  }
  check(rejected == static_cast<int>(full.size()), "every knowledge truncation is refused");
  kb_state_t back;
  kb_init(&back);
  char why[KB_WHY_MAX] = {0};
  check(kb_parse(full.data(), full.size(), &back, why, sizeof(why)) == KB_OK,
        "the full knowledge sample parses");
  check(kb_doc_count(&back) == 2, "both documents came back");
  check(kbSane(back), "the parsed knowledge base is coherent");
}

void truncationSync() {
  const std::string full = sampleSync();
  check(!full.empty() && full[full.size() - 1] == '\n',
        "the sync sample is a complete file");
  check(!full.empty(), "sync sample is not empty");
  int rejected = 0;
  for (size_t cut = 0; cut < full.size(); ++cut) {
    sync_state_t s;
    sync_init(&s);
    sync_queue_t q;
    sync_queue_init(&q);
    char why[SYNC_WHY_MAX] = {0};
    if (sync_parse(full.data(), cut, &s, &q, why, sizeof(why)) != SYNC_OK) {
      ++rejected;
    }
  }
  check(rejected == static_cast<int>(full.size()), "every sync truncation is refused");
  sync_state_t back;
  sync_init(&back);
  sync_queue_t qback;
  sync_queue_init(&qback);
  char why[SYNC_WHY_MAX] = {0};
  check(sync_parse(full.data(), full.size(), &back, &qback, why, sizeof(why)) == SYNC_OK,
        "the full sync sample parses");
  check(back.count == 1, "one record came back");
  check(syncSane(back), "the parsed sync state is coherent");
  check(qback.count == 1, "one queued item came back");
}

void truncationCheckpoint() {
  const std::string full = sampleCheckpoint();
  check(!full.empty(), "checkpoint sample is not empty");
  int rejected = 0;
  for (size_t cut = 0; cut < full.size(); ++cut) {
    harness_checkpoint_t cp;
    harness_checkpoint_reset(&cp);
    char why[96] = {0};
    if (!harness_checkpoint_parse(full.data(), cut, &cp, why, sizeof(why))) ++rejected;
  }
  check(rejected == static_cast<int>(full.size()), "every checkpoint truncation is refused");
  harness_checkpoint_t back;
  harness_checkpoint_reset(&back);
  char why[96] = {0};
  check(harness_checkpoint_parse(full.data(), full.size(), &back, why, sizeof(why)),
        "the full checkpoint sample parses");
  check(back.step == 3, "the step survived");
  check(back.turns == 12, "the turn count survived");
}

void truncationBackup() {
  const std::string full = sampleBackup();
  check(!full.empty(), "backup sample is not empty");
  int rejected = 0;
  for (size_t cut = 0; cut < full.size(); ++cut) {
    bk_archive_t a;
    bk_init(&a);
    char why[BK_WHY_MAX] = {0};
    if (bk_parse(full.data(), cut, &a, why, sizeof(why)) != BK_OK) ++rejected;
  }
  check(rejected == static_cast<int>(full.size()), "every backup truncation is refused");
  bk_archive_t back;
  bk_init(&back);
  char why[BK_WHY_MAX] = {0};
  check(bk_parse(full.data(), full.size(), &back, why, sizeof(why)) == BK_OK,
        "the full backup sample parses");
  check(back.count == 2, "both entries came back");
}

// ---------------------------------------------------------------------------
// 2. 随机字节：只要求不崩、返回码在范围、拒绝时有话说。
// ---------------------------------------------------------------------------

void fuzzWorkspace() {
  int complained = 0;
  for (int i = 0; i < 400; ++i) {
    const std::string text = randomText(nextRandom() % 200);
    ws_state_t s;
    ws_init(&s);
    char why[WS_WHY_MAX] = {0};
    const ws_status_t st = ws_parse(text.data(), text.size(), &s, why, sizeof(why));
    check(st >= WS_OK && st <= WS_ERR_STATE, "workspace status is in range");
    if (st != WS_OK && why[0] != '\0') ++complained;
  }
  check(complained > 300, "random workspace input is refused with a reason");
}

void fuzzWorkflow() {
  int complained = 0;
  for (int i = 0; i < 400; ++i) {
    const std::string text = randomText(nextRandom() % 200);
    wf_state_t s;
    wf_init(&s);
    char why[WF_WHY_MAX] = {0};
    const wf_status_t st = wf_parse(&s, text.data(), text.size(), why, sizeof(why));
    check(st >= WF_OK && st <= WF_ERR_STATE, "workflow status is in range");
    if (st != WF_OK && why[0] != '\0') ++complained;
  }
  check(complained > 300, "random workflow input is refused with a reason");
}

void fuzzKnowledge() {
  int complained = 0;
  for (int i = 0; i < 400; ++i) {
    const std::string text = randomText(nextRandom() % 200);
    kb_state_t s;
    kb_init(&s);
    char why[KB_WHY_MAX] = {0};
    const kb_status_t st = kb_parse(text.data(), text.size(), &s, why, sizeof(why));
    check(st >= KB_OK && st <= KB_ERR_STATE, "knowledge status is in range");
    if (st != KB_OK && why[0] != '\0') ++complained;
  }
  check(complained > 300, "random knowledge input is refused with a reason");
}

void fuzzSync() {
  int complained = 0;
  for (int i = 0; i < 400; ++i) {
    const std::string text = randomText(nextRandom() % 200);
    sync_state_t s;
    sync_init(&s);
    sync_queue_t q;
    sync_queue_init(&q);
    char why[SYNC_WHY_MAX] = {0};
    const sync_status_t st = sync_parse(text.data(), text.size(), &s, &q, why, sizeof(why));
    check(st >= SYNC_OK && st <= SYNC_ERR_STATE, "sync status is in range");
    if (st != SYNC_OK && why[0] != '\0') ++complained;
  }
  check(complained > 300, "random sync input is refused with a reason");
}

void fuzzCheckpoint() {
  int complained = 0;
  for (int i = 0; i < 400; ++i) {
    const std::string text = randomText(nextRandom() % 120);
    harness_checkpoint_t cp;
    harness_checkpoint_reset(&cp);
    char why[96] = {0};
    const bool ok = harness_checkpoint_parse(text.data(), text.size(), &cp, why, sizeof(why));
    if (!ok && why[0] != '\0') ++complained;
  }
  check(complained > 300, "random checkpoint input is refused with a reason");
}

void fuzzBackup() {
  int complained = 0;
  for (int i = 0; i < 400; ++i) {
    const std::string text = randomText(nextRandom() % 200);
    bk_archive_t a;
    bk_init(&a);
    char why[BK_WHY_MAX] = {0};
    const bk_status_t st = bk_parse(text.data(), text.size(), &a, why, sizeof(why));
    check(st >= BK_OK && st <= BK_ERR_SIZE, "backup status is in range");
    if (st != BK_OK && why[0] != '\0') ++complained;
  }
  check(complained > 300, "random backup input is refused with a reason");
}

// ---------------------------------------------------------------------------
// 3. 合法样本里翻掉一个字节：比纯随机更容易走到"读完前三个字段、第四个坏"的位置。
// ---------------------------------------------------------------------------

void mutations() {
  {
    const std::string full = sampleWorkspace();
    for (size_t i = 0; i < full.size(); ++i) {
      std::string text = full;
      text[i] = static_cast<char>(text[i] ^ 0x20);
      ws_state_t s;
      ws_init(&s);
      char why[WS_WHY_MAX] = {0};
      const ws_status_t st = ws_parse(text.data(), text.size(), &s, why, sizeof(why));
      check(st >= WS_OK && st <= WS_ERR_STATE, "workspace mutation status is in range");
      check(wsSane(s), "a mutated workspace never holds a broken slot");
      if (st == WS_OK) {
        char out[WS_INDEX_MAX];
        check(ws_serialize(&s, out, sizeof(out)) > 0, "an accepted workspace can be written back");
      }
    }
  }
  {
    const std::string full = sampleWorkflow();
    for (size_t i = 0; i < full.size(); ++i) {
      std::string text = full;
      text[i] = static_cast<char>(text[i] ^ 0x20);
      wf_state_t s;
      wf_init(&s);
      char why[WF_WHY_MAX] = {0};
      const wf_status_t st = wf_parse(&s, text.data(), text.size(), why, sizeof(why));
      check(st >= WF_OK && st <= WF_ERR_STATE, "workflow mutation status is in range");
      check(wfSane(s), "a mutated workflow never holds a broken slot");
      if (st == WF_OK) {
        char out[WF_INDEX_MAX];
        check(wf_serialize(&s, out, sizeof(out)) > 0, "an accepted workflow can be written back");
      }
    }
  }
  {
    const std::string full = sampleKnowledge();
    for (size_t i = 0; i < full.size(); ++i) {
      std::string text = full;
      text[i] = static_cast<char>(text[i] ^ 0x20);
      kb_state_t s;
      kb_init(&s);
      char why[KB_WHY_MAX] = {0};
      const kb_status_t st = kb_parse(text.data(), text.size(), &s, why, sizeof(why));
      check(st >= KB_OK && st <= KB_ERR_STATE, "knowledge mutation status is in range");
      check(kbSane(s), "a mutated knowledge base never holds a broken slot");
      if (st == KB_OK) {
        char out[4096];
        check(kb_serialize(&s, out, sizeof(out)) > 0, "an accepted knowledge base can be written back");
      }
    }
  }
  {
    const std::string full = sampleSync();
    for (size_t i = 0; i < full.size(); ++i) {
      std::string text = full;
      text[i] = static_cast<char>(text[i] ^ 0x20);
      sync_state_t s;
      sync_init(&s);
      sync_queue_t q;
      sync_queue_init(&q);
      char why[SYNC_WHY_MAX] = {0};
      const sync_status_t st = sync_parse(text.data(), text.size(), &s, &q, why, sizeof(why));
      check(st >= SYNC_OK && st <= SYNC_ERR_STATE, "sync mutation status is in range");
      check(s.count <= SYNC_MAX_RECORDS, "sync mutation count stays in the array");
      check(q.count <= SYNC_QUEUE_MAX, "sync mutation queue count stays in the array");
      check(syncSane(s), "a mutated sync state never holds a broken slot");
    }
  }
  {
    const std::string full = sampleCheckpoint();
    for (size_t i = 0; i < full.size(); ++i) {
      std::string text = full;
      text[i] = static_cast<char>(text[i] ^ 0x20);
      harness_checkpoint_t cp;
      harness_checkpoint_reset(&cp);
      char why[96] = {0};
      harness_checkpoint_parse(text.data(), text.size(), &cp, why, sizeof(why));
      check(cp.state <= static_cast<uint8_t>(HARNESS_INTERRUPTED),
            "checkpoint mutation keeps the state in the enum");
      check(std::memchr(cp.session, '\0', sizeof(cp.session)) != nullptr,
            "checkpoint mutation keeps the session terminated");
      check(std::memchr(cp.prompt, '\0', sizeof(cp.prompt)) != nullptr,
            "checkpoint mutation keeps the prompt terminated");
    }
  }
  {
    const std::string full = sampleBackup();
    for (size_t i = 0; i < full.size(); ++i) {
      std::string text = full;
      text[i] = static_cast<char>(text[i] ^ 0x20);
      bk_archive_t a;
      bk_init(&a);
      char why[BK_WHY_MAX] = {0};
      const bk_status_t st = bk_parse(text.data(), text.size(), &a, why, sizeof(why));
      check(st >= BK_OK && st <= BK_ERR_SIZE, "backup mutation status is in range");
      check(a.count <= BK_MAX_ENTRIES, "backup mutation count stays in the array");
      // 一份被改过的归档如果被接受，每条值的偏移与长度都必须落在文本内。
      if (st == BK_OK) {
        for (uint16_t e = 0; e < a.count; ++e) {
          check(a.entries[e].at <= text.size(), "accepted entry offset is inside the text");
          check(a.entries[e].at + a.entries[e].bytes <= text.size(),
                "accepted entry payload is inside the text");
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// 4. 空输入 + 荒谬条数
// ---------------------------------------------------------------------------

void emptyInputs() {
  {
    ws_state_t s;
    ws_init(&s);
    char why[WS_WHY_MAX] = {0};
    check(ws_parse("", 0, &s, why, sizeof(why)) != WS_OK, "empty workspace refused");
    check(why[0] != '\0', "empty workspace explains itself");
  }
  {
    wf_state_t s;
    wf_init(&s);
    char why[WF_WHY_MAX] = {0};
    check(wf_parse(&s, "", 0, why, sizeof(why)) != WF_OK, "empty workflow refused");
    check(why[0] != '\0', "empty workflow explains itself");
  }
  {
    kb_state_t s;
    kb_init(&s);
    char why[KB_WHY_MAX] = {0};
    check(kb_parse("", 0, &s, why, sizeof(why)) != KB_OK, "empty knowledge refused");
    check(why[0] != '\0', "empty knowledge explains itself");
  }
  {
    sync_state_t s;
    sync_init(&s);
    sync_queue_t q;
    sync_queue_init(&q);
    char why[SYNC_WHY_MAX] = {0};
    check(sync_parse("", 0, &s, &q, why, sizeof(why)) != SYNC_OK, "empty sync refused");
    check(why[0] != '\0', "empty sync explains itself");
  }
  {
    harness_checkpoint_t cp;
    harness_checkpoint_reset(&cp);
    char why[96] = {0};
    check(!harness_checkpoint_parse("", 0, &cp, why, sizeof(why)), "empty checkpoint refused");
    check(why[0] != '\0', "empty checkpoint explains itself");
  }
  {
    bk_archive_t a;
    bk_init(&a);
    char why[BK_WHY_MAX] = {0};
    check(bk_parse("", 0, &a, why, sizeof(why)) != BK_OK, "empty backup refused");
    check(why[0] != '\0', "empty backup explains itself");
  }
}

void countsWithoutBodies() {
  const std::string ws = inflateFirstNumber(sampleWorkspace());
  const std::string wf = inflateFirstNumber(sampleWorkflow());
  const std::string kb = inflateFirstNumber(sampleKnowledge());
  const std::string sy = inflateFirstNumber(sampleSync());
  const std::string bk = inflateFirstNumber(sampleBackup());

  {
    ws_state_t s;
    ws_init(&s);
    char why[WS_WHY_MAX] = {0};
    ws_parse(ws.data(), ws.size(), &s, why, sizeof(why));
    check(wsSane(s), "an inflated workspace count never leaves a broken slot");
  }
  {
    wf_state_t s;
    wf_init(&s);
    char why[WF_WHY_MAX] = {0};
    wf_parse(&s, wf.data(), wf.size(), why, sizeof(why));
    check(wfSane(s), "an inflated workflow count never leaves a broken slot");
  }
  {
    kb_state_t s;
    kb_init(&s);
    char why[KB_WHY_MAX] = {0};
    kb_parse(kb.data(), kb.size(), &s, why, sizeof(why));
    check(kbSane(s), "an inflated knowledge count never leaves a broken slot");
  }
  {
    sync_state_t s;
    sync_init(&s);
    sync_queue_t q;
    sync_queue_init(&q);
    char why[SYNC_WHY_MAX] = {0};
    sync_parse(sy.data(), sy.size(), &s, &q, why, sizeof(why));
    check(s.count <= SYNC_MAX_RECORDS, "inflated sync count stays in the array");
    check(q.count <= SYNC_QUEUE_MAX, "inflated sync queue count stays in the array");
  }
  {
    bk_archive_t a;
    bk_init(&a);
    char why[BK_WHY_MAX] = {0};
    bk_parse(bk.data(), bk.size(), &a, why, sizeof(why));
    check(a.count <= BK_MAX_ENTRIES, "inflated backup count stays in the array");
  }

  // 只剩表头：条数说得多，后面一个字节都没有。
  const char* heads[] = {"S1|99999|0|0\n", "W1|99999|0\n", "K1|99999|0|0\n",
                         "P1|99999|0\n", "iflytek-backup/2|99999\n"};
  for (size_t i = 0; i < sizeof(heads) / sizeof(heads[0]); ++i) {
    const std::string text(heads[i]);
    {
      ws_state_t s;
      ws_init(&s);
      char why[WS_WHY_MAX] = {0};
      ws_parse(text.data(), text.size(), &s, why, sizeof(why));
      check(wsSane(s), "a header-only workspace never leaves a broken slot");
    }
    {
      wf_state_t s;
      wf_init(&s);
      char why[WF_WHY_MAX] = {0};
      wf_parse(&s, text.data(), text.size(), why, sizeof(why));
      check(wfSane(s), "a header-only workflow never leaves a broken slot");
    }
    {
      kb_state_t s;
      kb_init(&s);
      char why[KB_WHY_MAX] = {0};
      kb_parse(text.data(), text.size(), &s, why, sizeof(why));
      check(kbSane(s), "a header-only knowledge base never leaves a broken slot");
    }
    {
      sync_state_t s;
      sync_init(&s);
      sync_queue_t q;
      sync_queue_init(&q);
      char why[SYNC_WHY_MAX] = {0};
      sync_parse(text.data(), text.size(), &s, &q, why, sizeof(why));
      check(s.count <= SYNC_MAX_RECORDS, "header-only sync count stays in the array");
      check(q.count <= SYNC_QUEUE_MAX, "header-only sync queue count stays in the array");
    }
    {
      bk_archive_t a;
      bk_init(&a);
      char why[BK_WHY_MAX] = {0};
      bk_parse(text.data(), text.size(), &a, why, sizeof(why));
      check(a.count <= BK_MAX_ENTRIES, "header-only backup count stays in the array");
    }
  }
}

}  // namespace

int main() {
  truncationWorkspace();
  truncationWorkflow();
  truncationKnowledge();
  truncationSync();
  truncationCheckpoint();
  truncationBackup();
  emptyInputs();
  countsWithoutBodies();
  fuzzWorkspace();
  fuzzWorkflow();
  fuzzKnowledge();
  fuzzSync();
  fuzzCheckpoint();
  fuzzBackup();
  mutations();

  if (gFailed != 0) {
    std::printf("FAIL parse_fuzz (%d of %d checks failed)\n", gFailed, gChecks);
    return 1;
  }
  std::printf("PASS parse_fuzz (%d checks)\n", gChecks);
  return 0;
}
