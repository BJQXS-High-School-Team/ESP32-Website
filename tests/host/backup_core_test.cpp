#include "backup_core.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int checks = 0;
int failures = 0;

void check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::printf("    FAIL %s\n", what);
  }
}

void checkEq(long got, long want, const char* what) {
  ++checks;
  if (got != want) {
    ++failures;
    std::printf("    FAIL %s (got %ld, want %ld)\n", what, got, want);
  }
}

void checkStr(const char* got, const char* want, const char* what) {
  ++checks;
  if (got == nullptr || std::strcmp(got, want) != 0) {
    ++failures;
    std::printf("    FAIL %s (got [%s], want [%s])\n", what, got ? got : "(null)", want);
  }
}

struct Doc {
  std::string text;
  bk_archive_t archive;
};

// 用两个值打一份合法的备份：方便各处复用。
Doc sample() {
  Doc d;
  bk_archive_t a;
  bk_init(&a);
  a.created = 1796555000u;
  std::snprintf(a.board, sizeof(a.board), "%s", "esp32-s3");
  const char* v0 = "{\"ok\":true}";
  const char* v1 = "line one\nline two\ttabbed";
  bk_status_t st = BK_OK;
  bk_entry_add(&a, "cfg", 3, (uint32_t)std::strlen(v0), bk_hash(v0, std::strlen(v0)), 0, &st);
  bk_entry_add(&a, "usr", 3, (uint32_t)std::strlen(v1), bk_hash(v1, std::strlen(v1)), 0, &st);
  const char* values[2] = {v0, v1};
  const uint32_t lengths[2] = {(uint32_t)std::strlen(v0), (uint32_t)std::strlen(v1)};
  char buf[BK_EXPORT_MAX];
  const size_t n = bk_serialize(&a, values, lengths, buf, sizeof(buf));
  check(n > 0, "sample serializes");
  d.text.assign(buf, n);
  const bk_status_t parsed = bk_parse(d.text.data(), d.text.size(), &d.archive, nullptr, 0);
  checkEq(parsed, BK_OK, "sample parses");
  return d;
}

void test_names() {
  check(bk_name_ok("cfg", 3), "short lowercase name");
  check(bk_name_ok("page.index-1_2", 14), "dots, dashes and underscores");
  check(bk_name_ok("ABC", 3), "uppercase allowed (wst / wad names are lowercase, storage is not)");
  check(!bk_name_ok("", 0), "empty refused");
  check(!bk_name_ok("has space", 9), "space refused");
  check(!bk_name_ok("slash/name", 10), "slash refused");
  check(!bk_name_ok("back\\slash", 10), "backslash refused");
  check(!bk_name_ok("star*name", 9), "star refused (storage refuses it)");
  check(!bk_name_ok("../escape", 9), "dot-dot refused");
  check(!bk_name_ok(".hidden", 7), "leading dot refused");
  // 与 storage_core 完全一致：这些在存储里是合法名字，备份就必须认得。
  check(bk_name_ok("colon:name", 10), "colon allowed, storage allows it");
  check(bk_name_ok("kbi0@conflict-tpm8f0", 20), "the sync archive name is a real name");
  check(bk_name_ok("a=b+c", 5), "punctuation storage accepts");
  char longName[BK_NAME_MAX + 2];
  std::memset(longName, 'a', sizeof(longName));
  longName[sizeof(longName) - 1] = '\0';
  check(!bk_name_ok(longName, BK_NAME_MAX + 1), "past the cap refused");
  check(bk_name_ok(longName, BK_NAME_MAX), "exactly at the cap allowed");
}

void test_hash() {
  // 与 workspace_core 同一个 FNV-1a：空串的偏移基值必须还能对上。
  checkEq((long)bk_hash("", 0), 2166136261l, "empty hash is the FNV basis");
  checkEq((long)bk_hash("a", 1), 0xE40C292Cu, "hash of a");
  check(bk_hash("abc", 3) != bk_hash("abd", 3), "one byte changes the hash");
  checkEq((long)bk_hash(nullptr, 5), 2166136261l, "null data is the basis, not a crash");
}

void test_entries_and_serialize() {
  bk_archive_t a;
  bk_init(&a);
  a.created = 1234;
  std::snprintf(a.board, sizeof(a.board), "%s", "esp32");
  const char* v = "hello";
  bk_status_t st = BK_OK;
  check(bk_entry_add(&a, "one", 3, 5, bk_hash(v, 5), 0, &st), "add one");
  checkEq(st, BK_OK, "add reports ok");
  checkEq(a.count, 1, "count after one add");
  checkEq(a.total_bytes, 5, "total bytes after one add");
  check(!bk_entry_add(&a, "one", 3, 5, bk_hash(v, 5), 0, &st), "duplicate name refused");
  checkEq(st, BK_ERR_STATE, "duplicate reports state");
  check(!bk_entry_add(&a, "bad name", 8, 1, 0, 0, &st), "bad name refused");
  checkEq(st, BK_ERR_NAME, "bad name reports name");
  check(!bk_entry_add(&a, "huge", 4, BK_VALUE_MAX + 1, 0, 0, &st), "too big refused");
  checkEq(st, BK_ERR_VALUE, "too big reports value");

  const char* values[1] = {v};
  const uint32_t lengths[1] = {5};
  char out[256];
  const size_t n = bk_serialize(&a, values, lengths, out, sizeof(out));
  check(n > 0, "serialize fits");
  check(std::strstr(out, "iflytek-backup/1") != nullptr, "magic on the first line");
  check(std::strstr(out, "B|one|5|") != nullptr, "entry line shape");
  check(std::strstr(out, "hello") != nullptr, "value bytes present");

  char tiny[16];
  checkEq((long)bk_serialize(&a, values, lengths, tiny, sizeof(tiny)), 0, "tiny buffer writes nothing");
  checkStr(tiny, "", "tiny buffer is left empty");
  checkEq((long)bk_serialize(nullptr, values, lengths, out, sizeof(out)), 0, "null archive refused");

  // 64 条上限：满了以后不许悄悄丢掉，也不许崩。
  bk_archive_t full;
  bk_init(&full);
  char name[16];
  int added = 0;
  for (int i = 0; i < BK_MAX_ENTRIES + 5; ++i) {
    std::snprintf(name, sizeof(name), "n%d", i);
    if (bk_entry_add(&full, name, std::strlen(name), 0, 0, 0, &st)) ++added;
  }
  checkEq(added, BK_MAX_ENTRIES, "table stops at the cap");
}

void test_round_trip() {
  Doc d = sample();
  checkEq(d.archive.count, 2, "two entries back");
  checkStr(d.archive.board, "esp32-s3", "board survives");
  checkEq((long)d.archive.created, 1796555000l, "created survives");
  const char* bytes = nullptr;
  size_t len = 0;
  check(bk_value(&d.archive, d.text.data(), d.text.size(), 0, &bytes, &len), "value 0 readable");
  checkEq((long)len, (long)std::strlen("{\"ok\":true}"), "value 0 length");
  check(std::memcmp(bytes, "{\"ok\":true}", len) == 0, "value 0 bytes");
  check(bk_value(&d.archive, d.text.data(), d.text.size(), 1, &bytes, &len), "value 1 readable");
  check(len == std::strlen("line one\nline two\ttabbed") &&
            std::memcmp(bytes, "line one\nline two\ttabbed", len) == 0,
        "value 1 keeps its newlines and tabs");
  check(!bk_value(&d.archive, d.text.data(), d.text.size(), 2, &bytes, &len), "index past the end refused");
  check(!bk_value(nullptr, d.text.data(), d.text.size(), 0, &bytes, &len), "null archive refused");
}

void test_refusals() {
  char why[BK_WHY_MAX];
  bk_archive_t a;
  char buf[512];

  bk_init(&a);
  checkEq(bk_parse(nullptr, 0, &a, why, sizeof(why)), BK_ERR_FORMAT, "null text refused");
  check(why[0] != '\0', "null text explains itself");
  checkEq(bk_parse("", 0, &a, why, sizeof(why)), BK_ERR_FORMAT, "empty refused");
  checkEq(bk_parse("not a backup", 12, &a, why, sizeof(why)), BK_ERR_FORMAT, "wrong magic refused");
  check(std::strstr(why, "备份") != nullptr, "wrong magic says something in Chinese");

  // 头里没有条目数
  std::snprintf(buf, sizeof(buf), "%s\ncreated 1\nboard x\n", BK_MAGIC);
  checkEq(bk_parse(buf, std::strlen(buf), &a, why, sizeof(why)), BK_ERR_FORMAT, "missing entries refused");

  // 声明两条、只给一条
  Doc d = sample();
  const std::string cut = d.text.substr(0, d.text.size() - 2);
  checkEq(bk_parse(cut.data(), cut.size(), &a, why, sizeof(why)), BK_ERR_FORMAT, "truncated value refused");
  checkEq(a.count, 0, "a refused parse clears the archive");

  // 改一个字节 -> 哈希对不上
  std::string altered = d.text;
  const size_t at = altered.find("{\"ok\":true}");
  altered[at + 2] = 'X';
  checkEq(bk_parse(altered.data(), altered.size(), &a, why, sizeof(why)), BK_ERR_HASH, "tampered byte refused");
  check(std::strstr(why, "校验") != nullptr, "hash refusal names the checksum");

  // 条目声明比实际长一个字节
  std::string liar = d.text;
  const size_t line = liar.find("B|cfg|11|");
  check(line != std::string::npos, "cfg line found");
  liar.replace(line, 9, "B|cfg|12|");
  const bk_status_t st = bk_parse(liar.data(), liar.size(), &a, why, sizeof(why));
  check(st != BK_OK, "wrong length refused");

  // 头里的总数与实际不符
  std::string total = d.text;
  const size_t bytesAt = total.find("bytes ");
  check(bytesAt != std::string::npos, "byte total found");
  total.replace(bytesAt, 8, "bytes 999");
  checkEq(bk_parse(total.data(), total.size(), &a, why, sizeof(why)), BK_ERR_ENTRIES,
          "byte total mismatch refused");

  // 名字不合法
  std::string badName = d.text;
  badName.replace(badName.find("B|cfg|"), 6, "B|cf g|");
  check(bk_parse(badName.data(), badName.size(), &a, why, sizeof(why)) != BK_OK, "bad name in the archive refused");
}

void test_decide_and_plan() {
  checkEq(bk_decide(false, 0, 1234), BK_ADD, "missing locally means add");
  checkEq(bk_decide(true, 1234, 1234), BK_SKIP, "same hash means skip");
  checkEq(bk_decide(true, 1234, 4321), BK_OVERWRITE, "different hash means overwrite");
  checkEq(bk_decide(true, 0, 4321), BK_OVERWRITE, "a zero local hash still means overwrite");

  bk_plan_t p;
  bk_plan_begin(&p);
  checkEq(p.add + p.overwrite + p.skip + p.refused, 0, "fresh plan is zero");
  bk_plan_note(&p, BK_ADD);
  bk_plan_note(&p, BK_ADD);
  bk_plan_note(&p, BK_SKIP);
  bk_plan_note(&p, BK_OVERWRITE);
  checkEq(p.add, 2, "add counted");
  checkEq(p.skip, 1, "skip counted");
  checkEq(p.overwrite, 1, "overwrite counted");
  checkEq(p.refused, 0, "nothing refused");
  bk_plan_note(nullptr, BK_ADD);  // must not crash
}

void test_status_texts() {
  checkStr(bk_status_name(BK_OK), "ok", "status name ok");
  checkStr(bk_status_name(BK_ERR_HASH), "hash", "status name hash");
  checkStr(bk_status_name((bk_status_t)99), "?", "unknown status name");
  checkStr(bk_status_text(BK_ERR_HASH), "某一条的校验对不上（内容被改过或没写完）", "hash sentence");
  check(bk_status_text((bk_status_t)99) != nullptr, "unknown status still has text");
  checkStr(bk_action_name(BK_ADD), "add", "action name add");
  checkStr(bk_action_name(BK_OVERWRITE), "overwrite", "action name overwrite");
  checkStr(bk_action_name((bk_action_t)9), "?", "unknown action name");
}

}  // namespace

int main() {
  test_names();
  test_hash();
  test_entries_and_serialize();
  test_round_trip();
  test_refusals();
  test_decide_and_plan();
  test_status_texts();
  if (failures == 0) {
    std::printf("PASS backup_core (%d checks)\n", checks);
    return 0;
  }
  std::printf("FAIL backup_core (%d of %d checks failed)\n", failures, checks);
  return 1;
}
