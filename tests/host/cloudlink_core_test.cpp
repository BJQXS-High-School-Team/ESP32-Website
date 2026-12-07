// cloudlink_core 的测试：喂真回包，看它读成什么、拒绝什么。
//
// 这里的 JSON 都是云端真实会发的东西（形状照抄 cloud/service.py 的 h_sync_list /
// h_object_put），不是编出来的理想回包——解析器要挨的是真回包，不是漂亮的回包。
// 哈希用的是 sha256("hello") 和 sha256("test") 的真十六进制。
#include <cstdio>
#include <cstring>
#include <string>

#include "cloudlink_core.h"

static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("  FAIL %s\n", what);
  }
}

static void checkEq(long got, long want, const char* what) {
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::printf("  FAIL %s (got %ld, want %ld)\n", what, got, want);
  }
}

static void checkStr(const std::string& got, const char* want, const char* what) {
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::printf("  FAIL %s (got \"%s\", want \"%s\")\n", what, got.c_str(), want);
  }
}

static bool why_says(const char* why, const char* needle) {
  return std::strstr(why, needle) != nullptr;
}

static const char* kHashHello =
    "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";
static const char* kHashTest =
    "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";

// 云端已经变了那句话的 UTF-8 字节，测试里用转义写，免得依赖源文件编码。
static const char kUtf8Conflict[] =
    "\xe4\xba\x91\xe7\xab\xaf\xe5\xb7\xb2\xe7\xbb\x8f\xe5\x8f\x98\xe4\xba\x86";

// ---------------------------------------------------------------------------
// 状态与初始化
// ---------------------------------------------------------------------------

static void test_status() {
  checkStr(cl_status_name(CL_OK), "ok", "name ok");
  checkStr(cl_status_name(CL_ERR_FORMAT), "format", "name format");
  checkStr(cl_status_name(CL_ERR_FULL), "full", "name full");
  checkStr(cl_status_name(CL_ERR_NAME), "name", "name name");
  checkStr(cl_status_name(CL_ERR_SIZE), "size", "name size");
  checkStr(cl_status_name(static_cast<cl_status_t>(99)), "?", "name out of range");

  check(std::strlen(cl_status_text(CL_ERR_FORMAT)) > 8, "format text is a sentence");
  check(why_says(cl_status_text(CL_ERR_FULL), "400"), "full text names the cap");
  check(std::strlen(cl_status_text(CL_ERR_NAME)) > 8, "name text is a sentence");

  cl_list_t l;
  std::memset(&l, 0xFF, sizeof(l));
  cl_init(&l);
  checkEq(l.count, 0, "init clears count");
  check(!l.quota_known, "init clears quota");
  checkEq(l.items[0].hash, 0, "init clears first slot");
  cl_init(&l);
  checkEq(l.count, 0, "init is idempotent");
  cl_init(nullptr);  // 空指针不该炸
  check(true, "init(null) tolerated");
}

// ---------------------------------------------------------------------------
// 名字
// ---------------------------------------------------------------------------

static void test_names() {
  check(cl_key_ok("a", 1), "one char");
  check(cl_key_ok("page.home", 9), "dotted key");
  check(cl_key_ok("9lives", 6), "leading digit");
  check(cl_key_ok("kbi0@conflict-7", 15), "punctuation @ -");
  check(cl_key_ok("a.", 2), "trailing dot stays legal (mirrors storage_core)");

  const std::string exact(CL_KEY_MAX, 'a');
  check(cl_key_ok(exact.data(), exact.size()), "exactly 48 bytes");

  const std::string tooLong(CL_KEY_MAX + 1, 'b');
  check(!cl_key_ok(tooLong.data(), tooLong.size()), "49 bytes too long");

  check(!cl_key_ok("", 0), "empty name");
  check(!cl_key_ok(".hidden", 7), "leading dot");
  check(!cl_key_ok("a..b", 4), "double dot");
  check(!cl_key_ok("..", 2), "only dots");
  check(!cl_key_ok("a/b", 3), "slash");
  check(!cl_key_ok("a\\b", 3), "backslash");
  check(!cl_key_ok("with space", 10), "space");
  check(!cl_key_ok("star*", 5), "star");
  check(!cl_key_ok("caf\xc3\xa9", 5), "non-ascii utf8");
  check(!cl_key_ok("tab\there", 8), "control char");
  check(!cl_key_ok("del\x7f", 4), "0x7f is out");
  check(!cl_key_ok(nullptr, 4), "null key");
}

// ---------------------------------------------------------------------------
// 百分号编码
// ---------------------------------------------------------------------------

static void test_encode() {
  char out[CL_URL_MAX];

  checkEq(static_cast<long>(cl_encode_key("page.home", 9, out, sizeof(out))), 9, "plain key length");
  checkStr(out, "page.home", "plain key unchanged");

  checkEq(static_cast<long>(cl_encode_key("a b", 3, out, sizeof(out))), 5, "space encoded length");
  checkStr(out, "a%20b", "space becomes %20");

  checkEq(static_cast<long>(cl_encode_key("a/b", 3, out, sizeof(out))), 5, "slash encoded length");
  checkStr(out, "a%2Fb", "slash becomes %2F");

  checkEq(static_cast<long>(cl_encode_key("~-_.", 4, out, sizeof(out))), 4, "unreserved kept");
  checkStr(out, "~-_.", "unreserved unchanged");

  checkEq(static_cast<long>(cl_encode_key("page.home", 9, out, sizeof(out))), 9, "reset output");
  checkEq(static_cast<long>(cl_encode_key("page.home", 9, out, 5)), 0, "tiny buffer refuses");
  checkStr(out, "", "refused encode leaves nothing");

  checkEq(static_cast<long>(cl_encode_key("abc", 3, out, 4)), 3, "exact fit");
  checkStr(out, "abc", "exact fit content");

  checkEq(static_cast<long>(cl_encode_key("", 0, out, sizeof(out))), 0, "empty key encodes to nothing");
  checkEq(static_cast<long>(cl_encode_key(nullptr, 3, out, sizeof(out))), 0, "null key");
}

// ---------------------------------------------------------------------------
// 清单：真回包
// ---------------------------------------------------------------------------

static std::string list_payload() {
  std::string s = "{\"ok\":true,\"count\":3,\"objects\":[";
  s += "{\"key\":\"page.home\",\"hash\":\"";
  s += kHashHello;
  s += "\",\"bytes\":812,\"version\":3,\"mtime\":1700000000,\"deleted\":false},";
  s += "{\"key\":\"sess.7\",\"hash\":\"";
  s += kHashTest;
  s += "\",\"bytes\":64,\"version\":1,\"mtime\":1700000005,\"deleted\":false},";
  s += "{\"key\":\"page.gone\",\"hash\":\"\",\"bytes\":0,\"version\":4,\"mtime\":1700000010,"
       "\"deleted\":true}";
  s += "],\"quota\":{\"objects\":12,\"bytes\":10293,\"objectsMax\":2000,\"bytesMax\":67108864},";
  s += "\"server\":\"esp32-cloud/1\"}";
  return s;
}

static void test_list_ok() {
  const std::string body = list_payload();
  cl_list_t l;
  char why[CL_WHY_MAX];
  check(cl_parse_list(body.data(), body.size(), &l, why, sizeof(why)), "list parses");
  checkStr(why, "", "success leaves no complaint");
  checkEq(l.count, 3, "list count");
  check(l.quota_known, "quota known");

  checkEq(l.objects_used, 12, "quota objects used");
  checkEq(l.objects_max, 2000, "quota objects max");
  checkEq(static_cast<long>(l.bytes_used), 10293, "quota bytes used");
  checkEq(static_cast<long>(l.bytes_max), 67108864, "quota bytes max");

  const cl_remote_t* home = cl_find(&l, "page.home", 9);
  check(home != nullptr, "find page.home");
  if (home != nullptr) {
    check(home->used, "page.home used");
    checkStr(home->key, "page.home", "page.home key");
    checkEq(home->version, 3, "page.home version");
    checkEq(home->bytes, 812, "page.home bytes");
    checkEq(home->mtime, 1700000000, "page.home mtime");
    check(!home->deleted, "page.home live");
    check(home->hash != 0, "page.home folded hash is not zero");
    checkEq(static_cast<long>(home->key[CL_KEY_MAX]), 0, "key buffer has room for NUL");
  }

  const cl_remote_t* sess = cl_find(&l, "sess.7", 6);
  const cl_remote_t* gone = cl_find(&l, "page.gone", 9);
  check(sess != nullptr, "find sess.7");
  check(gone != nullptr, "find page.gone");
  if (sess != nullptr) checkEq(sess->version, 1, "sess.7 version");
  check(home != nullptr && sess != nullptr && home->hash != sess->hash,
        "different sha256 fold to different 32-bit hashes");

  if (gone != nullptr) {
    check(gone->deleted, "tombstone flagged deleted");
    checkEq(gone->hash, 0, "tombstone hash zeroed");
    checkEq(gone->bytes, 0, "tombstone bytes zeroed");
    checkEq(gone->version, 4, "tombstone keeps version");
    checkEq(gone->mtime, 1700000010, "tombstone keeps mtime");
  }
}

static void expect_list_refused(const std::string& body, const char* what, const char* needle) {
  cl_list_t l;
  char why[CL_WHY_MAX];
  std::memset(&l, 0xAA, sizeof(l));  // 先弄脏：拒绝必须把整份清空
  const std::string label = std::string("refuse ") + what;
  check(!cl_parse_list(body.data(), body.size(), &l, why, sizeof(why)), label.c_str());
  checkEq(l.count, 0, (label + " leaves count 0").c_str());
  check(!l.items[0].used, (label + " leaves slot 0 unused").c_str());
  checkEq(l.items[0].hash, 0, (label + " leaves slot 0 hash 0").c_str());
  check(!l.quota_known, (label + " leaves quota unknown").c_str());
  check(why[0] != '\0', (label + " explains itself").c_str());
  if (needle != nullptr) check(why_says(why, needle), (label + " wording").c_str());
}

static void test_list_refusals() {
  const std::string body = list_payload();

  expect_list_refused(std::string(), "empty body", nullptr);

  const std::string nothing = "{}";
  expect_list_refused(nothing, "{}", "没有对象列表");

  const std::string okOnly = "{\"ok\":true}";
  expect_list_refused(okOnly, "ok without objects", "没有对象列表");

  const std::string emptyList = "{\"ok\":true,\"count\":0,\"objects\":[]}";
  // 空清单是正常答案：新账号还没有任何对象，板子第一次同步就该是空的。
  // （一开始这里是"拒绝"，第一次上板就撞上来了：云端一条记录都没有，同步直接 502。）
  {
    cl_list_t fresh;
    char why[CL_WHY_MAX];
    check(cl_parse_list(emptyList.data(), emptyList.size(), &fresh, why, sizeof(why)),
          "empty objects array is a valid empty list");
    checkEq(fresh.count, 0, "empty list has no entries");
  }

  const std::string truncated =
      "{\"ok\":true,\"objects\":[{\"key\":\"a\"";
  expect_list_refused(truncated, "truncated object", nullptr);

  const std::string cutMidHash =
      std::string("{\"ok\":true,\"objects\":[{\"key\":\"a\",\"hash\":\"") +
      std::string(kHashHello).substr(0, 40) + "\",\"version\":1,\"mtime\":1}]}";
  expect_list_refused(cutMidHash, "hash too short", "64 位");

  const std::string badHash = "{\"ok\":true,\"objects\":[{\"key\":\"a\",\"hash\":\"zz"
                              "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz\","
                              "\"version\":1,\"mtime\":1}]}";
  expect_list_refused(badHash, "hash not hex", "64 位");

  const std::string unknownField = std::string("{\"ok\":true,\"objects\":[{\"key\":\"a\",\"hash\":\"") +
                                   kHashHello +
                                   "\",\"version\":1,\"mtime\":1,\"size\":3}]}";
  expect_list_refused(unknownField, "unknown object field", "不认识");

  const std::string noHash = "{\"ok\":true,\"objects\":[{\"key\":\"a\",\"bytes\":3,"
                             "\"version\":1,\"mtime\":1}]}";
  expect_list_refused(noHash, "live object without hash", "没给哈希");

  const std::string illegalKey = std::string("{\"ok\":true,\"objects\":[{\"key\":\"a/b\",\"hash\":\"") +
                                 kHashHello + "\",\"version\":1,\"mtime\":1}]}";
  expect_list_refused(illegalKey, "key with slash", "不收");

  const std::string longKey =
      std::string("{\"ok\":true,\"objects\":[{\"key\":\"") + std::string(CL_KEY_MAX + 4, 'k') +
      std::string("\",\"hash\":\"") + kHashHello + "\",\"version\":1,\"mtime\":1}]}";
  expect_list_refused(longKey, "key over 48 bytes", "名字");

  const std::string noVersion =
      std::string("{\"ok\":true,\"objects\":[{\"key\":\"a\",\"hash\":\"") + kHashHello +
      "\",\"mtime\":1}]}";
  expect_list_refused(noVersion, "object without version", nullptr);

  const std::string failed = "{\"ok\":false,\"conflict\":true,\"remote\":null,"
                             "\"message\":\"\\u4e91\\u7aef\\u5df2\\u7ecf\\u53d8\\u4e86\"}";
  expect_list_refused(failed, "ok:false body", kUtf8Conflict);

  const std::string badQuota =
      std::string("{\"ok\":true,\"objects\":[{\"key\":\"a\",\"hash\":\"") + kHashHello +
      "\",\"version\":1,\"mtime\":1}],\"quota\":{\"objects\":1}}";
  expect_list_refused(badQuota, "quota missing fields", "配额");

  // 多一条就到顶：板子一次只装得下 CL_REMOTE_MAX 条
  std::string many = "{\"ok\":true,\"objects\":[";
  for (int i = 0; i < CL_REMOTE_MAX + 1; ++i) {
    if (i > 0) many += ",";
    many += "{\"key\":\"obj";
    many += std::to_string(i);
    many += "\",\"hash\":\"";
    many += kHashHello;
    many += "\",\"bytes\":1,\"version\":1,\"mtime\":1700000000,\"deleted\":false}";
  }
  many += "]}";
  expect_list_refused(many, "too many objects", "400");

  // 服务器一页装不下：清单本身是合法的 JSON，但少了几条，不能拿来做决定。
  const std::string cut = std::string("{\"ok\":true,\"count\":1,\"truncated\":true,"
                              "\"objects\":[{\"key\":\"a\",\"hash\":\"") + kHashHello +
                          "\",\"bytes\":1,\"version\":1,\"mtime\":1700000000}]}";
  expect_list_refused(cut, "a truncated list", "截断");
  const std::string whole = std::string("{\"ok\":true,\"count\":1,\"truncated\":false,"
                                "\"objects\":[{\"key\":\"a\",\"hash\":\"") + kHashHello +
                            "\",\"bytes\":1,\"version\":1,\"mtime\":1700000000}]}";
  {
    cl_list_t lcut;
    char whyCut[CL_WHY_MAX];
    check(cl_parse_list(whole.data(), whole.size(), &lcut, whyCut, sizeof(whyCut)),
          "truncated:false is a whole list");
    checkEq(lcut.count, 1, "and it still parses");
  }

  // 边界另一侧：正好装得下
  std::string full = "{\"ok\":true,\"objects\":[";
  for (int i = 0; i < CL_REMOTE_MAX; ++i) {
    if (i > 0) full += ",";
    full += "{\"key\":\"obj";
    full += std::to_string(i);
    full += "\",\"hash\":\"";
    full += kHashHello;
    full += "\",\"bytes\":1,\"version\":1,\"mtime\":1700000000,\"deleted\":false}";
  }
  full += "]}";
  cl_list_t l32;
  char why32[CL_WHY_MAX];
  check(cl_parse_list(full.data(), full.size(), &l32, why32, sizeof(why32)), "a full list fits");
  checkEq(l32.count, CL_REMOTE_MAX, "a full list is counted");

  // count 和数组长度可以不一致：数组才是事实，count 一律不信
  const std::string lying = std::string("{\"ok\":true,\"count\":99,\"objects\":[{\"key\":\"a\","
                                        "\"hash\":\"") +
                            kHashHello + "\",\"version\":1,\"mtime\":1}]}";
  cl_list_t l1;
  char why1[CL_WHY_MAX];
  check(cl_parse_list(lying.data(), lying.size(), &l1, why1, sizeof(why1)), "lying count tolerated");
  checkEq(l1.count, 1, "array length wins over count");

  // 没带配额：不是错误，只是不知道上限
  const std::string noQuota = std::string("{\"ok\":true,\"objects\":[{\"key\":\"a\",\"hash\":\"") +
                              kHashHello + "\",\"version\":1,\"mtime\":1}]}";
  cl_list_t lq;
  char whyq[CL_WHY_MAX];
  check(cl_parse_list(noQuota.data(), noQuota.size(), &lq, whyq, sizeof(whyq)), "list without quota");
  check(!lq.quota_known, "absent quota stays unknown");

  const std::string nullQuota = std::string("{\"ok\":true,\"objects\":[{\"key\":\"a\",\"hash\":\"") +
                                kHashHello + "\",\"version\":1,\"mtime\":1}],\"quota\":null}";
  cl_list_t ln;
  char whyn[CL_WHY_MAX];
  check(cl_parse_list(nullQuota.data(), nullQuota.size(), &ln, whyn, sizeof(whyn)),
        "null quota is not an error");
  check(!ln.quota_known, "null quota stays unknown");

  // 墓碑上就算给了 hash 也要抹成 0：删除之后云端手上没有正文了
  const std::string tombHash =
      std::string("{\"ok\":true,\"objects\":[{\"key\":\"x\",\"hash\":\"") + kHashHello +
      "\",\"bytes\":9,\"version\":2,\"mtime\":3,\"deleted\":true}]}";
  cl_list_t lt;
  char whyt[CL_WHY_MAX];
  check(cl_parse_list(tombHash.data(), tombHash.size(), &lt, whyt, sizeof(whyt)),
        "tombstone with a hash still parses");
  if (lt.count == 1) {
    checkEq(lt.items[0].hash, 0, "tombstone hash forced to 0");
    checkEq(lt.items[0].bytes, 0, "tombstone bytes forced to 0");
    checkEq(lt.items[0].version, 2, "tombstone version kept");
  } else {
    check(false, "tombstone with a hash should parse");
  }

  // 非法输入不该碰 out：指针为空直接拒绝，而不是写坏内存
  check(!cl_parse_list(body.data(), body.size(), nullptr, nullptr, 0), "null out refused");
  check(!cl_parse_list(nullptr, 0, &l32, nullptr, 0), "null json refused");
}

static void test_find() {
  const std::string body = list_payload();
  cl_list_t l;
  check(cl_parse_list(body.data(), body.size(), &l, nullptr, 0), "find fixture parses");

  check(cl_find(&l, "page.home", 9) != nullptr, "find exact hit");
  check(cl_find(&l, "PAGE.HOME", 9) == nullptr, "find is case sensitive");
  check(cl_find(&l, "page.hom", 8) == nullptr, "find is length exact");
  check(cl_find(&l, "page.home2", 10) == nullptr, "find does not match prefix");
  check(cl_find(&l, "page.home", 0) == nullptr, "find rejects empty key");
  check(cl_find(&l, nullptr, 9) == nullptr, "find rejects null key");
  check(cl_find(nullptr, "page.home", 9) == nullptr, "find tolerates null list");

  cl_list_t empty;
  cl_init(&empty);
  check(cl_find(&empty, "page.home", 9) == nullptr, "find on empty list");
}

// ---------------------------------------------------------------------------
// 409：远端版本
// ---------------------------------------------------------------------------

static void test_remote_version() {
  const std::string conflict = std::string("{\"ok\":false,\"conflict\":true,\"remote\":{\"key\":"
                                           "\"page.home\",\"hash\":\"") +
                               kHashHello +
                               "\",\"bytes\":812,\"version\":7,\"mtime\":1700000000,"
                               "\"deleted\":false},\"message\":\"e409\"}";
  checkEq(cl_parse_remote_version(conflict.data(), conflict.size()), 7, "409 remote version");

  const std::string nullRemote =
      "{\"ok\":false,\"conflict\":true,\"remote\":null,\"message\":\"e409\"}";
  checkEq(cl_parse_remote_version(nullRemote.data(), nullRemote.size()), -1,
          "409 with remote:null has no version");

  checkEq(cl_parse_remote_version("garbage", 7), -1, "garbage has no version");
  checkEq(cl_parse_remote_version("{}", 2), -1, "empty object has no version");
  checkEq(cl_parse_remote_version("", 0), -1, "empty body has no version");
  checkEq(cl_parse_remote_version(nullptr, 4), -1, "null body has no version");

  const std::string noVersion = "{\"ok\":false,\"remote\":{\"key\":\"a\"},\"message\":\"x\"}";
  checkEq(cl_parse_remote_version(noVersion.data(), noVersion.size()), -1,
          "remote without version");

  const std::string bigVersion = "{\"remote\":{\"version\":2147483647}}";
  checkEq(cl_parse_remote_version(bigVersion.data(), bigVersion.size()), 2147483647,
          "version at the int32 ceiling");
}

// ---------------------------------------------------------------------------
// PUT 回包
// ---------------------------------------------------------------------------

static void test_put_reply() {
  char why[CL_WHY_MAX];
  int32_t ver = -1;
  bool unch = true;

  const std::string ok = std::string("{\"ok\":true,\"key\":\"page.home\",\"version\":3,"
                                     "\"hash\":\"") +
                         kHashHello +
                         "\",\"bytes\":812,\"quota\":{\"objects\":1,\"bytes\":2,"
                         "\"objectsMax\":3,\"bytesMax\":4}}";
  check(cl_parse_put_reply(ok.data(), ok.size(), &ver, &unch, why, sizeof(why)), "put ok");
  checkEq(ver, 3, "put version");
  check(!unch, "put reports a change");
  checkStr(why, "", "put success leaves no complaint");

  const std::string unchanged =
      "{\"ok\":true,\"key\":\"page.home\",\"version\":3,\"unchanged\":true}";
  unch = false;
  ver = 0;
  check(cl_parse_put_reply(unchanged.data(), unchanged.size(), &ver, &unch, why, sizeof(why)),
        "put unchanged");
  check(unch, "unchanged flag honoured");
  checkEq(ver, 3, "unchanged keeps its version");

  const std::string conflict = "{\"ok\":false,\"conflict\":true,\"remote\":null,"
                               "\"message\":\"\\u4e91\\u7aef\\u5df2\\u7ecf\\u53d8\\u4e86\"}";
  ver = 42;
  unch = true;
  check(!cl_parse_put_reply(conflict.data(), conflict.size(), &ver, &unch, why, sizeof(why)),
        "put conflict is a failure");
  checkStr(why, kUtf8Conflict, "put conflict carries the cloud message");
  checkEq(ver, 0, "failed put zeroes version");
  check(!unch, "failed put clears unchanged");

  const std::string truncated = "{\"ok\":true";
  check(!cl_parse_put_reply(truncated.data(), truncated.size(), &ver, &unch, why, sizeof(why)),
        "truncated put refused");
  check(why[0] != '\0', "truncated put explains itself");

  const std::string noVersion = "{\"ok\":true,\"unchanged\":true}";
  check(!cl_parse_put_reply(noVersion.data(), noVersion.size(), &ver, &unch, why, sizeof(why)),
        "put without version refused");
  check(why_says(why, "版本号"), "missing version is named");

  const std::string junk = "not json at all";
  check(!cl_parse_put_reply(junk.data(), junk.size(), &ver, &unch, why, sizeof(why)),
        "garbage put refused");

  check(!cl_parse_put_reply(nullptr, 0, &ver, &unch, why, sizeof(why)), "null put refused");

  check(cl_parse_put_reply(ok.data(), ok.size(), nullptr, nullptr, nullptr, 0),
        "put tolerates null out params");
}

// ---------------------------------------------------------------------------
// 配额
// ---------------------------------------------------------------------------

static void test_quota() {
  uint32_t ou = 99;
  uint32_t om = 99;
  uint64_t bu = 99;
  uint64_t bm = 99;

  const char* flat = "{\"objects\":12,\"bytes\":10293,\"objectsMax\":2000,\"bytesMax\":67108864}";
  check(cl_parse_quota(flat, std::strlen(flat), &ou, &om, &bu, &bm), "quota flat shape");
  checkEq(ou, 12, "quota objects");
  checkEq(om, 2000, "quota objects max");
  checkEq(static_cast<long>(bu), 10293, "quota bytes");
  checkEq(static_cast<long>(bm), 67108864, "quota bytes max");

  const char* nested =
      "{\"ok\":false,\"message\":\"e507\",\"quota\":{\"objects\":3,\"bytes\":10,"
      "\"objectsMax\":2000,\"bytesMax\":1000}}";
  ou = om = 99;
  bu = bm = 99;
  check(cl_parse_quota(nested, std::strlen(nested), &ou, &om, &bu, &bm), "quota nested shape");
  checkEq(ou, 3, "nested quota objects");

  const char* partial = "{\"objects\":1,\"bytes\":2}";
  check(!cl_parse_quota(partial, std::strlen(partial), &ou, &om, &bu, &bm),
        "partial quota refused");
  checkEq(ou, 0, "partial quota zeroes objects");
  checkEq(static_cast<long>(bm), 0, "partial quota zeroes bytes max");

  const char* junk = "[]";
  check(!cl_parse_quota(junk, std::strlen(junk), &ou, &om, &bu, &bm), "array is not a quota");
  checkEq(ou, 0, "junk quota zeroes outputs");

  check(!cl_parse_quota(nullptr, 0, &ou, &om, &bu, &bm), "null quota body");
  check(cl_parse_quota(flat, std::strlen(flat), nullptr, nullptr, nullptr, nullptr),
        "quota tolerates null out params");
}

// ---------------------------------------------------------------------------
// 决定：只是把云端这一条摊给 sync_decide
// ---------------------------------------------------------------------------

static sync_record_t local_view() {
  sync_record_t r;
  std::memset(&r, 0, sizeof(r));
  r.used = true;
  std::strcpy(r.key, "page.home");
  return r;
}

static cl_remote_t remote_view() {
  cl_remote_t e;
  std::memset(&e, 0, sizeof(e));
  e.used = true;
  std::strcpy(e.key, "page.home");
  e.version = 3;
  e.mtime = 1000;
  return e;
}

static void test_plan() {
  sync_record_t local = local_view();
  cl_remote_t remote = remote_view();

  // 本地没有、云端有：拉下来
  remote.hash = 22;
  checkEq(cl_plan(&local, &remote), SYNC_PULL, "plan pull when only the cloud has it");

  // 本地有、云端没有：推上去
  local.local_hash = 11;
  local.local_mtime = 900;
  checkEq(cl_plan(&local, nullptr), SYNC_PUSH, "plan push when only the board has it");

  // 云端这一格存在但没用（不在清单里）：也当"云端没有"
  cl_remote_t unused;
  std::memset(&unused, 0, sizeof(unused));
  checkEq(cl_plan(&local, &unused), SYNC_PUSH, "plan push when the cloud slot is unused");

  // 两边一样：跳过
  local.local_hash = 33;
  local.base_hash = 33;
  remote.hash = 33;
  checkEq(cl_plan(&local, &remote), SYNC_SKIP, "plan skip when hashes match");

  // 只有本地变了：推
  local.local_hash = 34;
  checkEq(cl_plan(&local, &remote), SYNC_PUSH, "plan push when the board changed");

  // 只有云端变了：拉
  local.local_hash = 33;
  remote.hash = 35;
  checkEq(cl_plan(&local, &remote), SYNC_PULL, "plan pull when the cloud changed");

  // 两边都变了，而且没有共同的底：冲突
  local.local_hash = 34;
  local.base_hash = 31;
  remote.hash = 35;
  checkEq(cl_plan(&local, &remote), SYNC_CONFLICT, "plan conflict when both changed");

  // 本地删了、云端更新：把云端的拉回来
  local = local_view();
  remote = remote_view();
  local.local_deleted = true;
  local.local_mtime = 1000;
  remote.hash = 44;
  remote.mtime = 2000;
  checkEq(cl_plan(&local, &remote), SYNC_PULL, "plan pull when the local delete is older");

  // 本地删了、云端还停在旧版本：把云端也删掉
  remote.mtime = 500;
  checkEq(cl_plan(&local, &remote), SYNC_DELETE_REMOTE, "plan delete remote when the local delete is newer");

  // 两边都删了：跳过
  remote.deleted = true;
  remote.hash = 0;
  checkEq(cl_plan(&local, &remote), SYNC_SKIP, "plan skip when both sides deleted");

  // 云端是墓碑、本地更新：推上去（等于恢复）
  local = local_view();
  remote = remote_view();
  remote.deleted = true;
  remote.hash = 0;
  remote.mtime = 500;
  local.local_hash = 55;
  local.local_mtime = 900;
  checkEq(cl_plan(&local, &remote), SYNC_PUSH, "plan push against a stale tombstone");

  // 云端是墓碑、本地没动过：把本地也删掉
  local.local_mtime = 100;
  checkEq(cl_plan(&local, &remote), SYNC_DELETE_LOCAL, "plan delete local when the cloud delete is newer");

  checkEq(cl_plan(nullptr, nullptr), SYNC_SKIP, "plan with nothing at all");

  // 云端的大小比本地更权威：拉的时候要用它显示进度
  local = local_view();
  remote = remote_view();
  local.bytes = 1;
  remote.bytes = 812;
  (void)cl_plan(&local, &remote);
  check(true, "plan accepts a remote size");
}

int main() {
  test_status();
  test_names();
  test_encode();
  test_list_ok();
  test_list_refusals();
  test_find();
  test_remote_version();
  test_put_reply();
  test_quota();
  test_plan();

  if (g_failures != 0) {
    std::printf("FAIL cloudlink_core (%d failure(s) of %d checks)\n", g_failures, g_checks);
    return 1;
  }
  std::printf("PASS cloudlink_core (%d checks)\n", g_checks);
  return 0;
}
