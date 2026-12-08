// workflow_core 的宿主测试：触发时间的算术、到点的顺序、失败退避、作答
// 抽取和索引回放。
//
// 这块最容易悄悄错的地方是时间：`next_run` 是绝对秒，每日触发要先换到本地
// 秒再算（否则 08:00 会变成 00:00），失败退避必须真的封顶。因此每个用例都
// 用能算得出的固定数值，而不是"跑一遍看看"。
#include <cstdio>
#include <cstring>
#include <string>

#include "workflow_core.h"

static int failures = 0;
static int checks = 0;

static void check(bool cond, const char* what) {
  ++checks;
  if (!cond) {
    ++failures;
    std::printf("    FAIL %s\n", what);
  }
}

static void checkEq(long got, long want, const char* what) {
  ++checks;
  if (got != want) {
    ++failures;
    std::printf("    FAIL %s (got %ld, want %ld)\n", what, got, want);
  }
}

static void checkStr(const std::string& got, const char* want, const char* what) {
  ++checks;
  if (got != want) {
    ++failures;
    std::printf("    FAIL %s (got [%s], want [%s])\n", what, got.c_str(), want);
  }
}

static std::string run_why(const wf_item_t* it, size_t k) {
  // k = 0 是最旧的那条
  if (it == nullptr || k >= it->run_count) {
    return "?";
  }
  const size_t idx = (it->run_head + WF_RUNS_MAX - it->run_count + k) % WF_RUNS_MAX;
  return std::string(it->runs[idx].why);
}

static const char kNei[] = "\xe5\x86\x85\xe5\xad\x98";   // 内存
static const char kBuZu[] = "\xe4\xb8\x8d\xe8\xb6\xb3";  // 不足

static void test_names() {
  check(wf_name_ok("summary", 7), "a plain name");
  check(wf_name_ok("a", 1), "one character is enough");
  check(wf_name_ok("a_b-c1", 6), "underscore and dash are allowed");
  check(wf_name_ok("1day", 4), "a digit may start a name");
  check(wf_name_ok("aaaaaaaaaaaaaaaa", WF_NAME_MAX), "the cap itself is allowed");
  check(!wf_name_ok("aaaaaaaaaaaaaaaaa", WF_NAME_MAX + 1), "one past the cap is not");
  check(!wf_name_ok("Summary", 7), "uppercase is refused (it becomes a page name)");
  check(!wf_name_ok("-bad", 4), "a dash cannot start");
  check(!wf_name_ok("a b", 3), "no spaces");
  check(!wf_name_ok("a.b", 3), "no dots");
  check(!wf_name_ok("", 0), "empty is not a name");
  check(!wf_name_ok(nullptr, 3), "null is not a name");
}

static void test_triggers() {
  checkStr(wf_trigger_name(WF_MANUAL), "manual", "manual name");
  checkStr(wf_trigger_name(WF_EVERY), "every", "every name");
  checkStr(wf_trigger_name(WF_DAILY), "daily", "daily name");
  checkEq(wf_trigger_from("daily", 5), WF_DAILY, "daily from text");
  checkEq(wf_trigger_from("DAILY", 5), WF_DAILY, "case does not matter");
  checkEq(wf_trigger_from("every", 5), WF_EVERY, "every from text");
  checkEq(wf_trigger_from("manual", 6), WF_MANUAL, "manual from text");
  checkEq(wf_trigger_from("weekly", 6), WF_TRIGGER_COUNT, "an unknown trigger is refused");
  checkEq(wf_trigger_from(nullptr, 0), WF_TRIGGER_COUNT, "null trigger is refused");
}

static void test_create() {
  wf_state_t s;
  wf_init(&s);
  checkEq(wf_create(&s, "summary", "每日小结", WF_EVERY, 15, 0, 1000, 0), WF_OK, "create ok");
  const wf_item_t* it = wf_find_const(&s, "summary");
  check(it != nullptr, "it can be found");
  checkEq(it->next_run, 1900, "an every-15 workflow runs 15 minutes later");
  checkStr(it->title, "每日小结", "the title survives");
  check(it->enabled, "a new workflow is enabled");
  checkEq(wf_create(&s, "summary", "dup", WF_EVERY, 15, 0, 1000, 0), WF_ERR_EXISTS,
          "the same name twice is refused");
  checkEq(wf_create(&s, "Bad", "x", WF_EVERY, 15, 0, 1000, 0), WF_ERR_INVALID,
          "an illegal name is refused");
  checkEq(wf_create(&s, "slow", "x", WF_EVERY, 4, 0, 1000, 0), WF_ERR_INVALID,
          "four minutes is too often");
  checkEq(wf_create(&s, "slow", "x", WF_EVERY, 1441, 0, 1000, 0), WF_ERR_INVALID,
          "a day and a minute is too rare");
  checkEq(wf_create(&s, "late", "x", WF_DAILY, 0, 1440, 1000, 0), WF_ERR_INVALID,
          "minute 1440 does not exist");
  checkEq(wf_create(&s, "late", "x", WF_DAILY, 0, 1439, 1000, 0), WF_OK, "minute 1439 does");
  // manual 没有下一次
  checkEq(wf_create(&s, "manual1", "", WF_MANUAL, 0, 0, 1000, 0), WF_OK, "manual created");
  checkEq(wf_find(&s, "manual1")->next_run, 0, "manual never schedules itself");

  // 填满 8 个，第 9 个必须被拒（前面已经有 3 个）
  for (int i = 2; i <= 6; ++i) {
    char name[8];
    std::snprintf(name, sizeof(name), "w%d", i);
    checkEq(wf_create(&s, name, "", WF_EVERY, 30, 0, 1000, 0), WF_OK, "filling up");
  }
  checkEq(wf_create(&s, "nine", "", WF_EVERY, 30, 0, 1000, 0), WF_ERR_FULL, "the ninth is full");
  checkEq(wf_remove(&s, "w2"), WF_OK, "removing frees a slot");
  checkEq(wf_remove(&s, "w2"), WF_ERR_NOT_FOUND, "removing twice is not found");
  check(wf_find(&s, "w2") == nullptr, "it is really gone");
  checkEq(wf_create(&s, "nine", "", WF_EVERY, 30, 0, 1000, 0), WF_OK, "the slot is reusable");
}

static void test_next_after() {
  wf_state_t s;
  wf_init(&s);
  // 每 N 分钟：就是 now + N*60
  checkEq(wf_create(&s, "e", "", WF_EVERY, 5, 0, 5000, 0), WF_OK, "every created");
  checkEq(wf_next_after(wf_find(&s, "e"), 5000, 0), 5300, "every 5 = +300s");
  wf_item_t* e = wf_find(&s, "e");
  e->every_min = 1440;
  checkEq(wf_next_after(e, 5000, 0), 5000 + 86400, "every day = +86400s");

  // 每日本地时间：UTC 午夜、tz=0、目标 08:00 → 当天 08:00
  const uint32_t midnight = 86400u * 20000u;
  checkEq(wf_create(&s, "d", "", WF_DAILY, 0, 480, midnight, 0), WF_OK, "daily created");
  wf_item_t* d = wf_find(&s, "d");
  checkEq(wf_next_after(d, midnight, 0), midnight + 28800, "08:00 local from midnight");
  // 已经过了 08:00（本地 08:20）→ 明天
  checkEq(wf_next_after(d, midnight + 30000, 0), midnight + 30000 - 30000 + 86400 + 28800,
          "past 08:00 means tomorrow");
  // 正落在 08:00 上：下一次是明天，不是现在（否则同一天会连跑）
  checkEq(wf_next_after(d, midnight + 28800, 0), midnight + 86400 + 28800,
          "exactly 08:00 schedules tomorrow");

  // 时区：CST-8。UTC 00:00 是本地 08:00，所以目标 08:00 本地 = 下一天的 UTC 00:00
  checkEq(wf_next_after(d, midnight, 28800), midnight + 86400, "08:00 CST from UTC midnight");
  // UTC 23:00 = 本地次日 07:00，目标 08:00 → 一小时后
  checkEq(wf_next_after(d, midnight + 82800, 28800), midnight + 86400, "one hour to 08:00 CST");

  // 手动的永远没有下一次
  checkEq(wf_create(&s, "m", "", WF_MANUAL, 0, 0, 1000, 0), WF_OK, "manual created");
  checkEq(wf_next_after(wf_find(&s, "m"), 99999, 0), 0, "manual has no next run");
}

static void test_trigger_change() {
  wf_state_t s;
  wf_init(&s);
  wf_create(&s, "x", "", WF_EVERY, 5, 0, 1000, 0);
  wf_item_t* it = wf_find(&s, "x");
  it->fails = 3;
  checkEq(wf_set_trigger(it, WF_DAILY, 0, 480, 86400u * 20000u, 0), WF_OK, "switch to daily");
  checkEq(it->trigger, WF_DAILY, "the trigger changed");
  checkEq(it->next_run, 86400u * 20000u + 28800, "next_run was recomputed");
  checkEq(it->fails, 0, "a trigger change clears the failure count");
  checkEq(wf_set_trigger(it, WF_EVERY, 4, 0, 1000, 0), WF_ERR_INVALID, "an invalid change is refused");
  checkEq(it->trigger, WF_DAILY, "and it does not change anything");

  wf_set_enabled(it, false, 5000, 0);
  check(!it->enabled, "disabled");
  checkEq(it->next_run, 0, "a disabled workflow keeps no schedule");
  wf_set_enabled(it, true, 5000, 0);
  check(it->enabled, "enabled again");
  // 每日 08:00（本地 = UTC）：从 epoch 5000（01:23:20）看，下一次是当天的 28800
  checkEq(it->next_run, 28800, "reenabling schedules from now, not from the gap");
}

static void test_due() {
  wf_state_t s;
  wf_init(&s);
  wf_create(&s, "a", "", WF_EVERY, 5, 0, 1000, 0);   // next 1300
  wf_create(&s, "b", "", WF_MANUAL, 0, 0, 1000, 0);  // never
  wf_create(&s, "c", "", WF_EVERY, 5, 0, 1000, 0);   // next 1300
  uint8_t out[8];
  checkEq(wf_due(&s, 1299, out, 8), 0, "nothing is due yet");
  checkEq(wf_due(&s, 1300, out, 8), 2, "two are due");
  checkStr(s.items[out[0]].name, "a", "table order breaks a tie");
  checkStr(s.items[out[1]].name, "c", "and the second follows");
  checkEq(wf_due(&s, 1300, out, 1), 1, "a cap of one keeps the first");

  // 真的按时间排序，不是按表顺序
  wf_item_t* c = wf_find(&s, "c");
  c->next_run = 1100;
  checkEq(wf_due(&s, 1300, out, 8), 2, "both still due");
  checkStr(s.items[out[0]].name, "c", "the earlier one comes first");
  checkStr(s.items[out[1]].name, "a", "then the later one");

  // 关掉的不算
  wf_set_enabled(c, false, 1300, 0);
  checkEq(wf_due(&s, 1300, out, 8), 1, "a disabled workflow is skipped");

  // 表满之后再遇到"更晚的"那一条：它排不进前 N，也绝不该写到 N 号位置上。
  // 容器只有 cap 格，写入 out[cap] 是越界写 —— 现在只有 WorkflowStore 用 WF_MAX
  // 当 cap，撞不出来；但只要有人传小一号的缓冲，这就是栈上的洞。
  wf_state_t small;
  wf_init(&small);
  wf_create(&small, "p", "", WF_EVERY, 5, 0, 1000, 0);  // next 1300
  wf_create(&small, "q", "", WF_EVERY, 5, 0, 1000, 0);  // next 1300
  wf_create(&small, "r", "", WF_EVERY, 5, 0, 1000, 0);  // next 1300
  wf_find(&small, "p")->next_run = 100;
  wf_find(&small, "q")->next_run = 200;
  wf_find(&small, "r")->next_run = 300;
  uint8_t room[3];
  room[0] = 0xEE;
  room[1] = 0xEE;
  room[2] = 0xEE;
  const size_t kept = wf_due(&small, 99999, room, 2);
  checkEq(kept, 2, "a cap of two keeps two");
  checkStr(small.items[room[0]].name, "p", "the earliest is first");
  checkStr(small.items[room[1]].name, "q", "the next one follows");
  checkEq(room[2], 0xEE, "the byte past the cap is never written");
}

static void test_mark_run() {
  wf_state_t s;
  wf_init(&s);
  wf_create(&s, "a", "", WF_EVERY, 5, 0, 1000, 0);
  wf_item_t* it = wf_find(&s, "a");

  wf_mark_run(it, 1000, 1030, true, 123, "好", 0);
  checkEq(it->run_count, 1, "one run recorded");
  checkEq(it->last_run, 1030, "last_run is the end time");
  checkEq(it->runs[(it->run_head + WF_RUNS_MAX - 1) % WF_RUNS_MAX].elapsed_s, 30,
          "elapsed is end minus start");
  checkEq(it->runs[(it->run_head + WF_RUNS_MAX - 1) % WF_RUNS_MAX].bytes, 123, "bytes recorded");
  checkEq(it->fails, 0, "success clears the failure count");
  checkEq(it->next_run, 1330, "success schedules the next run");

  wf_mark_run(it, 1030, 1060, false, 0, "上游没有响应", 0);
  checkEq(it->fails, 1, "one failure");
  checkEq(it->next_run, 1360, "a failure waits for the next five-minute slot, not a backoff");
  checkStr(run_why(it, 1), "上游没有响应", "the reason is kept");
  checkEq(it->runs[(it->run_head + WF_RUNS_MAX - 1) % WF_RUNS_MAX].ok, 0, "marked as a failure");

  uint32_t at = 1360;
  for (int i = 2; i <= 7; ++i) {
    wf_mark_run(it, at, at, false, 0, "又失败", 0);
    checkEq(it->fails, i, "failure count grows");
    checkEq(it->next_run - at, 300, "every failure keeps the same five-minute cadence");
    at = it->next_run;
  }

  // 手动的工作流失败之后绝不该自己再跑
  wf_state_t m;
  wf_init(&m);
  wf_create(&m, "manual-one", "", WF_MANUAL, 0, 0, 500, 0);
  wf_item_t* mi = wf_find(&m, "manual-one");
  wf_mark_run(mi, 500, 520, false, 0, "挂了", 0);
  checkEq(mi->next_run, 0, "a failed manual workflow waits for a human");

  // 每日的失败之后还是明天那个点
  wf_state_t d;
  wf_init(&d);
  wf_create(&d, "daily-one", "", WF_DAILY, 0, 480, 1796548000, 0);
  wf_item_t* di = wf_find(&d, "daily-one");
  const uint32_t before = di->next_run;
  wf_mark_run(di, 1796548000, 1796548100, false, 0, "挂了", 0);
  checkEq(di->next_run, before, "a failed daily workflow waits for the same tomorrow slot");
  check(di->next_run > 1796548100u + 3600u,
        "and certainly does not come back within the hour");
  // 成功一次就回到零
  wf_mark_run(it, at, at + 5, true, 7, "", 0);
  checkEq(it->fails, 0, "one success resets everything");
  checkEq(it->next_run, at + 5 + 300, "and goes back to the normal schedule");

  // 环形日志：9 次之后只剩最近 8 次
  wf_state_t t;
  wf_init(&t);
  wf_create(&t, "ring", "", WF_EVERY, 5, 0, 0, 0);
  wf_item_t* r = wf_find(&t, "ring");
  for (int i = 0; i < 9; ++i) {
    char why[8];
    std::snprintf(why, sizeof(why), "r%d", i);
    wf_mark_run(r, (uint32_t)i, (uint32_t)i, true, static_cast<uint16_t>(i), why, 0);
  }
  checkEq(r->run_count, WF_RUNS_MAX, "the ring stops growing at eight");
  checkStr(run_why(r, 0), "r1", "the oldest of the nine is gone");
  checkStr(run_why(r, WF_RUNS_MAX - 1), "r8", "the newest is last");
}

static void test_collect_answer() {
  char out[128];
  char err[64];

  const char* sse =
      "data: {\"t\":\"step\",\"d\":\"1\"}\n\n"
      "data: {\"t\":\"tool\",\"d\":\"device_status -> {}\"}\n\n"
      "data: {\"t\":\"text\",\"d\":\"\\u5185\\u5b58\"}\n\n"
      "data: {\"t\":\"text\",\"d\":\" \\u4e0d\\u8db3\\n\"}\n\n"
      "data: {\"t\":\"end\"}\n\n";
  size_t n = wf_collect_answer(sse, std::strlen(sse), out, sizeof(out), err, sizeof(err));
  std::string want = std::string(kNei) + " " + kBuZu + "\n";
  checkStr(std::string(out, n), want.c_str(), "two text frames join into one answer");
  checkStr(err, "", "no error was recorded");

  // \u 之外的转义
  const char* esc = "data: {\"t\":\"text\",\"d\":\"a\\\"b\\\\c\\/d\\te\"}\n\n";
  n = wf_collect_answer(esc, std::strlen(esc), out, sizeof(out), err, sizeof(err));
  checkStr(std::string(out, n), "a\"b\\c/d\te", "quotes, backslashes, slashes and tabs decode");

  // 代理对 → 四字节 UTF-8；半个代理 → 一个问号
  const char* emoji = "data: {\"t\":\"text\",\"d\":\"\\ud83d\\ude00\"}\n\n";
  n = wf_collect_answer(emoji, std::strlen(emoji), out, sizeof(out), err, sizeof(err));
  checkStr(std::string(out, n), "\xf0\x9f\x98\x80", "a surrogate pair becomes one character");
  const char* half = "data: {\"t\":\"text\",\"d\":\"\\ud83d!\"}\n\n";
  n = wf_collect_answer(half, std::strlen(half), out, sizeof(out), err, sizeof(err));
  checkStr(std::string(out, n), "?!", "a lone surrogate becomes a question mark");

  // 错误帧：把已经收到的留下，把原因说出来
  const char* boom =
      "data: {\"t\":\"text\",\"d\":\"half\"}\n\n"
      "data: {\"t\":\"err\",\"d\":\"upstream timeout\"}\n\n";
  n = wf_collect_answer(boom, std::strlen(boom), out, sizeof(out), err, sizeof(err));
  checkStr(std::string(out, n), "half", "the text before the error is kept");
  checkStr(err, "upstream timeout", "the reason is reported");

  // 截断：写得下多少写多少，绝不过线
  char small[4];
  n = wf_collect_answer("data: {\"t\":\"text\",\"d\":\"abcdefgh\"}\n\n", 34, small, sizeof(small),
                        err, sizeof(err));
  checkEq(static_cast<long>(n), 3, "a four-byte buffer holds three characters and a terminator");
  checkStr(small, "abc", "and they are the first three");

  // 空输入
  checkEq(static_cast<long>(wf_collect_answer("", 0, out, sizeof(out), err, sizeof(err))), 0,
          "empty input gives nothing");
  checkStr(out, "", "and the buffer is cleared");
  checkEq(static_cast<long>(wf_collect_answer(nullptr, 0, out, sizeof(out), err, sizeof(err))), 0,
          "null input is not a crash");
  // 没有任何 text 帧
  n = wf_collect_answer("data: {\"t\":\"end\"}\n\n", 20, out, sizeof(out), err, sizeof(err));
  checkEq(static_cast<long>(n), 0, "an empty answer stays empty");
}

static void test_serialize() {
  wf_state_t s;
  wf_init(&s);
  wf_create(&s, "daily", "每日 | 小结", WF_DAILY, 0, 480, 86400u * 20000u, 0);
  wf_create(&s, "manual1", "", WF_MANUAL, 0, 0, 1000, 0);
  wf_item_t* d = wf_find(&s, "daily");
  d->prompt_bytes = 42;
  wf_mark_run(d, 100, 130, true, 200, "好", 0);
  wf_mark_run(d, 200, 260, false, 0, "失败 | 原因", 0);

  char buf[WF_INDEX_MAX];
  const size_t len = wf_serialize(&s, buf, sizeof(buf));
  check(len > 0, "serialize wrote something");
  std::string text(buf, len);
  check(text.rfind("W1|2|2\n", 0) == 0, "the header counts two workflows and two runs");
  check(text.find("W|daily|daily|1|0|480|42|") != std::string::npos, "the daily line is there");
  check(text.find("每日 | 小结") != std::string::npos, "the title with a | survives");

  wf_state_t back;
  char why[WF_WHY_MAX];
  const wf_status_t ps = wf_parse(&back, buf, len, why, sizeof(why));
  if (ps != WF_OK) {
    std::printf("    [parse said] %s\n    [text]\n%s\n", why, text.c_str());
  }
  checkEq(ps, WF_OK, "parse accepts its own output");
  const wf_item_t* bd = wf_find_const(&back, "daily");
  check(bd != nullptr, "the workflow came back");
  if (bd == nullptr) {
    return;
  }
  checkEq(bd->trigger, WF_DAILY, "the trigger came back");
  checkEq(bd->at_min, 480, "the minute came back");
  checkEq(bd->prompt_bytes, 42, "the prompt size came back");
  checkEq(bd->run_count, 2, "both runs came back");
  checkStr(bd->title, "每日 | 小结", "the title with a | came back whole");
  checkStr(run_why(bd, 0), "好", "the first run's reason came back");
  checkStr(run_why(bd, 1), "失败 | 原因", "a run reason with a | came back whole");
  checkEq(bd->last_run, 260, "last_run came back");
  checkEq(bd->fails, 1, "the failure count came back");
  const wf_item_t* bm = wf_find_const(&back, "manual1");
  check(bm != nullptr && bm->next_run == 0, "the manual workflow kept its zero schedule");

  // 拒绝：每一种都必须是 STATE 且把状态清干净
  const char* bad[] = {
      "",
      "garbage without a newline",
      "W1|1|0\n",                          // 声明了一行却没有
      "W1|x|0\n",                          // 非数字
      "W1|1|0\nX|a\n",                     // 不认识的类型
      "W1|1|0\nW|a|weekly|1|0|0|0|0|0|0|\n",  // 不认识的触发方式
      "W1|1|0\nW|Bad|manual|1|0|0|0|0|0|0|\n",  // 不合法的名字
      "W1|0|1\nR|ghost|1|1|1|1|x\n",       // 没有对应的 W 行
      nullptr,
  };
  for (size_t i = 0; bad[i] != nullptr; ++i) {
    wf_state_t junk;
    wf_init(&junk);
    wf_create(&junk, "keep", "", WF_EVERY, 5, 0, 0, 0);
    why[0] = '\0';
    const char* text_in = bad[i];
    checkEq(wf_parse(&junk, text_in, std::strlen(text_in), why, sizeof(why)), WF_ERR_STATE,
            "a bad index is refused");
    check(why[0] != '\0', "and it says why");
    bool empty = true;
    for (int k = 0; k < WF_MAX; ++k) {
      if (junk.items[k].used) {
        empty = false;
      }
    }
    check(empty, "a refused index leaves nothing behind");
  }

  // 缓冲区不够：一行都不写
  checkEq(static_cast<long>(wf_serialize(&s, buf, 8)), 0, "a tiny buffer writes nothing");
  checkEq(wf_parse(&back, nullptr, 0, why, sizeof(why)), WF_ERR_INVALID, "null text refused");
  checkEq(wf_parse(&back, "W1|0|0\n", std::strlen("W1|0|0\n"), nullptr, 0), WF_OK,
          "an empty table parses");
}

int main() {
  test_names();
  test_triggers();
  test_create();
  test_next_after();
  test_trigger_change();
  test_due();
  test_mark_run();
  test_collect_answer();
  test_serialize();

  if (failures == 0) {
    std::printf("PASS workflow_core (%d checks)\n", checks);
    return 0;
  }
  std::printf("FAIL workflow_core (%d of %d checks failed)\n", failures, checks);
  return 1;
}
