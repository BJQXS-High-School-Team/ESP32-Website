// Host test for protocol/auth_core.c — users, roles, tokens, quota, audit.
//
// The hash is pinned against the published FIPS 180-2 vectors rather than
// against a second copy of the same implementation: a test that compares the
// code to itself proves the code compiles.

#include <cstdio>
#include <cstring>
#include <string>

#include "auth_core.h"

static int gChecks = 0;
static int gFailures = 0;

static void check(bool ok, const char* what) {
  ++gChecks;
  if (!ok) {
    ++gFailures;
    std::printf("  FAIL %s\n", what);
  }
}

static void checkStr(const char* got, const char* want, const char* what) {
  ++gChecks;
  if (std::strcmp(got, want) != 0) {
    ++gFailures;
    std::printf("  FAIL %s (got \"%s\", want \"%s\")\n", what, got, want);
  }
}

static void checkInt(long got, long want, const char* what) {
  ++gChecks;
  if (got != want) {
    ++gFailures;
    std::printf("  FAIL %s (got %ld, want %ld)\n", what, got, want);
  }
}

// A fixed salt/entropy source: the core never generates randomness, so a test
// can be exact about the bytes it is handed.
static void raw16(uint8_t* out, uint8_t seed) {
  for (int i = 0; i < 16; ++i) out[i] = (uint8_t)(seed + i);
}

static std::string mkToken(uint8_t seed) {
  uint8_t raw[16];
  char tok[AUTH_TOKEN_HEX + 1];
  raw16(raw, seed);
  auth_token_from_bytes(raw, sizeof(raw), tok);
  return std::string(tok);
}

static void addUser(auth_t* a, const char* name, auth_role_t role, const char* plain,
                    uint32_t now) {
  const char* salt = "0011223344556677";
  checkInt(auth_add_user(a, name, salt, "0000000000000000000000000000000000000000000000000000000000000000",
                         role, now),
           AUTH_OK, "add user");
  checkInt(auth_set_password(a, name, salt, plain, now), AUTH_OK, "set password");
}

// ---------------------------------------------------------------------------

static void test_sha256_vectors() {
  char out[AUTH_HASH_HEX + 1];

  auth_hash("", "", out);
  checkStr(out, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
           "sha256 of empty input");

  // salt || plain is hashed, so this covers the concatenation too.
  auth_hash("ab", "c", out);
  checkStr(out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
           "sha256 of abc via salt+plain");

  auth_hash("", "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", out);
  checkStr(out, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
           "sha256 of the 56-byte FIPS block");

  // A salt changes the digest even for the same password.
  char a[AUTH_HASH_HEX + 1];
  char b[AUTH_HASH_HEX + 1];
  auth_hash("0011223344556677", "hunter2", a);
  auth_hash("7766554433221100", "hunter2", b);
  check(std::strcmp(a, b) != 0, "salt changes the digest");
}

static void test_hash_stretching() {
  char once[AUTH_HASH_HEX + 1];
  char onceAgain[AUTH_HASH_HEX + 1];
  char twice[AUTH_HASH_HEX + 1];
  auth_hash("0011223344556677", "hunter2", once);
  auth_hash_stretched("0011223344556677", "hunter2", 1, onceAgain);
  check(std::strcmp(once, onceAgain) == 0, "one round is the plain hash");
  auth_hash_stretched("0011223344556677", "hunter2", 2, twice);
  check(std::strcmp(once, twice) != 0, "two rounds differ from one");
  char again[AUTH_HASH_HEX + 1];
  auth_hash_stretched("0011223344556677", "hunter2", 2, again);
  check(std::strcmp(twice, again) == 0, "stretching is deterministic");
  char otherSalt[AUTH_HASH_HEX + 1];
  auth_hash_stretched("7766554433221100", "hunter2", 2, otherSalt);
  check(std::strcmp(twice, otherSalt) != 0, "salt still matters after stretching");

  // 老记录（单轮哈希）必须还能登进来，并且能被认出来以便就地升级。
  auth_t a;
  auth_init(&a);
  char legacy[AUTH_HASH_HEX + 1];
  auth_hash("0011223344556677", "oldpass", legacy);
  checkInt(auth_add_user(&a, "old", "0011223344556677", legacy, AUTH_ROLE_ADMIN, 0), AUTH_OK,
           "add a legacy record");
  check(auth_hash_is_legacy(&a, "old", "oldpass") != 0, "a single-round record is legacy");
  check(auth_hash_is_legacy(&a, "old", "wrong") == 0, "wrong password is not legacy");
  check(auth_hash_is_legacy(&a, "missing", "oldpass") == 0, "missing user is not legacy");
  const uint8_t raw[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  char token[AUTH_TOKEN_HEX + 1];
  checkInt(auth_login(&a, "old", "oldpass", raw, sizeof(raw), 10, token), AUTH_OK,
           "a legacy hash still logs in");
  checkInt(auth_set_password(&a, "old", "8899aabbccddeeff", "oldpass", 20), AUTH_OK, "upgrade");
  check(auth_hash_is_legacy(&a, "old", "oldpass") == 0, "upgraded record is not legacy");
  checkInt(auth_login(&a, "old", "oldpass", raw, sizeof(raw), 30, token), AUTH_OK,
           "the same password still works after the upgrade");
}

static void test_token_from_bytes() {
  char tok[AUTH_TOKEN_HEX + 1];
  uint8_t raw[16];
  raw16(raw, 0xA0);
  checkInt(auth_token_from_bytes(raw, sizeof(raw), tok), AUTH_OK, "token from bytes");
  checkInt((long)std::strlen(tok), AUTH_TOKEN_HEX, "token length");
  checkStr(tok, "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf", "token hex");

  checkInt(auth_token_from_bytes(raw, 8, tok), AUTH_ERR_INVALID, "short entropy refused");
  checkInt(auth_token_from_bytes(nullptr, 16, tok), AUTH_ERR_INVALID, "null entropy refused");
}

static void test_users() {
  auth_t a;
  auth_init(&a);
  checkInt(auth_find_user(&a, "admin"), -1, "empty table");
  checkInt(auth_first_admin(&a), -1, "no admin on a fresh device");

  addUser(&a, "admin", AUTH_ROLE_ADMIN, "correct horse", 0);
  addUser(&a, "kid", AUTH_ROLE_USER, "battery", 0);

  checkInt(auth_find_user(&a, "admin"), 0, "admin at index 0");
  checkInt(auth_first_admin(&a), 0, "first admin found");
  checkStr(auth_role_name(auth_role_of(&a, 0)), "admin", "role name admin");
  checkStr(auth_role_name(auth_role_of(&a, 1)), "user", "role name user");
  checkInt(auth_role_of(&a, 9), AUTH_ROLE_NONE, "out of range role");
  checkStr(auth_role_name(AUTH_ROLE_NONE), "none", "role name none");

  // Duplicate names, bad names and non-hex material are refused before a slot is
  // spent: a table with 4 users is 4 tries and no way to recover by retrying.
  checkInt(auth_add_user(&a, "admin", "0011223344556677", a.users[0].hash, AUTH_ROLE_USER, 0),
           AUTH_ERR_INVALID, "duplicate name refused");
  checkInt(auth_add_user(&a, "", "0011223344556677", a.users[0].hash, AUTH_ROLE_USER, 0),
           AUTH_ERR_INVALID, "empty name refused");
  checkInt(auth_add_user(&a, "a/b", "0011223344556677", a.users[0].hash, AUTH_ROLE_USER, 0),
           AUTH_ERR_INVALID, "slash in name refused");
  checkInt(auth_add_user(&a, "x", "nothex", a.users[0].hash, AUTH_ROLE_USER, 0),
           AUTH_ERR_INVALID, "non-hex salt refused");
  checkInt(auth_add_user(&a, "x", "0011223344556677", "short", AUTH_ROLE_USER, 0),
           AUTH_ERR_INVALID, "short hash refused");
  checkInt(auth_add_user(&a, "x", "0011223344556677", a.users[0].hash, AUTH_ROLE_NONE, 0),
           AUTH_ERR_INVALID, "role none refused");

  addUser(&a, "u3", AUTH_ROLE_USER, "p", 0);
  addUser(&a, "u4", AUTH_ROLE_USER, "p", 0);
  checkInt(auth_add_user(&a, "u5", "0011223344556677", a.users[0].hash, AUTH_ROLE_USER, 0),
           AUTH_ERR_FULL, "fifth user refused");

  checkInt(auth_remove_user(&a, "nobody", 0), AUTH_ERR_NO_USER, "remove unknown user");
  checkInt(auth_remove_user(&a, "u4", 0), AUTH_OK, "remove u4");
  checkInt(auth_find_user(&a, "u4"), -1, "removed user is gone");
}

static void test_login_and_check() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "admin", AUTH_ROLE_ADMIN, "correct horse", 1000);

  char tok[AUTH_TOKEN_HEX + 1];
  uint8_t raw[16];
  raw16(raw, 0x10);
  checkInt(auth_login(&a, "admin", "wrong", raw, sizeof(raw), 1000, tok),
           AUTH_ERR_BAD_PASSWORD, "wrong password");
  // An unknown account must look exactly like a wrong password.
  checkInt(auth_login(&a, "ghost", "wrong", raw, sizeof(raw), 1000, tok),
           AUTH_ERR_BAD_PASSWORD, "unknown account looks like bad password");

  checkInt(auth_login(&a, "admin", "correct horse", raw, sizeof(raw), 1000, tok), AUTH_OK,
           "login");
  checkInt((long)std::strlen(tok), AUTH_TOKEN_HEX, "issued token length");

  int user = -1;
  char why[48];
  checkInt(auth_check(&a, tok, 2000, &user, why, sizeof(why)), AUTH_OK, "check token");
  checkInt(user, 0, "token resolves to admin");

  checkInt(auth_check(&a, "deadbeefdeadbeefdeadbeefdeadbeef", 2000, &user, why, sizeof(why)),
           AUTH_ERR_TOKEN, "unknown token");
  checkInt(auth_check(&a, nullptr, 2000, &user, why, sizeof(why)), AUTH_ERR_TOKEN,
           "null token");
  checkInt(auth_check(&a, "short", 2000, &user, why, sizeof(why)), AUTH_ERR_TOKEN,
           "malformed token");

  // Expiry: TTL is 12 h; a request at 12 h - 1 s still works.
  const uint32_t ttl = AUTH_TOKEN_TTL_MS;
  checkInt(auth_check(&a, tok, 1000 + ttl - 1000, &user, why, sizeof(why)), AUTH_OK,
           "token valid just before expiry");
  // And the check slid the expiry, so the same token survives another 12 h from
  // there — that is what keeps a tab left open working.
  checkInt(auth_check(&a, tok, 1000 + ttl + 1000, &user, why, sizeof(why)), AUTH_OK,
           "expiry slides on use");
  // Without a use, it dies.
  char tok2[AUTH_TOKEN_HEX + 1];
  raw16(raw, 0x20);
  checkInt(auth_login(&a, "admin", "correct horse", raw, sizeof(raw), 5000, tok2), AUTH_OK,
           "login again");
  checkInt(auth_check(&a, tok2, 5000 + ttl + 1, &user, why, sizeof(why)),
           AUTH_ERR_TOKEN_EXPIRED, "idle token expires");
  // A second login no longer signs the first one out: the same account may be
  // open in a phone and a laptop at once (2026-12-12 — "每隔一小会儿就要重新
  // 登录" was any second client killing the first session).
  checkInt(auth_check(&a, tok, 5000, &user, why, sizeof(why)), AUTH_OK,
           "second login keeps the first session");
}

static void test_session_table_evicts_oldest() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "admin", AUTH_ROLE_ADMIN, "pw", 0);

  std::string first;
  std::string prev;
  for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
    uint8_t raw[16];
    raw16(raw, (uint8_t)(0x40 + i));
    char issued[AUTH_TOKEN_HEX + 1];
    checkInt(auth_login(&a, "admin", "pw", raw, sizeof(raw), 100 + i, issued), AUTH_OK,
             "login fills the table");
    // The session from the previous round must still be alive. (Do not touch
    // `first` here: auth_check slides last_seen_ms, and the next assertion is
    // exactly about "the session nobody used" being the evicted one.)
    if (!prev.empty()) {
      int who = -1;
      checkInt(auth_check(&a, prev.c_str(), 100 + i, &who, nullptr, 0), AUTH_OK,
               "earlier session survives a later login");
    }
    if (i == 0) first = std::string(issued);
    prev = std::string(issued);
  }

  // One more login than the table holds: the oldest session is evicted, not
  // refused, and the newest one works.
  uint8_t raw[16];
  raw16(raw, 0x60);
  char last[AUTH_TOKEN_HEX + 1];
  checkInt(auth_login(&a, "admin", "pw", raw, sizeof(raw), 200, last), AUTH_OK,
           "full table still logs in");
  int who = -1;
  char why[96];
  checkInt(auth_check(&a, first.c_str(), 200, &who, why, sizeof(why)), AUTH_ERR_TOKEN,
           "oldest session evicted when the table is full");
  checkInt(auth_check(&a, last, 200, &who, why, sizeof(why)), AUTH_OK,
           "newest session works after eviction");
}

static void test_logout_and_sweep() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "admin", AUTH_ROLE_ADMIN, "pw", 0);
  const std::string tok = mkToken(0x30);
  uint8_t raw[16];
  raw16(raw, 0x30);
  char issued[AUTH_TOKEN_HEX + 1];
  checkInt(auth_login(&a, "admin", "pw", raw, sizeof(raw), 0, issued), AUTH_OK, "login");
  checkStr(issued, tok.c_str(), "token derived from entropy");

  checkInt(auth_logout(&a, issued, 10), AUTH_OK, "logout");
  int user = -1;
  checkInt(auth_check(&a, issued, 20, &user, nullptr, 0), AUTH_ERR_TOKEN,
           "token dead after logout");
  checkInt(auth_logout(&a, issued, 30), AUTH_ERR_TOKEN, "logout twice refused");

  // Sweep drops sessions whose expiry has passed, and reports how many.
  char t2[AUTH_TOKEN_HEX + 1];
  raw16(raw, 0x40);
  checkInt(auth_login(&a, "admin", "pw", raw, sizeof(raw), 0, t2), AUTH_OK, "login for sweep");
  checkInt(auth_sweep(&a, AUTH_TOKEN_TTL_MS + 1), 1, "sweep drops the expired session");
  checkInt(auth_sweep(&a, AUTH_TOKEN_TTL_MS + 2), 0, "sweep is idempotent");
  checkInt(auth_check(&a, t2, AUTH_TOKEN_TTL_MS + 3, &user, nullptr, 0), AUTH_ERR_TOKEN,
           "swept token is gone");
}

static void test_lockout() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "admin", AUTH_ROLE_ADMIN, "pw", 0);
  char tok[AUTH_TOKEN_HEX + 1];
  uint8_t raw[16];
  raw16(raw, 0x50);

  for (int i = 0; i < AUTH_MAX_FAILURES - 1; ++i) {
    checkInt(auth_login(&a, "admin", "nope", raw, sizeof(raw), 0, tok), AUTH_ERR_BAD_PASSWORD,
             "bad password below the lockout threshold");
  }
  checkInt(auth_login(&a, "admin", "nope", raw, sizeof(raw), 0, tok), AUTH_ERR_LOCKED,
           "fifth failure locks the account");
  // While locked even the right password is refused: otherwise the lockout only
  // slows down the attacker who is guessing wrong.
  checkInt(auth_login(&a, "admin", "pw", raw, sizeof(raw), 1000, tok), AUTH_ERR_LOCKED,
           "correct password refused while locked");
  checkInt(auth_login(&a, "admin", "pw", raw, sizeof(raw), AUTH_LOCKOUT_MS + 1, tok), AUTH_OK,
           "lockout expires");
  // A good login clears the counter, so the next failure starts from zero again.
  checkInt(auth_login(&a, "admin", "nope", raw, sizeof(raw), AUTH_LOCKOUT_MS + 2, tok),
           AUTH_ERR_BAD_PASSWORD, "failure after a good login is not a lockout");
}

static void test_password_change_invalidates_sessions() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "admin", AUTH_ROLE_ADMIN, "old", 0);
  char tok[AUTH_TOKEN_HEX + 1];
  uint8_t raw[16];
  raw16(raw, 0x60);
  checkInt(auth_login(&a, "admin", "old", raw, sizeof(raw), 0, tok), AUTH_OK, "login");

  checkInt(auth_set_password(&a, "admin", "8899aabbccddeeff", "new", 5), AUTH_OK,
           "change password");
  int user = -1;
  checkInt(auth_check(&a, tok, 6, &user, nullptr, 0), AUTH_ERR_TOKEN,
           "old session dies with the password");
  checkInt(auth_login(&a, "admin", "old", raw, sizeof(raw), 7, tok), AUTH_ERR_BAD_PASSWORD,
           "old password no longer works");
  checkInt(auth_login(&a, "admin", "new", raw, sizeof(raw), 8, tok), AUTH_OK,
           "new password works");

  // Removing the account takes its sessions with it.
  checkInt(auth_remove_user(&a, "admin", 9), AUTH_OK, "remove account");
  checkInt(auth_check(&a, tok, 10, &user, nullptr, 0), AUTH_ERR_TOKEN,
           "token dead after the account is removed");
}

static void test_quota() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "kid", AUTH_ROLE_USER, "pw", 0);
  const int kid = auth_find_user(&a, "kid");
  checkInt(kid, 0, "kid index");

  checkInt(auth_remaining_tokens(&a, kid), AUTH_DEFAULT_TOKEN_QUOTA, "fresh budget");
  checkInt(auth_spend(&a, kid, 1000, 100), AUTH_OK, "spend");
  checkInt(auth_remaining_tokens(&a, kid), AUTH_DEFAULT_TOKEN_QUOTA - 1000, "remaining");

  // A refused spend must not be partially charged.
  checkInt(auth_spend(&a, kid, AUTH_DEFAULT_TOKEN_QUOTA, 100), AUTH_ERR_QUOTA,
           "over budget refused");
  checkInt(auth_remaining_tokens(&a, kid), AUTH_DEFAULT_TOKEN_QUOTA - 1000,
           "refusal spends nothing");

  // Next day the counter resets.
  checkInt(auth_spend(&a, kid, AUTH_DEFAULT_TOKEN_QUOTA, 101), AUTH_OK, "new day resets");
  checkInt(auth_remaining_tokens(&a, kid), 0, "budget exhausted");
  checkInt(auth_spend(&a, kid, 1, 101), AUTH_ERR_QUOTA, "nothing left");

  // day 0 means "no calendar": enforced, never reset.
  auth_t b;
  auth_init(&b);
  addUser(&b, "kid", AUTH_ROLE_USER, "pw", 0);
  checkInt(auth_spend(&b, 0, 100, 0), AUTH_OK, "spend with no calendar");
  checkInt(auth_spend(&b, 0, AUTH_DEFAULT_TOKEN_QUOTA, 0), AUTH_ERR_QUOTA,
           "no-calendar budget still enforced");

  // A zero budget blocks everything rather than meaning "unlimited" — the
  // dangerous reading of a zero in a config file.
  b.users[0].day_tokens_max = 0;
  checkInt(auth_spend(&b, 0, 1, 7), AUTH_ERR_QUOTA, "zero budget means zero");
  checkInt(auth_spend(&b, 9, 1, 7), AUTH_ERR_NO_USER, "unknown user has no budget");
}

static void test_money_budget() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "kid", AUTH_ROLE_USER, "pw", 0);
  const int kid = auth_find_user(&a, "kid");

  checkInt(auth_remaining_cost(&a, kid), AUTH_DEFAULT_COST_MILLI, "fresh money budget");
  checkInt(auth_spend_cost(&a, kid, 200, 100), AUTH_OK, "spend money");
  checkInt(auth_remaining_cost(&a, kid), AUTH_DEFAULT_COST_MILLI - 200, "money remaining");

  // A refused money spend must not be partially charged either.
  checkInt(auth_spend_cost(&a, kid, AUTH_DEFAULT_COST_MILLI, 100), AUTH_ERR_QUOTA,
           "over money budget refused");
  checkInt(auth_remaining_cost(&a, kid), AUTH_DEFAULT_COST_MILLI - 200,
           "refused money spend charges nothing");

  // Crossing midnight resets BOTH counters, not just the one being spent: a user
  // whose token budget was exhausted yesterday must get it back the same moment
  // the money budget rolls over, or one of the two silently disagrees.
  checkInt(auth_spend(&a, kid, AUTH_DEFAULT_TOKEN_QUOTA, 100), AUTH_OK, "tokens spent out");
  checkInt(auth_remaining_tokens(&a, kid), 0, "no tokens left");
  checkInt(auth_spend_cost(&a, kid, 10, 101), AUTH_OK, "new day money");
  checkInt(auth_remaining_tokens(&a, kid), AUTH_DEFAULT_TOKEN_QUOTA,
           "new day restores the token budget too");
  checkInt(auth_remaining_cost(&a, kid), AUTH_DEFAULT_COST_MILLI - 10, "new day money remaining");

  // Zero means "no money budget", and that must be distinct from "zero budget
  // blocks everything" — the token quota above is still the backstop.
  auth_t b;
  auth_init(&b);
  addUser(&b, "kid", AUTH_ROLE_USER, "pw", 0);
  checkInt(auth_set_budget(&b, 0, 1000, 0), AUTH_OK, "set budget");
  checkInt(auth_remaining_cost(&b, 0), 0xFFFFFFFFu, "no money budget reads as unlimited");
  checkInt(auth_spend_cost(&b, 0, 999999, 5), AUTH_OK, "unlimited money still spends");
  checkInt(auth_spend(&b, 0, 1001, 5), AUTH_ERR_QUOTA, "token quota still applies");

  // Saturation rather than wrap: a wrong price table must read as "spent
  // everything", never as "spent nothing".
  b.users[0].day_cost_max_milli = 0;
  b.users[0].day_cost_milli = 0xFFFFFF00u;
  checkInt(auth_spend_cost(&b, 0, 0x200, 5), AUTH_OK, "saturating spend accepted");
  checkInt(b.users[0].day_cost_milli, 0xFFFFFFFFu, "cost saturates, does not wrap");

  checkInt(auth_set_budget(&b, 2, 10, 10), AUTH_ERR_NO_USER, "budget on unknown user");
  checkInt(auth_spend_cost(&a, 9, 1, 100), AUTH_ERR_NO_USER, "spend on unknown user");
  checkInt(auth_remaining_cost(&a, 9), 0, "remaining on unknown user");
}

static void test_concurrency() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "kid", AUTH_ROLE_USER, "pw", 0);
  char tok[AUTH_TOKEN_HEX + 1];
  uint8_t raw[16];
  raw16(raw, 0x70);
  checkInt(auth_login(&a, "kid", "pw", raw, sizeof(raw), 0, tok), AUTH_OK, "login");

  checkInt(auth_acquire_run(&a, 0, tok), AUTH_OK, "first run");
  checkInt(auth_acquire_run(&a, 0, tok), AUTH_ERR_BUSY, "second run refused at the limit");
  auth_release_run(&a, tok);
  checkInt(auth_acquire_run(&a, 0, tok), AUTH_OK, "slot reusable after release");

  auth_release_run(&a, tok);
  auth_release_run(&a, tok);  // a double release must not go negative
  checkInt(auth_acquire_run(&a, 0, tok), AUTH_OK, "double release left one slot");
  checkInt((long)a.users[0].runs, 1, "runs counter tracks the live run");

  // A token that does not exist cannot reserve anything.
  checkInt(auth_acquire_run(&a, 0, "deadbeefdeadbeefdeadbeefdeadbeef"), AUTH_ERR_TOKEN,
           "unknown token cannot reserve");

  // Signing out while a run is in flight returns the slot; otherwise the account
  // would slowly lose the ability to start anything.
  checkInt(auth_logout(&a, tok, 10), AUTH_OK, "logout with a run in flight");
  checkInt((long)a.users[0].runs, 0, "logout returns the concurrency slot");
}

static void test_audit() {
  auth_t a;
  auth_init(&a);
  addUser(&a, "admin", AUTH_ROLE_ADMIN, "pw", 0);

  auth_audit_t out[AUTH_AUDIT_EVENTS];
  size_t n = auth_audit_tail(&a, out, 8);
  // addUser() records both the creation and the password that came with it.
  checkInt((long)n, 2, "adding a user is audited");

  char tok[AUTH_TOKEN_HEX + 1];
  uint8_t raw[16];
  raw16(raw, 0x80);
  checkInt(auth_login(&a, "admin", "pw", raw, sizeof(raw), 10, tok), AUTH_OK, "login");
  checkInt(auth_login(&a, "ghost", "pw", raw, sizeof(raw), 11, tok), AUTH_ERR_BAD_PASSWORD,
           "failed login");
  auth_logout(&a, tok, 12);

  n = auth_audit_tail(&a, out, 8);
  checkInt((long)n, 5, "five audit lines");
  checkStr(auth_event_name((auth_event_t)out[0].event), "user-added", "oldest first");
  checkStr(auth_event_name((auth_event_t)out[1].event), "password-changed", "second line");
  checkStr(auth_event_name((auth_event_t)out[2].event), "login", "third line");
  checkStr(auth_event_name((auth_event_t)out[3].event), "login-failed", "fourth line");
  checkStr(auth_event_name((auth_event_t)out[4].event), "logout", "newest last");
  checkInt(out[3].user, 255, "failed login names no account");

  // The ring keeps the newest AUTH_AUDIT_EVENTS lines and nothing else.
  for (int i = 0; i < 40; ++i) auth_note(&a, AUTH_EVENT_FORBIDDEN, 0, "x", (uint32_t)i);
  n = auth_audit_tail(&a, out, AUTH_AUDIT_EVENTS);
  checkInt((long)n, AUTH_AUDIT_EVENTS, "ring length is bounded");
  checkInt((long)out[n - 1].at_ms, 39, "newest line last");
  checkInt((long)out[0].at_ms, 39 - (AUTH_AUDIT_EVENTS - 1), "oldest line in the window");

  checkStr(auth_event_name(AUTH_EVENT_TOKEN_REVOKED), "token-revoked", "event name");
  checkStr(auth_event_name((auth_event_t)99), "?", "unknown event name");
  checkStr(auth_status_name(AUTH_ERR_QUOTA), "quota", "status name");
  checkStr(auth_status_name((auth_status_t)99), "?", "unknown status name");
  checkInt((long)auth_audit_tail(&a, nullptr, 8), 0, "null output tolerated");
  checkInt((long)auth_audit_tail(&a, out, 0), 0, "zero capacity tolerated");
}

static void test_null_safety() {
  auth_init(nullptr);
  checkInt(auth_find_user(nullptr, "x"), -1, "null table");
  checkInt(auth_first_admin(nullptr), -1, "null table admin");
  checkInt(auth_login(nullptr, "x", "y", nullptr, 0, 0, nullptr), AUTH_ERR_INVALID, "null login");
  checkInt(auth_check(nullptr, "x", 0, nullptr, nullptr, 0), AUTH_ERR_TOKEN, "null check");
  checkInt(auth_logout(nullptr, "x", 0), AUTH_ERR_INVALID, "null logout");
  checkInt((long)auth_sweep(nullptr, 0), 0, "null sweep");
  checkInt(auth_spend(nullptr, 0, 1, 0), AUTH_ERR_NO_USER, "null spend");
  checkInt(auth_acquire_run(nullptr, 0, "x"), AUTH_ERR_NO_USER, "null acquire");
  auth_release_run(nullptr, "x");
  auth_note(nullptr, AUTH_EVENT_LOGIN, 0, "x", 0);
  checkInt((long)auth_remaining_tokens(nullptr, 0), 0, "null remaining");
}

int main() {
  // Unbuffered: a crashed test must still say which check it reached.
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  test_sha256_vectors();
  test_hash_stretching();
  test_token_from_bytes();
  test_users();
  test_login_and_check();
  test_session_table_evicts_oldest();
  test_logout_and_sweep();
  test_lockout();
  test_password_change_invalidates_sessions();
  test_quota();
  test_money_budget();
  test_concurrency();
  test_audit();
  test_null_safety();

  if (gFailures == 0) {
    std::printf("PASS auth_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAIL auth_core (%d of %d checks failed)\n", gFailures, gChecks);
  return 1;
}
