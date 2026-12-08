// appmgr_core 的宿主测试：统计字段、配额边界、错误环的顺序与截断。
//
// 这一层只做算术，所以每个用例都用能算得出的数：环写满 8 条之后第 9 条必须顶掉
// 最旧的一条；UTF-8 截断不能把汉字切一半；配额判断要在溢出时也拒绝。
#include <cstdio>
#include <cstring>
#include <string>

#include "appmgr_core.h"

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

static void test_kinds() {
  checkStr(apmgr_kind_name(APMGR_RUNTIME), "runtime", "runtime name");
  checkStr(apmgr_kind_name(APMGR_QUOTA), "quota", "quota name");
  checkStr(apmgr_kind_name(APMGR_STORAGE), "storage", "storage name");
  checkStr(apmgr_kind_name(APMGR_KIND_COUNT), "runtime", "unknown kind folds to runtime");
  checkStr(apmgr_kind_text(APMGR_QUOTA), "超出配额", "quota text");
  checkEq(apmgr_kind_from("network", 7), APMGR_NETWORK, "parse network");
  checkEq(apmgr_kind_from("QUOTA", 5), APMGR_QUOTA, "parse is case insensitive");
  checkEq(apmgr_kind_from("nonsense", 8), APMGR_RUNTIME, "unknown kind parses as runtime");
  checkEq(apmgr_kind_from(nullptr, 0), APMGR_RUNTIME, "null kind parses as runtime");
  checkStr(apmgr_status_name(APMGR_ERR_BYTES), "bytes", "status name");
  checkStr(apmgr_status_text(APMGR_ERR_FILES), "文件数量到上限了（先删掉几个）", "status text");
  checkStr(apmgr_status_text(APMGR_ERR_BYTES), "总字节到上限了（先删掉一些内容）", "byte status text");
}

static void test_names() {
  check(apmgr_name_ok("counter", 7), "plain name ok");
  check(apmgr_name_ok("a", 1), "single letter ok");
  check(apmgr_name_ok("app-2_x", 7), "dash and underscore ok");
  check(!apmgr_name_ok("Counter", 7), "uppercase refused");
  check(!apmgr_name_ok("2app", 4) == false, "digit first is allowed");
  check(!apmgr_name_ok("-app", 4), "dash first refused");
  check(!apmgr_name_ok("app.name", 8), "dot refused");
  check(!apmgr_name_ok("", 0), "empty refused");
  check(!apmgr_name_ok("app name", 8), "space refused");
  char too_long[APMGR_NAME_MAX + 2];
  std::memset(too_long, 'a', sizeof(too_long));
  check(!apmgr_name_ok(too_long, APMGR_NAME_MAX + 1), "past the cap refused");
  check(apmgr_name_ok(too_long, APMGR_NAME_MAX), "exactly at the cap ok");
}

static void test_upsert() {
  apmgr_state_t s;
  apmgr_init(&s);
  check(apmgr_find(&s, "counter") == nullptr, "nothing before an upsert");

  apmgr_status_t st = APMGR_ERR_INVALID;
  apmgr_app_t* a = apmgr_upsert(&s, "counter", &st);
  check(a != nullptr, "upsert creates");
  checkEq(st, APMGR_OK, "upsert reports ok");
  checkStr(a->name, "counter", "name copied");
  checkEq(a->errors, 0, "no errors yet");
  checkEq(a->count, 0, "empty ring");

  apmgr_app_t* again = apmgr_upsert(&s, "counter", &st);
  check(again == a, "upsert finds the same record");
  checkEq(st, APMGR_OK, "second upsert still ok");

  check(apmgr_upsert(&s, "Bad Name", &st) == nullptr, "bad name refused");
  checkEq(st, APMGR_ERR_INVALID, "bad name status");

  for (int i = 0; i < APMGR_MAX_APPS - 1; ++i) {
    char name[8];
    std::snprintf(name, sizeof(name), "app%d", i);
    check(apmgr_upsert(&s, name, &st) != nullptr, "filling the table");
  }
  check(apmgr_upsert(&s, "onemore", &st) == nullptr, "table full");
  checkEq(st, APMGR_ERR_FULL, "full status");

  check(apmgr_remove(&s, "counter"), "remove works");
  check(apmgr_find(&s, "counter") == nullptr, "gone after remove");
  check(!apmgr_remove(&s, "counter"), "removing twice is not a success");
  check(apmgr_upsert(&s, "counter", &st) != nullptr, "slot reused after remove");
}

static void test_stats() {
  apmgr_state_t s;
  apmgr_init(&s);
  apmgr_status_t st;
  apmgr_app_t* a = apmgr_upsert(&s, "counter", &st);
  apmgr_set_stats(a, 3, 4096, 2, "v7", 5, 512, 1600000123);
  checkEq(a->files, 3, "files recorded");
  checkEq(a->bytes, 4096, "bytes recorded");
  checkEq(a->versions, 2, "versions recorded");
  checkStr(a->published, "v7", "published recorded");
  checkEq(a->data_keys, 5, "data keys recorded");
  checkEq(a->data_bytes, 512, "data bytes recorded");
  checkEq(a->updated, 1600000123, "mtime recorded");

  apmgr_set_stats(a, 1, 10, 0, nullptr, 0, 0, 1600000200);
  checkStr(a->published, "", "null published clears the field");
  apmgr_set_stats(a, 1, 10, 0, "", 0, 0, 0);
  checkStr(a->published, "", "empty published stays empty");

  // An app over budget still reports its real size: the page has to be able to say
  // "over budget" rather than a number that was clamped to look tidy.
  apmgr_set_stats(a, 30, APMGR_BYTES_MAX + 1000, 0, "v1", 0, 0, 0);
  checkEq(a->files, 30, "file count not clamped");
  check(a->bytes > APMGR_BYTES_MAX, "byte count not clamped");
}

static void test_quota() {
  apmgr_limits_t lim = apmgr_limits_default();
  checkEq(lim.max_files, APMGR_FILE_MAX, "default file cap");
  checkEq(lim.max_bytes, APMGR_BYTES_MAX, "default byte cap");

  checkEq(apmgr_check(lim, 0, 0, 1, 100), APMGR_OK, "room for one file");
  checkEq(apmgr_check(lim, 23, 0, 1, 0), APMGR_OK, "exactly at the file cap");
  checkEq(apmgr_check(lim, 24, 0, 1, 0), APMGR_ERR_FILES, "one past the file cap");
  checkEq(apmgr_check(lim, 0, APMGR_BYTES_MAX - 100, 0, 100), APMGR_OK, "exactly at the byte cap");
  checkEq(apmgr_check(lim, 0, APMGR_BYTES_MAX - 99, 0, 100), APMGR_ERR_BYTES,
          "one byte past the byte cap");
  checkEq(apmgr_check(lim, 0, 0xFFFFFF00u, 0, 0x200u), APMGR_ERR_BYTES, "overflow refused");
  checkEq(apmgr_check(lim, 30, 0, 0, 0), APMGR_ERR_FILES, "already over the cap");

  apmgr_limits_t zero;
  zero.max_files = 0;
  zero.max_bytes = 0;
  checkEq(apmgr_check(zero, 999, 0xFFFF0000u, 999, 0x1000), APMGR_OK, "zero limits mean unlimited");
}

static void test_errors() {
  apmgr_state_t s;
  apmgr_init(&s);
  apmgr_status_t st;
  apmgr_app_t* a = apmgr_upsert(&s, "counter", &st);

  apmgr_note_error(a, APMGR_RUNTIME, "boom", 4, 100);
  checkEq(a->errors, 1, "one error counted");
  checkEq(a->count, 1, "one record in the ring");
  checkEq(a->last_error, 100, "last_error stamped");

  apmgr_error_t out[APMGR_RING];
  size_t n = apmgr_recent(a, out, APMGR_RING);
  checkEq(n, 1, "one record back");
  checkStr(out[0].text, "boom", "text kept");
  checkEq(out[0].kind, APMGR_RUNTIME, "kind kept");
  checkEq(out[0].at, 100, "time kept");

  // Fill past the ring: the ninth record drops the first, and the newest comes first
  // out of apmgr_recent().
  for (int i = 0; i < 12; ++i) {
    char text[16];
    std::snprintf(text, sizeof(text), "e%d", i);
    apmgr_note_error(a, APMGR_NETWORK, text, std::strlen(text), (uint32_t)(200 + i));
  }
  checkEq(a->errors, 13, "total keeps counting past the ring");
  checkEq(a->count, APMGR_RING, "ring saturates");
  n = apmgr_recent(a, out, APMGR_RING);
  checkEq(n, APMGR_RING, "ring returns eight");
  checkStr(out[0].text, "e11", "newest first");
  checkStr(out[APMGR_RING - 1].text, "e4", "oldest kept is the ninth from the end");
  checkEq(out[0].at, 211, "newest timestamp");

  // A cap smaller than the ring is honoured.
  apmgr_error_t two[2];
  checkEq(apmgr_recent(a, two, 2), 2, "caller cap honoured");
  checkStr(two[0].text, "e11", "cap keeps the newest");

  // Truncation never splits a UTF-8 character.
  std::string hanzi;
  for (int i = 0; i < 100; ++i) hanzi += "错";
  apmgr_note_error(a, APMGR_QUOTA, hanzi.c_str(), hanzi.size(), 500);
  n = apmgr_recent(a, out, APMGR_RING);
  // 160 is not a multiple of 3, so the last hanzi would be half a character: 53 whole
  // hanzi (159 bytes) is what fits.
  checkStr(out[0].text, hanzi.substr(0, 159).c_str(), "long text truncated on a char boundary");
  checkEq(out[0].len, 159, "truncated length stops on the char boundary");

  apmgr_note_error(a, APMGR_STORAGE, nullptr, 0, 501);
  n = apmgr_recent(a, out, APMGR_RING);
  checkStr(out[0].text, "", "null text stored as empty");
  checkEq(out[0].len, 0, "null text length zero");

  // Out-of-range kinds fold to runtime instead of writing a byte nobody can name.
  apmgr_note_error(a, (apmgr_kind_t)99, "x", 1, 502);
  n = apmgr_recent(a, out, APMGR_RING);
  checkEq(out[0].kind, APMGR_RUNTIME, "unknown kind folds to runtime");

  // A brand new app starts clean.
  apmgr_app_t* b = apmgr_upsert(&s, "fresh", &st);
  checkEq(b->errors, 0, "new app has no errors");
  checkEq(apmgr_recent(nullptr, out, APMGR_RING), 0, "null app returns nothing");
  checkEq(apmgr_recent(b, nullptr, APMGR_RING), 0, "null out returns nothing");
  checkEq(apmgr_recent(b, out, 0), 0, "zero capacity returns nothing");
  apmgr_note_error(nullptr, APMGR_RUNTIME, "x", 1, 1);
  check(true, "note_error on null is a no-op");
}

// AppManager::forgetStale() drops one record per pass and rescans from the head
// afterwards, so what it leans on is this: removing a record must leave every
// other record exactly as it was (stats, errors, ring) and keep them findable.
static void test_remove_leaves_the_rest_alone() {
  apmgr_state_t s;
  apmgr_init(&s);
  apmgr_status_t st;
  const char* names[3] = {"alpha", "beta", "gamma"};
  for (int i = 0; i < 3; ++i) {
    apmgr_app_t* a = apmgr_upsert(&s, names[i], &st);
    check(a != nullptr, "filled a slot");
    apmgr_set_stats(a, (uint16_t)(i + 1), (uint32_t)(1000 * (i + 1)), (uint8_t)i, "v1",
                    (uint16_t)i, (uint32_t)(10 * i), (uint32_t)(100 + i));
    apmgr_note_error(a, APMGR_RUNTIME, "boom", 4, (uint32_t)(200 + i));
  }
  // The middle one goes: alpha's and gamma's numbers must survive untouched.
  check(apmgr_remove(&s, "beta"), "removed the middle record");
  check(apmgr_find(&s, "beta") == nullptr, "the middle one is gone");
  const apmgr_app_t* a = apmgr_find_const(&s, "alpha");
  check(a != nullptr, "alpha still there");
  if (a != nullptr) {
    checkEq(a->files, 1, "alpha files unchanged");
    checkEq(a->bytes, 1000u, "alpha bytes unchanged");
    checkEq(a->errors, 1, "alpha error count unchanged");
  }
  const apmgr_app_t* g = apmgr_find_const(&s, "gamma");
  check(g != nullptr, "gamma still there");
  if (g != nullptr) {
    checkEq(g->files, 3, "gamma files unchanged");
    checkEq(g->bytes, 3000u, "gamma bytes unchanged");
    checkEq(g->errors, 1, "gamma error count unchanged");
  }
  int used = 0;
  for (int i = 0; i < APMGR_MAX_APPS; ++i) {
    if (s.items[i].used) ++used;
  }
  checkEq(used, 2, "two records left");
  // Removing the first of two, then the last one, empties the table cleanly.
  check(apmgr_remove(&s, "alpha"), "removed the first record");
  check(apmgr_find_const(&s, "gamma") != nullptr, "gamma survives the first removal");
  check(apmgr_remove(&s, "gamma"), "removed the last record");
  used = 0;
  for (int i = 0; i < APMGR_MAX_APPS; ++i) {
    if (s.items[i].used) ++used;
  }
  checkEq(used, 0, "table empty");
}

int main() {
  test_kinds();
  test_names();
  test_upsert();
  test_stats();
  test_quota();
  test_errors();
  test_remove_leaves_the_rest_alone();

  if (failures == 0) {
    std::printf("PASS appmgr_core (%d checks)\n", checks);
    return 0;
  }
  std::printf("FAIL appmgr_core (%d of %d checks failed)\n", failures, checks);
  return 1;
}
