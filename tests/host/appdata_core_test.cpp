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
  for (int i = 0; i <= 6; ++i) {
    const char* text = appdata_status_text(static_cast<appdata_status_t>(i));
    check(std::strchr(text, '"') == nullptr, "status text has no quote");
    check(std::strchr(text, '\\') == nullptr, "status text has no backslash");
  }
}

int main() {
  test_keys();
  test_tokens();
  test_quota();
  test_text();
  if (g_failures == 0) {
    std::printf("PASS appdata_core (%d checks)\n", g_checks);
    return 0;
  }
  std::printf("FAIL appdata_core (%d checks, %d failed)\n", g_checks, g_failures);
  return 1;
}
