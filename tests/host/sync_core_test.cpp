// sync_core 的宿主测试：决定表、配额、离线队列、导出与回放。
//
// 这里不测网络——这一层根本没有网络代码。它测的是那些一旦错了就会
// 悄悄丢数据的地方：把"只有一边改过"判成冲突（于是每次同步都多出一份
// 存档）、把删除当成没变化（于是删掉的东西被"补"回来）、时钟不准时
// 用 mtime 判先后、队列在断网时无限重试同一条。
#include <cstdio>
#include <cstring>
#include <string>

#include "sync_core.h"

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

// ---------------------------------------------------------------------------

static void test_names() {
  check(sync_name_ok("sess0", 5), "sess0 is a legal name");
  check(sync_name_ok("page.demo", 9), "a dot is legal");
  check(sync_name_ok("a", 1), "one character is enough");
  check(sync_name_ok("9lives", 6), "a digit first is legal");
  check(!sync_name_ok("", 0), "empty refused");
  check(!sync_name_ok("Sess0", 5), "uppercase refused");
  check(!sync_name_ok(".hidden", 7), "leading dot refused");
  check(!sync_name_ok("-dash", 5), "leading dash refused");
  check(!sync_name_ok("with space", 10), "a space refused");
  check(!sync_name_ok("a/b", 3), "a slash refused");
  check(!sync_name_ok(nullptr, 1), "null refused");
  {
    std::string tooLong(SYNC_NAME_MAX + 1, 'a');
    check(!sync_name_ok(tooLong.data(), tooLong.size()), "too long refused");
    std::string exact(SYNC_NAME_MAX, 'a');
    check(sync_name_ok(exact.data(), exact.size()), "exactly at the cap is fine");
  }
}

static void test_records() {
  sync_state_t s;
  sync_init(&s);
  checkEq(s.count, 0, "a fresh state is empty");

  sync_record_t* r = nullptr;
  checkEq(sync_upsert(&s, "sess0", 5, &r), SYNC_OK, "add one");
  check(r != nullptr, "the caller gets the record back");
  checkEq(s.count, 1, "count moved");
  checkStr(r->key, "sess0", "the key was copied");
  check(r->used, "the slot is marked used");
  checkEq(r->local_hash, 0, "a new record starts empty");

  sync_record_t* again = nullptr;
  checkEq(sync_upsert(&s, "sess0", 5, &again), SYNC_OK, "adding the same name is not an error");
  checkEq(s.count, 1, "and does not grow the table");
  check(again == r, "it hands back the same slot");
  again->bytes = 42;

  check(sync_find(&s, "sess0", 5) == r, "find returns the record");
  check(sync_find(&s, "SESS0", 5) == nullptr, "names are case sensitive");
  check(sync_find(&s, "sess", 4) == nullptr, "a prefix is not a match");
  check(sync_key_taken(&s, "sess0", 5), "key_taken agrees with find");
  check(!sync_key_taken(&s, "sess1", 5), "a free name is free");
  check(sync_find_const(&s, "sess0", 5) == r, "the const view finds it too");

  checkEq(sync_upsert(&s, "Bad Name", 8, nullptr), SYNC_ERR_INVALID, "an illegal name refused");
  checkEq(sync_upsert(nullptr, "a", 1, nullptr), SYNC_ERR_INVALID, "null state refused");

  // 填满
  char name[16];
  for (int i = 1; i < SYNC_MAX_RECORDS; ++i) {
    std::snprintf(name, sizeof(name), "k%d", i);
    checkEq(sync_upsert(&s, name, std::strlen(name), nullptr), SYNC_OK, "filling up");
  }
  checkEq(s.count, SYNC_MAX_RECORDS, "the table is full");
  checkEq(sync_upsert(&s, "onemore", 7, nullptr), SYNC_ERR_FULL, "one past the cap is refused");
}

// 决定表：每一行断言一个"读代码时会读错"的情形。
static void test_decide() {
  sync_record_t r;
  std::memset(&r, 0, sizeof(r));
  checkEq(sync_decide(&r), SYNC_SKIP, "an unused record does nothing");
  checkEq(sync_decide(nullptr), SYNC_SKIP, "null does nothing");
  r.used = true;

  // 两边都没有
  checkEq(sync_decide(&r), SYNC_SKIP, "nothing anywhere");

  // 只有本地
  r.local_hash = 11;
  checkEq(sync_decide(&r), SYNC_PUSH, "local only pushes");

  // 只有远端
  std::memset(&r, 0, sizeof(r));
  r.used = true;
  r.remote_hash = 22;
  checkEq(sync_decide(&r), SYNC_PULL, "remote only pulls");

  // 两边一样
  std::memset(&r, 0, sizeof(r));
  r.used = true;
  r.local_hash = 33;
  r.remote_hash = 33;
  checkEq(sync_decide(&r), SYNC_SKIP, "same hash is nothing to do");

  // 上次同步之后只有本地改了：这一条最该被判成 PUSH，判成冲突就会多出一份存档
  r.base_hash = 33;
  r.local_hash = 34;
  checkEq(sync_decide(&r), SYNC_PUSH, "local changed only pushes");

  // 只有远端改了
  r.base_hash = 33;
  r.local_hash = 33;
  r.remote_hash = 35;
  checkEq(sync_decide(&r), SYNC_PULL, "remote changed only pulls");

  // 两边都改了
  r.base_hash = 33;
  r.local_hash = 34;
  r.remote_hash = 35;
  checkEq(sync_decide(&r), SYNC_CONFLICT, "both changed is a conflict");

  // 从没同步过、两边各自存在且不同：同样是冲突，不能默认本地赢
  r.base_hash = 0;
  checkEq(sync_decide(&r), SYNC_CONFLICT, "never synced and different is a conflict");

  // 本地删了，远端没有：不用发墓碑
  std::memset(&r, 0, sizeof(r));
  r.used = true;
  r.local_deleted = true;
  r.local_mtime = 100;
  checkEq(sync_decide(&r), SYNC_SKIP, "a tombstone with nothing on the other side is quiet");

  // 本地删了，远端还是老的：推删除
  r.remote_hash = 44;
  r.remote_mtime = 90;
  checkEq(sync_decide(&r), SYNC_DELETE_REMOTE, "an older remote copy gets deleted");

  // 本地删了，远端在那之后又改过：拉回来，别删别人的新改动
  r.remote_mtime = 110;
  checkEq(sync_decide(&r), SYNC_PULL, "a newer remote edit beats a local tombstone");

  // 远端删了，本地没动：跟着删
  std::memset(&r, 0, sizeof(r));
  r.used = true;
  r.remote_deleted = true;
  r.remote_mtime = 200;
  checkEq(sync_decide(&r), SYNC_SKIP, "a remote tombstone with nothing local is quiet");
  r.local_hash = 55;
  r.local_mtime = 190;
  checkEq(sync_decide(&r), SYNC_DELETE_LOCAL, "an older local copy gets deleted");

  // 远端删了，但本地在那之后改过：推上去，内容不该被删掉
  r.local_mtime = 210;
  checkEq(sync_decide(&r), SYNC_PUSH, "a newer local edit beats a remote tombstone");

  // 两边都删了
  std::memset(&r, 0, sizeof(r));
  r.used = true;
  r.local_deleted = true;
  r.remote_deleted = true;
  r.local_hash = 66;
  r.remote_hash = 66;
  checkEq(sync_decide(&r), SYNC_SKIP, "both tombstoned is done");
}

static void test_plan() {
  sync_state_t s;
  sync_init(&s);
  sync_record_t* r = nullptr;
  sync_upsert(&s, "zeta", 4, &r);
  r->local_hash = 1;
  sync_upsert(&s, "alpha", 5, &r);
  r->remote_hash = 2;
  sync_upsert(&s, "mid", 3, &r);
  r->local_hash = 3;
  r->remote_hash = 3;  // 这一条是 SKIP

  sync_action_t actions[8];
  const char* keys[8];
  const size_t n = sync_plan(&s, actions, keys, 8);
  checkEq(n, 2, "only the two live records make the plan");
  checkStr(keys[0], "alpha", "the plan is sorted, so a log is comparable");
  checkStr(keys[1], "zeta", "second key");
  checkEq(actions[0], SYNC_PULL, "alpha pulls");
  checkEq(actions[1], SYNC_PUSH, "zeta pushes");

  checkEq(sync_plan(&s, actions, keys, 1), 1, "the caller's capacity is honoured");
  checkEq(sync_plan(nullptr, actions, keys, 8), 0, "null state plans nothing");
  checkEq(sync_plan(&s, nullptr, keys, 8), 0, "null out plans nothing");
  checkEq(sync_plan(&s, actions, keys, 0), 0, "zero capacity plans nothing");

  sync_state_t empty;
  sync_init(&empty);
  checkEq(sync_plan(&empty, actions, keys, 8), 0, "an empty table plans nothing");
}

static void test_conflict_name() {
  sync_record_t r;
  std::memset(&r, 0, sizeof(r));
  r.used = true;
  std::strcpy(r.key, "page.demo");
  r.remote_mtime = 1000;

  char out[SYNC_PATH_MAX];
  check(sync_conflict_name(&r, out, sizeof(out)), "a conflict name is produced");
  const std::string name(out);
  check(name.rfind("page.demo@conflict-", 0) == 0, "it starts with the original name");
  check(name.size() > std::strlen("page.demo@conflict-"), "and carries a stamp");
  check(name.find('/') == std::string::npos, "the archive name is still a legal path");

  // 同一个时间戳两次得到同一个名字（调用方靠它去重）
  char again[SYNC_PATH_MAX];
  check(sync_conflict_name(&r, again, sizeof(again)), "second call works");
  checkStr(again, out, "the same record gives the same name");

  // 时间戳不同名字就不同
  r.remote_mtime = 1001;
  char other[SYNC_PATH_MAX];
  check(sync_conflict_name(&r, other, sizeof(other)), "third call works");
  check(std::string(other) != name, "a different mtime gives a different name");

  // 远端时间为 0（只有本地时间）时用本地时间
  r.remote_mtime = 0;
  r.local_mtime = 7;
  check(sync_conflict_name(&r, out, sizeof(out)), "falls back to the local mtime");
  checkStr(out, "page.demo@conflict-7", "base36 of 7 is 7");

  check(!sync_conflict_name(&r, out, 4), "a tiny buffer is refused rather than truncated");
  check(!sync_conflict_name(nullptr, out, sizeof(out)), "null record refused");
  check(!sync_conflict_name(&r, nullptr, sizeof(out)), "null out refused");
}

static void test_quota() {
  checkEq(sync_check_push(1024, 0), SYNC_OK, "a small record fits");
  checkEq(sync_check_push(SYNC_RECORD_BYTES, 0), SYNC_OK, "exactly at the record cap is fine");
  checkEq(sync_check_push(SYNC_RECORD_BYTES + 1, 0), SYNC_ERR_TOO_BIG, "one byte over is refused");

  checkEq(sync_check_push(1024, SYNC_TOTAL_BYTES - 1024), SYNC_OK, "exactly filling the total is fine");
  checkEq(sync_check_push(1025, SYNC_TOTAL_BYTES - 1024), SYNC_ERR_QUOTA, "one byte over the total");
  checkEq(sync_check_push(1, SYNC_TOTAL_BYTES), SYNC_ERR_QUOTA, "a full budget takes nothing");
  checkEq(sync_check_push(0, SYNC_TOTAL_BYTES), SYNC_OK, "an empty record always fits");

  // used 已经超过上限（被别处写坏了）：不能因为减法溢出就放行
  checkEq(sync_check_push(1, SYNC_TOTAL_BYTES + 100), SYNC_ERR_QUOTA, "an over-quota table refuses");
  checkEq(sync_check_push(SYNC_RECORD_BYTES + 1, SYNC_TOTAL_BYTES + 100), SYNC_ERR_TOO_BIG,
          "the per-record cap is checked first");
}

static void test_queue() {
  sync_queue_t q;
  sync_queue_init(&q);
  checkEq(sync_queue_pending(&q), 0, "a fresh queue is empty");

  checkEq(sync_queue_add(&q, SYNC_OP_PUSH, "sess0", 5, 11), SYNC_OK, "add a push");
  checkEq(sync_queue_pending(&q), 1, "one job");
  checkEq(sync_queue_add(&q, SYNC_OP_PULL, "page.demo", 9, 22), SYNC_OK, "add a pull");

  // 同一条记录再排一次：改成最新动作，并且当没试过
  q.jobs[0].attempts = 3;
  q.jobs[0].next_try = 999;
  checkEq(sync_queue_add(&q, SYNC_OP_DELETE_REMOTE, "sess0", 5, 33), SYNC_OK,
          "re-queuing the same key is not an error");
  checkEq(sync_queue_pending(&q), 2, "and does not grow the queue");
  checkEq(q.jobs[0].op, SYNC_OP_DELETE_REMOTE, "the op was replaced");
  checkEq(q.jobs[0].hash, 33, "the hash was replaced");
  checkEq(q.jobs[0].attempts, 0, "the retry count was reset");
  checkEq(q.jobs[0].next_try, 0, "and it is due immediately");

  checkEq(sync_queue_add(&q, SYNC_OP_PUSH, "Bad", 3, 1), SYNC_ERR_INVALID, "an illegal name refused");
  checkEq(sync_queue_add(&q, SYNC_OP_COUNT, "ok", 2, 1), SYNC_ERR_INVALID, "an illegal op refused");
  checkEq(sync_queue_add(nullptr, SYNC_OP_PUSH, "ok", 2, 1), SYNC_ERR_INVALID, "null queue refused");

  // due
  sync_job_t due[SYNC_QUEUE_MAX];
  checkEq(sync_queue_due(&q, 100, due, SYNC_QUEUE_MAX), 2, "both are due when next_try is 0");
  checkStr(due[0].key, "sess0", "due keeps table order");

  // done
  check(sync_queue_done(&q, "sess0", 5), "done removes one");
  checkEq(sync_queue_pending(&q), 1, "the queue shrank");
  check(!sync_queue_done(&q, "sess0", 5), "removing it twice reports nothing found");
  check(!sync_queue_done(&q, "nope", 4), "an unknown key reports nothing found");
  check(!sync_queue_done(nullptr, "x", 1), "null queue refused");

  // retry：5, 10, 20, 40, 80 秒，第六次放弃
  sync_queue_init(&q);
  sync_queue_add(&q, SYNC_OP_PUSH, "a", 1, 1);
  const unsigned long waits[5] = {5, 10, 20, 40, 80};
  unsigned long now = 1000;
  for (int i = 0; i < 5; ++i) {
    checkEq(sync_queue_retry(&q, "a", 1, static_cast<uint32_t>(now)), SYNC_OK, "retry accepted");
    checkEq(q.jobs[0].attempts, i + 1, "attempts counted");
    checkEq(q.jobs[0].next_try, now + waits[i], "the backoff doubles");
    checkEq(sync_queue_due(&q, static_cast<uint32_t>(now), due, 4), 0, "not due yet");
    checkEq(sync_queue_due(&q, static_cast<uint32_t>(now + waits[i]), due, 4), 1, "due at the mark");
    now += waits[i] + 1;
  }
  checkEq(sync_queue_retry(&q, "a", 1, static_cast<uint32_t>(now)), SYNC_ERR_STATE,
          "the sixth failure gives up");
  checkEq(sync_queue_pending(&q), 0, "a given-up job leaves the queue");
  checkEq(sync_queue_retry(&q, "a", 1, static_cast<uint32_t>(now)), SYNC_ERR_NOT_FOUND,
          "and is not there to retry again");

  // 队列满了
  sync_queue_init(&q);
  char key[8];
  for (int i = 0; i < SYNC_QUEUE_MAX; ++i) {
    std::snprintf(key, sizeof(key), "k%d", i);
    checkEq(sync_queue_add(&q, SYNC_OP_PUSH, key, std::strlen(key), static_cast<uint32_t>(i)),
            SYNC_OK, "filling the queue");
  }
  checkEq(sync_queue_pending(&q), static_cast<long>(SYNC_QUEUE_MAX), "the queue is full");
  checkEq(sync_queue_add(&q, SYNC_OP_PUSH, "overflow", 8, 1), SYNC_ERR_FULL, "one past the cap");
  checkEq(sync_queue_due(&q, 0, due, 3), 3, "due honours the caller's capacity");
  checkEq(sync_queue_pending(nullptr), 0, "null queue has nothing pending");
}

static void test_export_and_round_trip() {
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

  char buf[SYNC_EXPORT_MAX];
  const size_t n = sync_export(&s, &q, buf, sizeof(buf));
  check(n > 0, "the export wrote something");
  const std::string text(buf, n);
  check(text.find("records 1") != std::string::npos, "it says how many records");
  check(text.find("last-sync 1700000000") != std::string::npos, "it says when");
  check(text.find("R sess0 action=pull") != std::string::npos, "and what each record wants");
  check(text.find("local=286331153") != std::string::npos, "hashes are in the export");
  checkEq(sync_export(&s, &q, buf, 8), 0, "a tiny buffer exports nothing rather than a half line");
  checkEq(sync_export(nullptr, &q, buf, sizeof(buf)), 0, "null state exports nothing");

  // 落盘格式：写进去再读回来，一切照旧
  const size_t len = sync_serialize(&s, &q, buf, sizeof(buf));
  check(len > 0, "serialize wrote something");
  checkEq((long)std::strncmp(buf, "S1|", 3), 0, "the format is versioned");

  sync_state_t back;
  sync_queue_t qback;
  char why[SYNC_WHY_MAX] = {0};
  checkEq(sync_parse(buf, len, &back, &qback, why, sizeof(why)), SYNC_OK, "round trip parses");
  checkEq(back.count, 1, "one record came back");
  const sync_record_t* b = sync_find_const(&back, "sess0", 5);
  check(b != nullptr, "the record is found");
  if (b != nullptr) {
    checkEq(b->local_hash, 0x11111111u, "local hash survived");
    checkEq(b->remote_hash, 0x22222222u, "remote hash survived");
    checkEq(b->base_hash, 0x11111111u, "base hash survived");
    checkEq(b->bytes, 4096, "the byte count survived");
  }
  checkEq(back.last_sync, 1700000000u, "the sync time survived");

  // 云端版本号：随记录落盘，因为下一次 PUT 要拿它当 base
  std::memset(&s, 0, sizeof(s));
  sync_init(&s);
  sync_upsert(&s, "cloudy", 6, &r);
  r->local_hash = 0x44u;
  r->remote_hash = 0x44u;
  r->remote_version = 17;
  const size_t lenv = sync_serialize(&s, nullptr, buf, sizeof(buf));
  check(lenv > 0, "a record with a cloud version serializes");
  sync_state_t backv;
  checkEq(sync_parse(buf, lenv, &backv, nullptr, why, sizeof(why)), SYNC_OK,
          "and parses back");
  const sync_record_t* bv = sync_find_const(&backv, "cloudy", 6);
  check(bv != nullptr, "the versioned record is found");
  if (bv != nullptr) checkEq(bv->remote_version, 17, "the cloud version survived");

  // 旧文件（9 个字段，没有版本号）必须还能读：读成 0，不是拒绝
  {
    const char* legacy =
        "S1|1|0|1700000000|64\n"
        "R|old|1|2|1|10|11|64|00\n";
    sync_state_t backl;
    checkEq(sync_parse(legacy, std::strlen(legacy), &backl, nullptr, why, sizeof(why)), SYNC_OK,
            "a file written before the version field still parses");
    const sync_record_t* bl = sync_find_const(&backl, "old", 3);
    check(bl != nullptr, "its record is there");
    if (bl != nullptr) {
      checkEq(bl->remote_version, 0, "the missing version reads as zero");
      checkEq(bl->local_hash, 1u, "and the rest of the line is intact");
    }
  }
  checkEq(back.total_bytes, 4096, "the total survived");

  // 墓碑
  std::memset(&s, 0, sizeof(s));
  sync_init(&s);
  sync_upsert(&s, "dead", 4, &r);
  r->local_deleted = true;
  r->remote_hash = 0x33u;
  r->local_mtime = 1234;
  const size_t len2 = sync_serialize(&s, &q, buf, sizeof(buf));
  sync_init(&back);
  sync_queue_init(&qback);
  checkEq(sync_parse(buf, len2, &back, &qback, why, sizeof(why)), SYNC_OK, "a tombstone round trips");
  b = sync_find_const(&back, "dead", 4);
  check(b != nullptr && b->local_deleted, "the tombstone flag survived");
  check(b != nullptr && b->remote_hash == 0x33u, "and so did the other side");
  checkEq(b != nullptr ? b->local_mtime : 0, 1234, "the mtime survived");

  // 队列一起回放
  sync_queue_add(&q, SYNC_OP_DELETE_REMOTE, "dead", 4, 0x33u);
  const size_t len3 = sync_serialize(&s, &q, buf, sizeof(buf));
  sync_init(&back);
  sync_queue_init(&qback);
  checkEq(sync_parse(buf, len3, &back, &qback, why, sizeof(why)), SYNC_OK, "the queue round trips");
  checkEq(sync_queue_pending(&qback), 1, "one job came back");
  checkEq(qback.jobs[0].op, SYNC_OP_DELETE_REMOTE, "with its op");
  checkStr(qback.jobs[0].key, "dead", "with its key");

  // 拒绝：读不懂就清空
  checkEq(sync_parse("garbage\n", 8, &back, &qback, why, sizeof(why)), SYNC_ERR_STATE,
          "garbage refused");
  checkEq(back.count, 0, "and the state was cleared");
  checkEq(sync_parse("", 0, &back, &qback, why, sizeof(why)), SYNC_ERR_STATE, "empty refused");
  checkEq(sync_parse(nullptr, 0, &back, &qback, why, sizeof(why)), SYNC_ERR_STATE, "null refused");
  checkEq(sync_parse(buf, len3, nullptr, &qback, why, sizeof(why)), SYNC_ERR_INVALID,
          "null state refused");

  // 头里说三条、实际一条：写了一半的样子
  {
    const char* half = "S1|3|0|0|0\nR|a|1|0|0|0|0|1|00\n";
    checkEq(sync_parse(half, std::strlen(half), &back, &qback, why, sizeof(why)), SYNC_ERR_STATE,
            "a header that promises more records is refused");
    check(std::strstr(why, "条数") != nullptr, "it says the counts disagree");
    checkEq(back.count, 0, "and nothing half-parsed is left behind");
  }
  // 字段数不对
  checkEq(sync_parse("S1|1|0\n", 7, &back, &qback, why, sizeof(why)), SYNC_ERR_STATE,
          "a short header refused");
  // 队列行里不认识的动作
  {
    const char* bad = "S1|0|1|0|0\nQ|explode|a|1|0|0\n";
    checkEq(sync_parse(bad, std::strlen(bad), &back, &qback, why, sizeof(why)), SYNC_ERR_STATE,
            "an unknown queued op refused");
    check(std::strstr(why, "动作") != nullptr, "it names the problem");
  }
  // 没有队列就带队列行：不能装作读懂了
  {
    const char* lines = "S1|0|1|0|0\nQ|push|a|1|0|0\n";
    checkEq(sync_parse(lines, std::strlen(lines), &back, nullptr, why, sizeof(why)), SYNC_ERR_STATE,
            "queue lines without a queue are refused");
  }
  // 数字位里有字母
  checkEq(sync_parse("S1|x|0|0|0\n", 11, &back, &qback, why, sizeof(why)), SYNC_ERR_STATE,
          "a non-numeric header refused");
  // 缓冲区不够时什么都不写
  checkEq(static_cast<long>(sync_serialize(&s, &q, buf, 4)), 0, "a tiny buffer writes nothing");
}

static void test_names_of_things() {
  checkStr(sync_action_name(SYNC_PUSH), "push", "action name push");
  checkStr(sync_action_name(SYNC_DELETE_REMOTE), "delete-remote", "action name delete-remote");
  checkStr(sync_action_name(SYNC_ACTION_COUNT), "?", "an out-of-range action has no name");
  checkStr(sync_op_name(SYNC_OP_PULL), "pull", "op name pull");
  checkStr(sync_op_name(SYNC_OP_COUNT), "?", "an out-of-range op has no name");
  checkStr(sync_status_name(SYNC_ERR_QUOTA), "quota", "status name quota");
  check(std::strlen(sync_status_text(SYNC_ERR_TOO_BIG)) > 8, "the refusal is a sentence");
  check(std::strlen(sync_status_text(SYNC_OK)) > 4, "success has a sentence too");
}

int main() {
  test_names();
  test_records();
  test_decide();
  test_plan();
  test_conflict_name();
  test_quota();
  test_queue();
  test_export_and_round_trip();
  test_names_of_things();

  if (failures == 0) {
    std::printf("PASS sync_core (%d checks)\n", checks);
    return 0;
  }
  std::printf("FAIL sync_core (%d of %d checks failed)\n", failures, checks);
  return 1;
}
