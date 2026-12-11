// Host-side checks for the app data rules. The point of testing this without a
// board is the same as the other cores: a quota that is off by one byte is
// invisible until an app loses a save in the field.
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
#include "appdata_core.h"
}

static int g_failures = 0;
static int g_checks = 0;

static void check(bool cond, const char* what) {
  ++g_checks;
  if (!cond) {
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

static bool keyOk(const std::string& k) { return appdata_key_ok(k.data(), k.size()); }
static bool tokenOk(const std::string& t) { return appdata_token_ok(t.data(), t.size()); }

static void test_keys() {
  check(keyOk("score"), "plain key");
  check(keyOk("a"), "one byte");
  check(keyOk("high_score.v2-x"), "underscore, dot and dash");
  check(keyOk("0abc"), "digit first");
  check(keyOk(std::string(APPDATA_KEY_MAX, 'k')), "exactly at the cap");

  check(!keyOk(""), "empty refused");
  check(!keyOk("Score"), "uppercase refused");
  check(!keyOk("_score"), "leading underscore refused");
  check(!keyOk(".score"), "leading dot refused (it would read as a dotfile)");
  check(!keyOk("-score"), "leading dash refused");
  check(!keyOk("a/b"), "slash refused: a key is not a path");
  check(!keyOk("a b"), "space refused");
  check(!keyOk("a%2Fb"), "percent refused");
  check(!keyOk(std::string(APPDATA_KEY_MAX + 1, 'k')), "one byte past the cap refused");
  check(!appdata_key_ok(NULL, 4), "null key refused");
  check(!appdata_key_ok("abcd", 0), "zero length refused");
}

static void test_tokens() {
  check(tokenOk("0123456789abcdef"), "lowercase hex accepted");
  check(!tokenOk("0123456789ABCDEF"), "uppercase hex refused");
  check(!tokenOk("0123456789abcde"), "15 bytes refused");
  check(!tokenOk("0123456789abcdef0"), "17 bytes refused");
  check(!tokenOk("0123456789abcdeg"), "non-hex refused");
  check(!appdata_token_ok(NULL, APPDATA_TOKEN_LEN), "null token refused");
}

static void test_quota() {
  // Value size is per key.
  checkEq(appdata_check_write(APPDATA_VALUE_MAX, 0, 0, false), APPDATA_OK,
          "a value exactly at the cap fits");
  checkEq(appdata_check_write(APPDATA_VALUE_MAX + 1, 0, 0, false), APPDATA_ERR_VALUE,
          "a value past the cap does not");

  // Key count only applies to a NEW key: replacing at the cap must still work,
  // otherwise a full app can never update the key it already has.
  checkEq(appdata_check_write(10, 0, APPDATA_KEYS_MAX, false), APPDATA_ERR_KEYS,
          "a new key at the count cap is refused");
  checkEq(appdata_check_write(10, 0, APPDATA_KEYS_MAX, true), APPDATA_OK,
          "replacing at the count cap is allowed");
  checkEq(appdata_check_write(10, 0, APPDATA_KEYS_MAX - 1, false), APPDATA_OK,
          "one below the count cap is allowed");

  // Byte quota: used + new must fit, and the boundary is inclusive on the fit.
  // One value can never fill the app budget (8 KB per key against 32 KB total),
  // so the boundary cases use a value at the per-key cap plus what is left.
  checkEq(appdata_check_write(APPDATA_VALUE_MAX, APPDATA_APP_BYTES - APPDATA_VALUE_MAX, 3, false),
          APPDATA_OK, "exactly filling the budget fits");
  checkEq(appdata_check_write(APPDATA_VALUE_MAX, APPDATA_APP_BYTES - APPDATA_VALUE_MAX + 1, 3, false),
          APPDATA_ERR_QUOTA, "one byte over the budget is refused");
  checkEq(appdata_check_write(1, APPDATA_APP_BYTES, 1, false), APPDATA_ERR_QUOTA,
          "a full app refuses even one byte");
  // The caller subtracts the old value before replacing; a used total already at
  // the ceiling must not wrap around into "plenty of room".
  checkEq(appdata_check_write(1, 0xFFFFFFFFu, 1, true), APPDATA_ERR_QUOTA,
          "a saturated total is refused, not wrapped");
}

static void test_revisions() {
  check(appdata_rev_ok("0", 1), "zero is a revision");
  check(appdata_rev_ok("7", 1), "one digit");
  check(appdata_rev_ok("4294967295", 10), "the largest uint32 is a revision");
  check(!appdata_rev_ok("", 0), "empty refused");
  check(!appdata_rev_ok("-1", 2), "negative refused");
  check(!appdata_rev_ok("+1", 2), "plus sign refused");
  check(!appdata_rev_ok(" 7", 2), "leading space refused");
  check(!appdata_rev_ok("1.0", 3), "decimal point refused");
  check(!appdata_rev_ok("0000000001", 11), "11 digits refused");
  check(!appdata_rev_ok(NULL, 3), "null refused");

  uint32_t rev = 99;
  check(appdata_rev_parse("0", 1, &rev) && rev == 0, "parse zero");
  check(appdata_rev_parse("4294967295", 10, &rev) && rev == 4294967295u, "parse the ceiling");
  // The ceiling plus one is the case that would wrap into a low revision and
  // then match a revision somebody else really has.
  rev = 42;
  check(!appdata_rev_parse("4294967296", 10, &rev) && rev == 42,
        "one past the ceiling is refused and leaves the out value alone");
  check(!appdata_rev_parse("9999999999", 10, &rev), "ten digits past the ceiling are refused");
  check(!appdata_rev_parse("12a", 3, &rev), "non-digit refused");
  check(!appdata_rev_parse(NULL, 0, &rev), "null refused");

  char text[16];
  checkEq(static_cast<long>(appdata_rev_text(0, text, sizeof(text))), 1, "rev 0 is one byte");
  check(std::strcmp(text, "0") == 0, "rev 0 text");
  checkEq(static_cast<long>(appdata_rev_text(1234, text, sizeof(text))), 4, "four digits");
  check(std::strcmp(text, "1234") == 0, "rev 1234 text");
  appdata_rev_text(4294967295u, text, sizeof(text));
  check(std::strcmp(text, "4294967295") == 0, "the ceiling as text");
  checkEq(static_cast<long>(appdata_rev_text(7, text, 1)), 0, "no room for the NUL is refused");
  checkEq(static_cast<long>(appdata_rev_text(7, text, 2)), 1, "exactly room for digit and NUL");

  // Round trip: what we write is what we read back.
  bool round = true;
  for (uint32_t v = 0; v < 1000; v += 37) {
    char buf[16];
    appdata_rev_text(v, buf, sizeof(buf));
    uint32_t back = 0;
    if (!appdata_rev_parse(buf, std::strlen(buf), &back) || back != v) round = false;
  }
  check(round, "every revision text parses back to itself");
}

namespace {

struct Collected {
  int count;
  std::string keys[32];
  std::string values[32];
  int refuse_at;  // 1-based member to refuse, 0 for "never"
};

appdata_status_t collect(void* user, const char* key, size_t key_len, const char* value,
                         size_t value_len) {
  Collected* c = static_cast<Collected*>(user);
  ++c->count;
  if (c->count <= 32) {
    c->keys[c->count - 1].assign(key, key_len);
    c->values[c->count - 1].assign(value, value_len);
  }
  if (c->refuse_at != 0 && c->count >= c->refuse_at) return APPDATA_ERR_QUOTA;
  return APPDATA_OK;
}

struct PairRun {
  appdata_status_t status;
  Collected got;
  size_t pairs;
  std::string why;
};

PairRun walk(const std::string& body, int refuse_at = 0) {
  PairRun run;
  run.pairs = 0;
  run.got.count = 0;
  run.got.refuse_at = refuse_at;
  char scratch[APPDATA_VALUE_MAX];
  char why[APPDATA_STATUS_MAX];
  why[0] = '\0';
  static std::string body_copy;  // the callback sees pointers into `body`
  body_copy = body;
  run.status = appdata_each_pair(body_copy.data(), body_copy.size(), collect, &run.got, scratch,
                                 sizeof(scratch), &run.pairs, why, sizeof(why));
  run.why = why;
  return run;
}

}  // namespace

static void test_pairs() {
  PairRun r = walk("{\"hits\":\"7\",\"level\":\"3\"}");
  checkEq(r.status, APPDATA_OK, "two pairs parse");
  checkEq(static_cast<long>(r.pairs), 2, "two pairs counted");
  checkEq(r.got.count, 2, "callback saw two");
  check(r.got.keys[0] == "hits" && r.got.values[0] == "7", "first pair");
  check(r.got.keys[1] == "level" && r.got.values[1] == "3", "second pair");

  r = walk("{}");
  checkEq(r.status, APPDATA_OK, "an empty object is legal");
  checkEq(static_cast<long>(r.pairs), 0, "and has no pairs");

  // Whitespace is free, and an empty value is a value.
  r = walk("  {\n  \"a\" : \"\" ,\t\"b\":\"x\" }\n");
  checkEq(r.status, APPDATA_OK, "whitespace everywhere");
  checkEq(r.got.count, 2, "two pairs despite whitespace");
  check(r.got.values[0].empty(), "an empty string is a value");

  // Not an object, not flat, not strings: each has its own sentence.
  checkEq(walk("[1,2]").status, APPDATA_ERR_JSON, "an array is not a patch");
  checkEq(walk("").status, APPDATA_ERR_JSON, "an empty body is refused");
  checkEq(walk("{\"a\":}").status, APPDATA_ERR_JSON, "a missing value is refused");
  checkEq(walk("{\"a\":1}").status, APPDATA_ERR_JSON, "a bare number is refused");
  checkEq(walk("{\"a\":{\"b\":\"c\"}}").status, APPDATA_ERR_JSON, "a nested object is refused");
  checkEq(walk("{\"a\":[1]}").status, APPDATA_ERR_JSON, "an array value is refused");
  checkEq(walk("{\"a\":\"1\"} trailing").status, APPDATA_ERR_JSON, "trailing bytes are refused");
  checkEq(walk("{\"a\":\"1\"").status, APPDATA_ERR_JSON, "an unclosed object is refused");
  checkEq(walk("{\"a\" \"1\"}").status, APPDATA_ERR_JSON, "a missing colon is refused");
  checkEq(walk("{\"a\":\"1\" \"b\":\"2\"}").status, APPDATA_ERR_JSON, "a missing comma is refused");
  checkEq(walk("{\"a\\nb\":\"1\"}").status, APPDATA_ERR_JSON, "an escaped key is refused");
  checkEq(walk("{\"a\":\"1}").status, APPDATA_ERR_JSON, "an unterminated string is refused");

  // A parse error names the byte, because "格式不对" without one is a riddle.
  r = walk("{\"a\":1}");
  check(r.why.find("第 6 个字节") != std::string::npos, "the error names the offset");

  // Escapes are decoded into the scratch buffer.
  r = walk(R"json({"q":"he said \"hi\"","n":"a\nb","t":"tab\there"})json");
  checkEq(r.status, APPDATA_OK, "escaped values parse");
  check(r.got.values[0] == "he said \"hi\"", "an escaped quote comes back as a quote");
  check(r.got.values[1] == "a\nb", "an escaped newline comes back as a newline");
  check(r.got.values[2] == "tab\there", "an escaped tab comes back as a tab");

  // \uXXXX becomes UTF-8 without any copy of the body outside the scratch.
  r = walk(R"json({"u":"\u4e2d"})json");
  checkEq(r.status, APPDATA_OK, "a \\u escape parses");
  checkEq(static_cast<long>(r.got.values[0].size()), 3, "中 costs three bytes");
  check(r.got.values[0] == "\xe4\xb8\xad", "and the bytes are U+4E2D in UTF-8");

  // A surrogate pair costs four bytes; half a pair is refused instead of guessed.
  r = walk(R"json({"e":"\ud83d\ude00"})json");
  checkEq(r.status, APPDATA_OK, "a surrogate pair parses");
  checkEq(static_cast<long>(r.got.values[0].size()), 4, "the pair becomes four UTF-8 bytes");
  checkEq(walk(R"json({"e":"\ud83d"})json").status, APPDATA_ERR_JSON, "half a pair is refused");
  checkEq(walk(R"json({"e":"\ude00"})json").status, APPDATA_ERR_JSON, "a lone low half is refused");
  checkEq(walk(R"json({"e":"\q"})json").status, APPDATA_ERR_JSON, "an unknown escape is refused");
  checkEq(walk(R"json({"e":"\u12"})json").status, APPDATA_ERR_JSON, "a short \\u is refused");

  // A refused member stops the walk, so the caller can promise "all or nothing".
  r = walk("{\"a\":\"1\",\"b\":\"2\",\"c\":\"3\"}", 2);
  checkEq(r.status, APPDATA_ERR_QUOTA, "a refused member stops the walk with its own status");
  checkEq(r.got.count, 2, "and the third member is never handed over");
  checkEq(static_cast<long>(r.pairs), 2, "pairs reports what was seen");

  // A value at the per-key cap has to fit the scratch buffer exactly.
  std::string big = "{\"big\":\"";
  big.append(APPDATA_VALUE_MAX, 'x');
  big += "\"}";
  r = walk(big);
  checkEq(r.status, APPDATA_OK, "an 8 KB value parses");
  checkEq(static_cast<long>(r.got.values[0].size()), APPDATA_VALUE_MAX, "and arrives whole");
}

static void test_text() {
  check(std::strcmp(appdata_status_name(APPDATA_OK), "ok") == 0, "ok name");
  check(std::strcmp(appdata_status_name(APPDATA_ERR_QUOTA), "quota") == 0, "quota name");
  check(std::strcmp(appdata_status_name(APPDATA_ERR_TOKEN), "token") == 0, "token name");
  check(std::strcmp(appdata_status_name(static_cast<appdata_status_t>(99)), "unknown") == 0,
        "unknown status has a name");
  check(std::strlen(appdata_status_text(APPDATA_ERR_QUOTA)) > 8, "quota sentence is a sentence");
  check(std::strlen(appdata_status_text(static_cast<appdata_status_t>(99))) > 0,
        "unknown status still has text");
  // A caller prints this into JSON: no quote may sneak in unescaped.
  for (int i = 0; i <= 8; ++i) {
    const char* text = appdata_status_text(static_cast<appdata_status_t>(i));
    check(std::strchr(text, '"') == nullptr, "status text has no quote");
    check(std::strchr(text, '\\') == nullptr, "status text has no backslash");
  }
}

int main() {
  test_keys();
  test_tokens();
  test_quota();
  test_revisions();
  test_pairs();
  test_text();
  if (g_failures == 0) {
    std::printf("PASS appdata_core (%d checks)\n", g_checks);
    return 0;
  }
  std::printf("FAIL appdata_core (%d checks, %d failed)\n", g_checks, g_failures);
  return 1;
}
