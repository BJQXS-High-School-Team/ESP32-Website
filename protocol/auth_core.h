#pragma once

// Users, roles, tokens and quotas — the policy half.
//
// Everything here is pure C with no Arduino and no IDF, for the same reason the
// scheduler and the storage engine are: the rules above the wire are the part
// that needs to be proven case by case, and a rule that can only be checked by
// flashing a board is a rule that never gets checked.
//
// What this file deliberately does NOT do:
//   * it never sees an API key. Keys live in AiKey/AiProvider and this layer has
//     no reason to know they exist, which is the structural reason a key cannot
//     appear in a login response.
//   * it never touches flash. The adapter loads and saves the user table; the
//     core is given it.
//   * it never hashes on a timer or in an interrupt. Password hashing is called
//     once per login.

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUTH_MAX_USERS 4
#define AUTH_NAME_MAX 24
#define AUTH_SALT_HEX 16      // 8 random bytes, hex
#define AUTH_HASH_HEX 64      // SHA-256, hex

// 单轮 salted SHA-256 在 2009 年是够的，在 2026 年不是：一块板子被人拿走，
// flash 里那 16 个用户记录就是 16 个可以直接跑字典的哈希。拉伸（PBKDF2 的
// 简化形态：digest = H(salt || digest)，重复 N 次）把离线猜测的成本乘上 N，
// 而登录只发生一次，人感觉不到。N 是在板上量过之后定的（见 docs/SECURITY-AUDIT.md）。
#define AUTH_HASH_ROUNDS 4096
#define AUTH_TOKEN_HEX 32     // 16 random bytes, hex
// 一个账号同时可以有几条会话。以前是 6 且登录会顶掉自己账号的旧会话，结果是
// "换个浏览器标签 / 换块手机再登一次，前一个立刻掉线"——板子同时有 AP 地址和
// www.iflytek.com 两个来源时，这看起来就像"每隔一小会儿就要重新登录"。
// 12 条 x ~48 B 的 RAM 换掉这个坑；满了以后按最后使用时间淘汰最旧的一条。
#define AUTH_MAX_SESSIONS 12
#define AUTH_AUDIT_EVENTS 24
#define AUTH_AUDIT_TEXT 48

// Token lifetime. Sliding: every accepted request pushes the expiry out, so a
// tab left open keeps working and a stolen token dies 12 h after its last use.
#define AUTH_TOKEN_TTL_MS (12u * 3600u * 1000u)

// Five bad passwords in a row locks the account for the lockout window. The
// counter is per user and survives a wrong-then-right sequence only until a
// successful login clears it.
#define AUTH_MAX_FAILURES 5
#define AUTH_LOCKOUT_MS (60u * 1000u)

// Default daily budget per user, in provider tokens. The adapter overrides it
// from config; the number here is what a fresh user gets.
#define AUTH_DEFAULT_TOKEN_QUOTA 40000u
// Thousandths of a yuan per day (500 = ¥0.50). 0 disables the money budget
// entirely; the token quota above still applies. Non-zero by default so a fresh
// install cannot quietly run up a bill — half a yuan is a few dozen agent steps.
#define AUTH_DEFAULT_COST_MILLI 500u
#define AUTH_DEFAULT_CONCURRENT 1

typedef enum {
  AUTH_ROLE_NONE = 0,
  AUTH_ROLE_USER = 1,
  AUTH_ROLE_ADMIN = 2
} auth_role_t;

typedef enum {
  AUTH_OK = 0,
  AUTH_ERR_INVALID = 1,       // null/blank/oversized argument
  AUTH_ERR_NO_USER = 2,
  AUTH_ERR_BAD_PASSWORD = 3,
  AUTH_ERR_LOCKED = 4,
  AUTH_ERR_FULL = 5,          // every session slot taken
  AUTH_ERR_TOKEN = 6,         // unknown or revoked
  AUTH_ERR_TOKEN_EXPIRED = 7,
  AUTH_ERR_FORBIDDEN = 8,     // valid token, role too low
  AUTH_ERR_QUOTA = 9,         // daily token budget spent
  AUTH_ERR_BUSY = 10          // per-user concurrency limit reached
} auth_status_t;

// What an audit line records. Codes are stable because they are shown to an
// admin and because a test asserts on them, not on the text.
typedef enum {
  AUTH_EVENT_LOGIN = 0,
  AUTH_EVENT_LOGIN_FAILED = 1,
  AUTH_EVENT_LOGOUT = 2,
  AUTH_EVENT_EXPIRED = 3,
  AUTH_EVENT_FORBIDDEN = 4,
  AUTH_EVENT_QUOTA = 5,
  AUTH_EVENT_USER_ADDED = 6,
  AUTH_EVENT_USER_REMOVED = 7,
  AUTH_EVENT_PASSWORD_CHANGED = 8,
  AUTH_EVENT_TOKEN_REVOKED = 9
} auth_event_t;

typedef struct {
  uint8_t used;
  uint8_t role;
  char name[AUTH_NAME_MAX];
  char salt[AUTH_SALT_HEX + 1];
  char hash[AUTH_HASH_HEX + 1];
  uint32_t day_stamp;        // epoch day the counters below belong to
  uint32_t day_tokens;       // consumed today
  uint32_t day_tokens_max;
  // Money, in thousandths of a yuan. Tokens answer "how much did the model
  // read", which is not what an operator budgets: a 4000-token agent step and a
  // 4000-token chat turn cost different money because one of them is mostly
  // input. Kept alongside the token counter rather than instead of it, because
  // the price table can change and the token count cannot be re-derived from a
  // cost that was computed with the old one.
  uint32_t day_cost_milli;
  uint32_t day_cost_max_milli;
  uint16_t concurrent_max;   // agent/model runs at once
  uint16_t runs;             // runs in flight, summed over this user's sessions
  uint8_t failures;
  uint32_t locked_until_ms;
} auth_user_t;

typedef struct {
  uint8_t used;
  uint8_t user;              // index into users
  char token[AUTH_TOKEN_HEX + 1];
  uint32_t issued_ms;
  uint32_t expires_ms;
  uint32_t last_seen_ms;
  uint16_t concurrent;       // runs in flight for this session
} auth_session_t;

typedef struct {
  uint32_t at_ms;
  uint8_t event;
  uint8_t user;              // index, 255 when it refers to nobody (bad login)
  char text[AUTH_AUDIT_TEXT];
} auth_audit_t;

typedef struct {
  auth_user_t users[AUTH_MAX_USERS];
  auth_session_t sessions[AUTH_MAX_SESSIONS];
  auth_audit_t audit[AUTH_AUDIT_EVENTS];
  uint8_t audit_head;
  uint32_t audit_count;
  uint32_t logins;
  uint32_t failures;
  uint32_t rejected;
  uint32_t tokens_used_total;
} auth_t;

// ---- users -----------------------------------------------------------------

void auth_init(auth_t* a);

// Adds a user. Returns AUTH_OK or AUTH_ERR_FULL. The caller supplies the salt
// and the hash so this file never needs a random source and the same table can
// be loaded from flash byte for byte.
auth_status_t auth_add_user(auth_t* a, const char* name, const char* salt,
                            const char* hash, auth_role_t role,
                            uint32_t now_ms);

// Recomputes the hash from a plaintext password and stores it with a fresh
// caller-supplied salt. Used for the initial admin and for password changes.
auth_status_t auth_set_password(auth_t* a, const char* name, const char* salt,
                                const char* plain, uint32_t now_ms);

// Removes the user and every session it owns — a deleted account must not keep
// working through a token that was minted a minute ago.
auth_status_t auth_remove_user(auth_t* a, const char* name, uint32_t now_ms);

int auth_find_user(const auth_t* a, const char* name);   // index or -1

auth_role_t auth_role_of(const auth_t* a, int index);
const char* auth_role_name(auth_role_t role);

// First configured admin. The portal uses this to decide whether it is in
// "first boot, no accounts yet" mode; returning -1 is what allows setup without
// a password just once, instead of shipping a default credential.
int auth_first_admin(const auth_t* a);

// ---- sessions --------------------------------------------------------------

// Verifies the password, then mints a token derived from `raw` (at least
// AUTH_TOKEN_HEX/2 random bytes). The caller owns the entropy so the host test
// can be deterministic.
auth_status_t auth_login(auth_t* a, const char* name, const char* plain,
                         const uint8_t* raw, size_t raw_len, uint32_t now_ms,
                         char* out_token);

// Resolves a token to a user index. Extends the session on success. Writes a
// human-readable reason to `why` when it can help (bounded, may be NULL).
auth_status_t auth_check(auth_t* a, const char* token, uint32_t now_ms,
                         int* out_user, char* why, size_t why_cap);

auth_status_t auth_logout(auth_t* a, const char* token, uint32_t now_ms);
// Drops one session by index; used by the expiry sweep and by "sign out all".
uint32_t auth_sweep(auth_t* a, uint32_t now_ms);

// ---- quota and concurrency -------------------------------------------------

// Spends from the user's daily budget. Returns AUTH_ERR_QUOTA when the request
// does not fit, and spends nothing in that case — a partial charge for a refused
// call would make the budget a guess.
//
// `day` is an epoch day, or a synthetic 24 h bucket while the clock is unset. A
// different day resets the counter before the spend is judged, so the budget is
// per calendar day rather than per boot. 0 means "no calendar": enforced, never
// reset — the adapter is expected to pass a bucket instead of leaving it unset.
auth_status_t auth_spend(auth_t* a, int user, uint32_t tokens, uint32_t day);

// Spends from the user's daily money budget, in thousandths of a yuan. Same
// rules as auth_spend: a refused spend charges nothing, and a different `day`
// rolls both counters. A budget of 0 means "no money budget" — the token budget
// still applies, which is why 0 is the default and not a spending freeze.
auth_status_t auth_spend_cost(auth_t* a, int user, uint32_t milli, uint32_t day);

// Reserves one concurrent slot for the session. The caller must pair a
// successful acquire with auth_release_run().
auth_status_t auth_acquire_run(auth_t* a, int user, const char* token);
void auth_release_run(auth_t* a, const char* token);

uint32_t auth_remaining_tokens(const auth_t* a, int user);

// How much money is left today, in thousandths of a yuan. Returns UINT32_MAX
// when no money budget is set, so a caller comparing "remaining < price" does
// not have to special-case the unlimited case.
uint32_t auth_remaining_cost(const auth_t* a, int user);

// Sets the daily budgets. `tokens` and `milli` of 0 mean "no limit" for tokens
// (matching AUTH_DEFAULT_TOKEN_QUOTA's semantics of a hard ceiling) and for
// money respectively. Returns AUTH_ERR_NO_USER for an unknown index.
auth_status_t auth_set_budget(auth_t* a, int user, uint32_t tokens, uint32_t milli);

// ---- audit -----------------------------------------------------------------

void auth_note(auth_t* a, auth_event_t event, int user, const char* text,
               uint32_t now_ms);

// Copies the newest `cap` audit lines, oldest first. Returns how many were
// written.
size_t auth_audit_tail(const auth_t* a, auth_audit_t* out, size_t cap);

const char* auth_event_name(auth_event_t event);
const char* auth_status_name(auth_status_t status);

// ---- hashing ---------------------------------------------------------------

// SHA-256(salt || plain) as lowercase hex. Implemented here, not borrowed, so
// the device and the host test agree byte for byte; the host test pins it
// against the published FIPS vectors instead of against itself.
void auth_hash(const char* salt, const char* plain, char out[AUTH_HASH_HEX + 1]);
// 拉伸版哈希。rounds <= 1 时就等于 auth_hash()，所以测试可以拿它和单轮结果对照。
void auth_hash_stretched(const char* salt, const char* plain, uint32_t rounds,
                         char out[AUTH_HASH_HEX + 1]);
// 这条记录还是老的单轮哈希吗？（登录成功之后用它决定要不要就地升级）
// 名字不存在、或者已经升级过，都返回 false。
int auth_hash_is_legacy(const auth_t* a, const char* name, const char* plain);

// Hex-encodes `raw` into AUTH_TOKEN_HEX+1 bytes. Returns AUTH_ERR_INVALID when
// the input is shorter than AUTH_TOKEN_HEX/2.
auth_status_t auth_token_from_bytes(const uint8_t* raw, size_t raw_len,
                                    char* out_token);

#ifdef __cplusplus
}
#endif
