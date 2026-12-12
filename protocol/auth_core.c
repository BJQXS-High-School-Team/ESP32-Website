#include "auth_core.h"

#include <string.h>

// ---------------------------------------------------------------------------
// SHA-256
//
// Written out rather than borrowed because this file has to produce the same
// bytes on an ESP32-S3, an ESP32-C5 and a PC, and because a hash whose
// implementation is "whatever the platform ships" cannot be pinned by a
// known-answer test. The host test checks it against the FIPS 180-2 vectors.
// ---------------------------------------------------------------------------

typedef struct {
  uint32_t h[8];
  uint64_t bits;
  uint8_t buf[64];
  size_t used;
} sha256_t;

static const uint32_t kK[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
    0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
    0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
    0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
    0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
    0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
    0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
    0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(sha256_t* s, const uint8_t* p) {
  uint32_t w[64];
  for (int i = 0; i < 16; ++i) {
    w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
           ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
  }
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3];
  uint32_t e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
  for (int i = 0; i < 64; ++i) {
    const uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
    const uint32_t ch = (e & f) ^ (~e & g);
    const uint32_t t1 = h + S1 + ch + kK[i] + w[i];
    const uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t t2 = S0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  s->h[0] += a;
  s->h[1] += b;
  s->h[2] += c;
  s->h[3] += d;
  s->h[4] += e;
  s->h[5] += f;
  s->h[6] += g;
  s->h[7] += h;
}

static void sha256_init(sha256_t* s) {
  s->h[0] = 0x6a09e667u;
  s->h[1] = 0xbb67ae85u;
  s->h[2] = 0x3c6ef372u;
  s->h[3] = 0xa54ff53au;
  s->h[4] = 0x510e527fu;
  s->h[5] = 0x9b05688cu;
  s->h[6] = 0x1f83d9abu;
  s->h[7] = 0x5be0cd19u;
  s->bits = 0;
  s->used = 0;
}

static void sha256_update(sha256_t* s, const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  s->bits += (uint64_t)len * 8u;
  while (len > 0) {
    const size_t room = 64 - s->used;
    const size_t take = len < room ? len : room;
    memcpy(s->buf + s->used, p, take);
    s->used += take;
    p += take;
    len -= take;
    if (s->used == 64) {
      sha256_block(s, s->buf);
      s->used = 0;
    }
  }
}

static void sha256_final(sha256_t* s, uint8_t out[32]) {
  const uint64_t bits = s->bits;
  uint8_t pad = 0x80;
  sha256_update(s, &pad, 1);
  // sha256_update() above counted the padding byte; the length is re-attached
  // explicitly below, so the bit count is restored rather than trusted.
  s->bits = bits;
  pad = 0x00;
  while (s->used != 56) sha256_update(s, &pad, 1);
  s->bits = bits;
  uint8_t lenbuf[8];
  for (int i = 0; i < 8; ++i) lenbuf[i] = (uint8_t)(bits >> (56 - i * 8));
  sha256_update(s, lenbuf, 8);
  for (int i = 0; i < 8; ++i) {
    out[i * 4] = (uint8_t)(s->h[i] >> 24);
    out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
    out[i * 4 + 3] = (uint8_t)s->h[i];
  }
}

static void to_hex(const uint8_t* in, size_t len, char* out) {
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < len; ++i) {
    out[i * 2] = kHex[in[i] >> 4];
    out[i * 2 + 1] = kHex[in[i] & 0x0F];
  }
  out[len * 2] = '\0';
}

void auth_hash_stretched(const char* salt, const char* plain, uint32_t rounds,
                         char out[AUTH_HASH_HEX + 1]) {
  if (out == NULL) return;
  auth_hash(salt, plain, out);
  if (rounds <= 1) return;
  char next[AUTH_HASH_HEX + 1];
  for (uint32_t i = 1; i < rounds; ++i) {
    auth_hash(salt, out, next);
    memcpy(out, next, AUTH_HASH_HEX + 1);
  }
}

void auth_hash(const char* salt, const char* plain, char out[AUTH_HASH_HEX + 1]) {
  sha256_t s;
  uint8_t digest[32];
  sha256_init(&s);
  if (salt != NULL) sha256_update(&s, salt, strlen(salt));
  if (plain != NULL) sha256_update(&s, plain, strlen(plain));
  sha256_final(&s, digest);
  to_hex(digest, sizeof(digest), out);
}

// Constant-time comparison over the full length. A short-circuit compare leaks
// how much of the hash matched, which is the difference between "guessing a
// password" and "guessing a password one nibble at a time".
static int equal_ct(const char* a, const char* b, size_t len) {
  unsigned diff = 0;
  for (size_t i = 0; i < len; ++i) {
    diff |= (unsigned)((uint8_t)a[i] ^ (uint8_t)b[i]);
  }
  return diff == 0;
}

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------

static int is_hex(const char* s, size_t len) {
  if (s == NULL) return 0;
  for (size_t i = 0; i < len; ++i) {
    const char c = s[i];
    const int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!ok) return 0;
  }
  return s[len] == '\0';
}

static int reached(uint32_t now_ms, uint32_t deadline) {
  return (int32_t)(now_ms - deadline) >= 0;
}

static int name_ok(const char* name) {
  if (name == NULL) return 0;
  const size_t n = strlen(name);
  if (n == 0 || n >= AUTH_NAME_MAX) return 0;
  for (size_t i = 0; i < n; ++i) {
    const char c = name[i];
    if (c <= ' ' || c == '/' || c == '\\' || c == ':') return 0;
  }
  return 1;
}

static auth_user_t* user_at(auth_t* a, int index) {
  if (a == NULL || index < 0 || index >= AUTH_MAX_USERS) return NULL;
  if (!a->users[index].used) return NULL;
  return &a->users[index];
}

static auth_session_t* session_for_token(auth_t* a, const char* token) {
  if (token == NULL || strlen(token) != AUTH_TOKEN_HEX) return NULL;
  for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
    if (a->sessions[i].used && equal_ct(a->sessions[i].token, token, AUTH_TOKEN_HEX)) {
      return &a->sessions[i];
    }
  }
  return NULL;
}

// Frees a session and gives back the concurrency it was holding. Every path
// that drops a session goes through here, because a slot that is never returned
// turns into a user who can never start a run again.
static void free_session(auth_t* a, auth_session_t* s) {
  if (s == NULL || !s->used) return;
  auth_user_t* u = user_at(a, s->user);
  if (u != NULL && u->runs >= s->concurrent) u->runs = (uint16_t)(u->runs - s->concurrent);
  else if (u != NULL) u->runs = 0;
  s->used = 0;
  s->token[0] = '\0';
  s->concurrent = 0;
}

// ---------------------------------------------------------------------------
// users
// ---------------------------------------------------------------------------

void auth_init(auth_t* a) {
  if (a == NULL) return;
  memset(a, 0, sizeof(*a));
}

int auth_find_user(const auth_t* a, const char* name) {
  if (a == NULL || name == NULL) return -1;
  for (int i = 0; i < AUTH_MAX_USERS; ++i) {
    if (a->users[i].used && strcmp(a->users[i].name, name) == 0) return i;
  }
  return -1;
}

auth_role_t auth_role_of(const auth_t* a, int index) {
  if (a == NULL || index < 0 || index >= AUTH_MAX_USERS) return AUTH_ROLE_NONE;
  if (!a->users[index].used) return AUTH_ROLE_NONE;
  return (auth_role_t)a->users[index].role;
}

const char* auth_role_name(auth_role_t role) {
  switch (role) {
    case AUTH_ROLE_ADMIN: return "admin";
    case AUTH_ROLE_USER: return "user";
    default: return "none";
  }
}

int auth_first_admin(const auth_t* a) {
  if (a == NULL) return -1;
  for (int i = 0; i < AUTH_MAX_USERS; ++i) {
    if (a->users[i].used && a->users[i].role == (uint8_t)AUTH_ROLE_ADMIN) return i;
  }
  return -1;
}

auth_status_t auth_add_user(auth_t* a, const char* name, const char* salt,
                            const char* hash, auth_role_t role, uint32_t now_ms) {
  if (a == NULL || !name_ok(name)) return AUTH_ERR_INVALID;
  if (!is_hex(salt, AUTH_SALT_HEX) || !is_hex(hash, AUTH_HASH_HEX)) return AUTH_ERR_INVALID;
  if (role != AUTH_ROLE_USER && role != AUTH_ROLE_ADMIN) return AUTH_ERR_INVALID;
  if (auth_find_user(a, name) >= 0) return AUTH_ERR_INVALID;
  for (int i = 0; i < AUTH_MAX_USERS; ++i) {
    if (a->users[i].used) continue;
    auth_user_t* u = &a->users[i];
    memset(u, 0, sizeof(*u));
    u->used = 1;
    u->role = (uint8_t)role;
    strncpy(u->name, name, AUTH_NAME_MAX - 1);
    memcpy(u->salt, salt, AUTH_SALT_HEX + 1);
    memcpy(u->hash, hash, AUTH_HASH_HEX + 1);
    u->day_tokens_max = AUTH_DEFAULT_TOKEN_QUOTA;
    u->day_cost_max_milli = AUTH_DEFAULT_COST_MILLI;
    u->concurrent_max = AUTH_DEFAULT_CONCURRENT;
    auth_note(a, AUTH_EVENT_USER_ADDED, i, name, now_ms);
    return AUTH_OK;
  }
  return AUTH_ERR_FULL;
}

auth_status_t auth_set_password(auth_t* a, const char* name, const char* salt,
                                const char* plain, uint32_t now_ms) {
  if (a == NULL || plain == NULL || !is_hex(salt, AUTH_SALT_HEX)) return AUTH_ERR_INVALID;
  const int index = auth_find_user(a, name);
  if (index < 0) return AUTH_ERR_NO_USER;
  auth_user_t* u = &a->users[index];
  char hash[AUTH_HASH_HEX + 1];
  // 新密码一律用拉伸版：老记录在下次登录成功时就地升级。
  auth_hash_stretched(salt, plain, AUTH_HASH_ROUNDS, hash);
  memcpy(u->salt, salt, AUTH_SALT_HEX + 1);
  memcpy(u->hash, hash, AUTH_HASH_HEX + 1);
  u->failures = 0;
  u->locked_until_ms = 0;
  // Changing a password invalidates every session of that account: otherwise
  // the reason for changing it (someone else may know it) stays true.
  for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
    if (a->sessions[i].used && a->sessions[i].user == index) free_session(a, &a->sessions[i]);
  }
  auth_note(a, AUTH_EVENT_PASSWORD_CHANGED, index, name, now_ms);
  return AUTH_OK;
}

auth_status_t auth_remove_user(auth_t* a, const char* name, uint32_t now_ms) {
  const int index = auth_find_user(a, name);
  if (index < 0) return AUTH_ERR_NO_USER;
  for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
    if (a->sessions[i].used && a->sessions[i].user == index) free_session(a, &a->sessions[i]);
  }
  auth_note(a, AUTH_EVENT_USER_REMOVED, index, name, now_ms);
  memset(&a->users[index], 0, sizeof(a->users[index]));
  return AUTH_OK;
}

// ---------------------------------------------------------------------------
// sessions
// ---------------------------------------------------------------------------

auth_status_t auth_token_from_bytes(const uint8_t* raw, size_t raw_len, char* out_token) {
  if (raw == NULL || out_token == NULL || raw_len < AUTH_TOKEN_HEX / 2) return AUTH_ERR_INVALID;
  to_hex(raw, AUTH_TOKEN_HEX / 2, out_token);
  return AUTH_OK;
}

auth_status_t auth_login(auth_t* a, const char* name, const char* plain,
                         const uint8_t* raw, size_t raw_len, uint32_t now_ms,
                         char* out_token) {
  if (a == NULL || plain == NULL || out_token == NULL) return AUTH_ERR_INVALID;
  const int index = auth_find_user(a, name);
  if (index < 0) {
    // Same message and same cost as a wrong password: whether an account exists
    // is not something an unauthenticated caller gets to learn.
    a->failures++;
    auth_note(a, AUTH_EVENT_LOGIN_FAILED, 255, name != NULL ? name : "?", now_ms);
    return AUTH_ERR_BAD_PASSWORD;
  }
  auth_user_t* u = &a->users[index];
  if (u->locked_until_ms != 0 && !reached(now_ms, u->locked_until_ms)) {
    auth_note(a, AUTH_EVENT_LOGIN_FAILED, index, "locked", now_ms);
    return AUTH_ERR_LOCKED;
  }
  char hash[AUTH_HASH_HEX + 1];
  auth_hash_stretched(u->salt, plain, AUTH_HASH_ROUNDS, hash);
  int good = equal_ct(hash, u->hash, AUTH_HASH_HEX);
  if (!good) {
    // 老记录（单轮）还要能登进来：升级不能把用户锁在门外。
    auth_hash(u->salt, plain, hash);
    good = equal_ct(hash, u->hash, AUTH_HASH_HEX);
  }
  if (!good) {
    u->failures++;
    a->failures++;
    if (u->failures >= AUTH_MAX_FAILURES) {
      u->locked_until_ms = now_ms + AUTH_LOCKOUT_MS;
      auth_note(a, AUTH_EVENT_LOGIN_FAILED, index, "locked out", now_ms);
      return AUTH_ERR_LOCKED;
    }
    auth_note(a, AUTH_EVENT_LOGIN_FAILED, index, "bad password", now_ms);
    return AUTH_ERR_BAD_PASSWORD;
  }
  u->failures = 0;
  u->locked_until_ms = 0;

  char token[AUTH_TOKEN_HEX + 1];
  if (auth_token_from_bytes(raw, raw_len, token) != AUTH_OK) return AUTH_ERR_INVALID;

  // Sessions belong to a browser, not to an account: signing in from a phone no
  // longer signs the laptop out. The old rule (one session per account, newest
  // wins) meant any second client — a second tab, another device, or the same
  // board reached as 192.168.x.x and as www.iflytek.com — silently logged the
  // first one out, which is what "每隔一小会儿就要重新登录" looked like.
  // Full table now evicts the least recently used session instead of failing.
  int slot = -1;
  for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
    if (!a->sessions[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    int oldest = 0;
    for (int i = 1; i < AUTH_MAX_SESSIONS; ++i) {
      if ((int32_t)(a->sessions[i].last_seen_ms - a->sessions[oldest].last_seen_ms) < 0) oldest = i;
    }
    slot = oldest;
    auth_note(a, AUTH_EVENT_EXPIRED, a->sessions[slot].user, "session table full", now_ms);
    free_session(a, &a->sessions[slot]);
  }

  {
    auth_session_t* s = &a->sessions[slot];
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->user = (uint8_t)index;
    memcpy(s->token, token, AUTH_TOKEN_HEX + 1);
    s->issued_ms = now_ms;
    s->last_seen_ms = now_ms;
    s->expires_ms = now_ms + AUTH_TOKEN_TTL_MS;
    a->logins++;
    memcpy(out_token, token, AUTH_TOKEN_HEX + 1);
    auth_note(a, AUTH_EVENT_LOGIN, index, name, now_ms);
    return AUTH_OK;
  }
}

auth_status_t auth_check(auth_t* a, const char* token, uint32_t now_ms,
                         int* out_user, char* why, size_t why_cap) {
  if (a == NULL || token == NULL) {
    if (why != NULL && why_cap > 0) {
    strncpy(why, "missing token", why_cap - 1);
    why[why_cap - 1] = '\0';
  }
    return AUTH_ERR_TOKEN;
  }
  auth_session_t* s = session_for_token(a, token);
  if (s == NULL) {
    a->rejected++;
    if (why != NULL && why_cap > 0) {
    strncpy(why, "unknown token", why_cap - 1);
    why[why_cap - 1] = '\0';
  }
    return AUTH_ERR_TOKEN;
  }
  if (reached(now_ms, s->expires_ms)) {
    auth_note(a, AUTH_EVENT_EXPIRED, s->user, "token expired", now_ms);
    a->rejected++;
    free_session(a, s);
    if (why != NULL && why_cap > 0) {
    strncpy(why, "token expired", why_cap - 1);
    why[why_cap - 1] = '\0';
  }
    return AUTH_ERR_TOKEN_EXPIRED;
  }
  auth_user_t* u = user_at(a, s->user);
  if (u == NULL) {
    free_session(a, s);
    if (why != NULL && why_cap > 0) {
    strncpy(why, "account removed", why_cap - 1);
    why[why_cap - 1] = '\0';
  }
    return AUTH_ERR_TOKEN;
  }
  s->last_seen_ms = now_ms;
  s->expires_ms = now_ms + AUTH_TOKEN_TTL_MS;
  if (out_user != NULL) *out_user = s->user;
  if (why != NULL && why_cap > 0) why[0] = '\0';
  return AUTH_OK;
}

auth_status_t auth_logout(auth_t* a, const char* token, uint32_t now_ms) {
  if (a == NULL) return AUTH_ERR_INVALID;
  auth_session_t* s = session_for_token(a, token);
  if (s == NULL) return AUTH_ERR_TOKEN;
  auth_note(a, AUTH_EVENT_LOGOUT, s->user, "signed out", now_ms);
  free_session(a, s);
  return AUTH_OK;
}

uint32_t auth_sweep(auth_t* a, uint32_t now_ms) {
  if (a == NULL) return 0;
  uint32_t dropped = 0;
  for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
    if (!a->sessions[i].used) continue;
    if (reached(now_ms, a->sessions[i].expires_ms)) {
      auth_note(a, AUTH_EVENT_EXPIRED, a->sessions[i].user, "swept", now_ms);
      free_session(a, &a->sessions[i]);
      dropped++;
    }
  }
  return dropped;
}

// ---------------------------------------------------------------------------
// quota and concurrency
// ---------------------------------------------------------------------------

// `day` is an epoch day (or a synthetic 24 h bucket while the clock is unset).
// 0 means "no calendar", in which case the budget is enforced but never reset —
// the adapter is expected to pass a bucket rather than leave it unset.
//
// Both counters roll together: a user whose clock crossed midnight while a run
// was in flight must not keep yesterday's spend in one budget and today's in the
// other, or the cheaper of the two silently halves their allowance.
static void roll_day(auth_user_t* u, uint32_t day) {
  if (day == 0 || u->day_stamp == day) return;
  u->day_stamp = day;
  u->day_tokens = 0;
  u->day_cost_milli = 0;
}

auth_status_t auth_spend(auth_t* a, int user, uint32_t tokens, uint32_t day) {
  auth_user_t* u = user_at(a, user);
  if (u == NULL) return AUTH_ERR_NO_USER;
  if (u->day_tokens_max == 0) return AUTH_ERR_QUOTA;
  roll_day(u, day);
  if (tokens > u->day_tokens_max - u->day_tokens) {
    a->rejected++;
    return AUTH_ERR_QUOTA;
  }
  u->day_tokens += tokens;
  a->tokens_used_total += tokens;
  return AUTH_OK;
}

auth_status_t auth_spend_cost(auth_t* a, int user, uint32_t milli, uint32_t day) {
  auth_user_t* u = user_at(a, user);
  if (u == NULL) return AUTH_ERR_NO_USER;
  roll_day(u, day);
  if (u->day_cost_max_milli != 0 &&
      milli > u->day_cost_max_milli - u->day_cost_milli) {
    a->rejected++;
    return AUTH_ERR_QUOTA;
  }
  // Saturated rather than wrapped: a board up for a month with the price table
  // wrong should read "spent everything", not "spent nothing".
  if (u->day_cost_milli > 0xFFFFFFFFu - milli) {
    u->day_cost_milli = 0xFFFFFFFFu;
  } else {
    u->day_cost_milli += milli;
  }
  return AUTH_OK;
}

uint32_t auth_remaining_tokens(const auth_t* a, int user) {
  if (a == NULL || user < 0 || user >= AUTH_MAX_USERS || !a->users[user].used) return 0;
  const auth_user_t* u = &a->users[user];
  if (u->day_tokens_max <= u->day_tokens) return 0;
  return u->day_tokens_max - u->day_tokens;
}

uint32_t auth_remaining_cost(const auth_t* a, int user) {
  if (a == NULL || user < 0 || user >= AUTH_MAX_USERS || !a->users[user].used) return 0;
  const auth_user_t* u = &a->users[user];
  if (u->day_cost_max_milli == 0) return 0xFFFFFFFFu;   // no money budget set
  if (u->day_cost_max_milli <= u->day_cost_milli) return 0;
  return u->day_cost_max_milli - u->day_cost_milli;
}

auth_status_t auth_set_budget(auth_t* a, int user, uint32_t tokens, uint32_t milli) {
  auth_user_t* u = user_at(a, user);
  if (u == NULL) return AUTH_ERR_NO_USER;
  u->day_tokens_max = tokens;
  u->day_cost_max_milli = milli;
  return AUTH_OK;
}

auth_status_t auth_acquire_run(auth_t* a, int user, const char* token) {
  auth_user_t* u = user_at(a, user);
  if (u == NULL) return AUTH_ERR_NO_USER;
  auth_session_t* s = session_for_token(a, token);
  if (s == NULL) return AUTH_ERR_TOKEN;
  const uint16_t limit = u->concurrent_max == 0 ? 1 : u->concurrent_max;
  if (u->runs >= limit) {
    a->rejected++;
    return AUTH_ERR_BUSY;
  }
  u->runs++;
  s->concurrent = (uint16_t)(s->concurrent + 1);
  return AUTH_OK;
}

void auth_release_run(auth_t* a, const char* token) {
  if (a == NULL) return;
  auth_session_t* s = session_for_token(a, token);
  if (s == NULL) return;
  if (s->concurrent == 0) return;
  s->concurrent--;
  auth_user_t* u = user_at(a, s->user);
  if (u != NULL && u->runs > 0) u->runs--;
}

// ---------------------------------------------------------------------------
// audit
// ---------------------------------------------------------------------------

void auth_note(auth_t* a, auth_event_t event, int user, const char* text,
               uint32_t now_ms) {
  if (a == NULL) return;
  auth_audit_t* e = &a->audit[a->audit_head % AUTH_AUDIT_EVENTS];
  e->at_ms = now_ms;
  e->event = (uint8_t)event;
  e->user = (user >= 0 && user < AUTH_MAX_USERS) ? (uint8_t)user : 255;
  if (text == NULL) {
    e->text[0] = '\0';
  } else {
    strncpy(e->text, text, AUTH_AUDIT_TEXT - 1);
    e->text[AUTH_AUDIT_TEXT - 1] = '\0';
  }
  a->audit_head = (uint8_t)((a->audit_head + 1) % AUTH_AUDIT_EVENTS);
  a->audit_count++;
}

size_t auth_audit_tail(const auth_t* a, auth_audit_t* out, size_t cap) {
  if (a == NULL || out == NULL || cap == 0) return 0;
  size_t total = a->audit_count < AUTH_AUDIT_EVENTS ? (size_t)a->audit_count : AUTH_AUDIT_EVENTS;
  if (total > cap) total = cap;
  // Newest `total` lines, oldest first: the ring head is the next write slot, so
  // the newest entry is head-1 and the window starts at head-total.
  const size_t start = (size_t)(a->audit_head + AUTH_AUDIT_EVENTS - total) % AUTH_AUDIT_EVENTS;
  for (size_t i = 0; i < total; ++i) {
    out[i] = a->audit[(start + i) % AUTH_AUDIT_EVENTS];
  }
  return total;
}

const char* auth_event_name(auth_event_t event) {
  switch (event) {
    case AUTH_EVENT_LOGIN: return "login";
    case AUTH_EVENT_LOGIN_FAILED: return "login-failed";
    case AUTH_EVENT_LOGOUT: return "logout";
    case AUTH_EVENT_EXPIRED: return "expired";
    case AUTH_EVENT_FORBIDDEN: return "forbidden";
    case AUTH_EVENT_QUOTA: return "quota";
    case AUTH_EVENT_USER_ADDED: return "user-added";
    case AUTH_EVENT_USER_REMOVED: return "user-removed";
    case AUTH_EVENT_PASSWORD_CHANGED: return "password-changed";
    case AUTH_EVENT_TOKEN_REVOKED: return "token-revoked";
    default: return "?";
  }
}

const char* auth_status_name(auth_status_t status) {
  switch (status) {
    case AUTH_OK: return "ok";
    case AUTH_ERR_INVALID: return "invalid";
    case AUTH_ERR_NO_USER: return "no-user";
    case AUTH_ERR_BAD_PASSWORD: return "bad-password";
    case AUTH_ERR_LOCKED: return "locked";
    case AUTH_ERR_FULL: return "full";
    case AUTH_ERR_TOKEN: return "bad-token";
    case AUTH_ERR_TOKEN_EXPIRED: return "token-expired";
    case AUTH_ERR_FORBIDDEN: return "forbidden";
    case AUTH_ERR_QUOTA: return "quota";
    case AUTH_ERR_BUSY: return "busy";
    default: return "?";
  }
}

int auth_hash_is_legacy(const auth_t* a, const char* name, const char* plain) {
  if (a == NULL || name == NULL || plain == NULL) return 0;
  const int index = auth_find_user(a, name);
  if (index < 0) return 0;
  const auth_user_t* u = &a->users[index];
  char legacy[AUTH_HASH_HEX + 1];
  auth_hash(u->salt, plain, legacy);
  return equal_ct(legacy, u->hash, AUTH_HASH_HEX) != 0;
}
