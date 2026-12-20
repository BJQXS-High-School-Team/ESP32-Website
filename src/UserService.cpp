#include "UserService.h"

#include <esp_system.h>   // esp_random()
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#include "CaptureLog.h"
#include "StorageService.h"
#include "provider_core.h"

namespace {

constexpr const char* kStorageName = "users";   // lands at /cfg/users
constexpr const char* kTag = "users";
constexpr size_t kUserRecordMax = 512;

auth_t gAuth;
SemaphoreHandle_t gMutex = nullptr;
CaptureLog* gLog = nullptr;

// POD only: no heap allocation or task-deletion destructor required.
struct TaskIdentity { int user; char token[33]; };
TaskIdentity* identitySlot() {
  static thread_local TaskIdentity identity{-1, {}};
  return &identity;
}
struct Lock {
  bool held;
  explicit Lock(uint32_t ticks) {
    held = gMutex != nullptr && xSemaphoreTakeRecursive(gMutex, ticks) == pdTRUE;
  }
  ~Lock() {
    if (held) xSemaphoreGiveRecursive(gMutex);
  }
};

void logLine(const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[AUTH_AUDIT_TEXT * 2];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  gLog->add(CAP_HTTP, String("auth"), String("local"), 0, String(buf), 0);
}

void randomHex(char* out, size_t bytes) {
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < bytes; ++i) {
    const uint32_t r = esp_random();
    out[i * 2] = kHex[(r >> 4) & 0x0F];
    out[i * 2 + 1] = kHex[r & 0x0F];
  }
  out[bytes * 2] = '\0';
}

// `now_ms` is the core's clock. It only needs to be monotonic within a boot, so
// millis() is exactly right; nothing here depends on wall time.
uint32_t nowMs() { return (uint32_t)millis(); }

bool saveLocked() {
  StorageService& store = StorageService::instance();
  if (!store.mounted()) return false;
  String out;
  out.reserve(AUTH_MAX_USERS * 192);
  out += F("v1\n");
  for (int i = 0; i < AUTH_MAX_USERS; ++i) {
    const auth_user_t& u = gAuth.users[i];
    if (!u.used) continue;
    out += u.name;
    out += '|';
    out += (u.role == (uint8_t)AUTH_ROLE_ADMIN) ? 'a' : 'u';
    out += '|';
    out += u.salt;
    out += '|';
    out += u.hash;
    out += '|';
    out += String((unsigned long)u.day_tokens_max);
    out += '|';
    out += String((unsigned)u.concurrent_max);
    // Appended rather than inserted: a reader from before this field existed
    // stops at six, so an old build can still load a table written by this one
    // and simply loses the money budget instead of losing every account.
    out += '|';
    out += String((unsigned long)u.day_cost_max_milli);
    out += '\n';
  }
  if (store.put(kStorageName, out.c_str(), out.length()) != STORAGE_OK) {
    logLine("could not persist the user table (%u bytes)", (unsigned)out.length());
    return false;
  }
  return true;
}

// ---------------------------------------------------------------- sessions
// A login hands out a 12 h token, but the table it points at lived only in RAM:
// after a panic, an OTA reboot or a press of the BOOT button every browser came
// back holding a cookie the board had forgotten, i.e. "请先登录" every few
// minutes on a board that also resets. The blob below stores what is LEFT of
// each session's life, never its absolute deadline, because millis() restarts
// at zero after a reset.
constexpr const char* kSessionsName = "authsess";
constexpr size_t kSessionBlobMax = AUTH_MAX_SESSIONS * 96 + 4;
constexpr size_t kSessionLineMax = 96;

bool saveSessionsLocked() {
  StorageService& store = StorageService::instance();
  if (!store.mounted()) return false;
  const uint32_t now = nowMs();
  String out;
  out.reserve(kSessionBlobMax);
  out += F("v2\n");
  for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
    const auth_session_t& s = gAuth.sessions[i];
    if (!s.used) continue;
    const int32_t left = static_cast<int32_t>(s.expires_ms - now);
    if (left <= 0) continue;
    out += String(static_cast<unsigned>(s.user));
    out += '|';
    out += gAuth.users[s.user].salt;
    out += '|';
    out += s.token;
    out += '|';
    out += String(static_cast<unsigned long>(left));
    out += '\n';
  }
  if (out.length() <= 4) {
    const auto result=store.erase(kSessionsName);
    return result==STORAGE_OK || result==STORAGE_ERR_NOT_FOUND;
  }
  if (store.put(kSessionsName, out.c_str(), out.length()) != STORAGE_OK) {
    logLine("could not persist sessions (%u bytes)", static_cast<unsigned>(out.length()));
    return false;
  }
  return true;
}

void loadSessionsLocked() {
  StorageService& store = StorageService::instance();
  if (!store.mounted()) return;
  uint8_t buf[kSessionBlobMax];
  size_t len = 0;
  if (store.get(kSessionsName, buf, sizeof(buf) - 1, &len) != STORAGE_OK || len == 0) return;
  buf[len] = '\0';
  if (strncmp(reinterpret_cast<const char*>(buf), "v2\n", 3) != 0) return;
  const uint32_t now = nowMs();
  const char* p = reinterpret_cast<const char*>(buf) + 3;
  int restored = 0;
  while (*p != '\0') {
    const char* eol = strchr(p, '\n');
    const size_t lineLen = eol != nullptr ? static_cast<size_t>(eol - p) : strlen(p);
    if (lineLen > 0 && lineLen < kSessionLineMax) {
      char line[kSessionLineMax];
      memcpy(line, p, lineLen);
      line[lineLen] = '\0';
      char* bar1 = strchr(line, '|');
      char* bar2 = bar1 ? strchr(bar1 + 1, '|') : nullptr;
      char* bar3 = bar2 ? strchr(bar2 + 1, '|') : nullptr;
      if (bar1 && bar2 && bar3) {
        *bar1 = *bar2 = *bar3 = '\0';
        char *indexEnd=nullptr,*ttlEnd=nullptr;
        const unsigned long user=strtoul(line,&indexEnd,10);
        const char* salt=bar1+1;
        const char* token=bar2+1;
        const unsigned long ttl=strtoul(bar3+1,&ttlEnd,10);
        const int32_t left=ttl<=AUTH_TOKEN_TTL_MS ? (int32_t)ttl : 0;
        if (indexEnd!=line && !*indexEnd && ttlEnd!=bar3+1 && !*ttlEnd &&
            user<AUTH_MAX_USERS && gAuth.users[user].used &&
            !strcmp(salt,gAuth.users[user].salt) && strlen(token)==AUTH_TOKEN_HEX &&
            strspn(token,"0123456789abcdef")==AUTH_TOKEN_HEX && left>0) {
          const int32_t capped =
              left < static_cast<int32_t>(AUTH_TOKEN_TTL_MS) ? left : static_cast<int32_t>(AUTH_TOKEN_TTL_MS);
          for (int i = 0; i < AUTH_MAX_SESSIONS; ++i) {
            auth_session_t* s = &gAuth.sessions[i];
            if (s->used) continue;
            memset(s, 0, sizeof(*s));
            s->used = 1;
            s->user = static_cast<uint8_t>(user);
            memcpy(s->token, token, AUTH_TOKEN_HEX + 1);
            s->issued_ms = now;
            s->last_seen_ms = now;
            s->expires_ms = now + static_cast<uint32_t>(capped);
            ++restored;
            break;
          }
        }
      }
    }
    if (eol == nullptr) break;
    p = eol + 1;
  }
  if (restored > 0) logLine("restored %d session(s) across the reboot", restored);
}

// Splits `line` on '|' into at most `max` fields. Returns the field count.
int split(const char* line, char* buf, size_t cap, char** out, int max) {
  // memcpy rather than strncpy: the compiler warns about truncation, and here
  // truncation is the intended behaviour (the caller sizes the buffer).
  const size_t len = strnlen(line, cap - 1);
  memcpy(buf, line, len);
  buf[len] = '\0';
  int n = 0;
  char* p = buf;
  out[n++] = p;
  while (*p != '\0' && n < max) {
    if (*p == '|') {
      *p = '\0';
      out[n++] = p + 1;
    }
    ++p;
  }
  return n;
}

bool loadLocked() {
  auto& store=StorageService::instance();
  if(!store.mounted())return false;
  uint8_t buf[kUserRecordMax * AUTH_MAX_USERS];
  size_t len=0;
  auto rc=store.get(kStorageName,buf,sizeof buf-1,&len);
  if(rc==STORAGE_ERR_NOT_FOUND){
    struct stat info{};
    return stat("/littlefs/cfg/users",&info)<0 && errno==ENOENT;
  }
  if(rc!=STORAGE_OK || len<4 || memcmp(buf,"v1\n",3) || buf[len-1]!='\n' || memchr(buf,0,len))return false;
  buf[len]=0;
  const char* p = (const char*)buf + 3;
  while (*p != '\0') {
    const char* eol = strchr(p, '\n');
    const size_t lineLen = eol != nullptr ? (size_t)(eol - p) : strlen(p);
    if (lineLen > 0) {
      char line[kUserRecordMax];
      if (lineLen >= sizeof(line)) {
        return false;
      }
      memcpy(line, p, lineLen);
      line[lineLen] = '\0';
      char work[kUserRecordMax];
      char* f[7] = {};
      const int n = split(line, work, sizeof(work), f, 7);
      if(n<6 || (strcmp(f[1],"a") && strcmp(f[1],"u")))return false;
      {
        const auth_role_t role = (f[1][0] == 'a') ? AUTH_ROLE_ADMIN : AUTH_ROLE_USER;
        if (auth_add_user(&gAuth, f[0], f[2], f[3], role, nowMs()) == AUTH_OK) {
          auth_user_t* u = &gAuth.users[auth_find_user(&gAuth, f[0])];
          const uint32_t max = (uint32_t)strtoul(f[4], nullptr, 10);
          const uint32_t conc = (uint32_t)strtoul(f[5], nullptr, 10);
          u->day_tokens_max = max;
          u->concurrent_max = (uint16_t)(conc == 0 ? AUTH_DEFAULT_CONCURRENT : conc);
          if (n >= 7 && f[6] != nullptr) {
            u->day_cost_max_milli = (uint32_t)strtoul(f[6], nullptr, 10);
          }
        } else return false;
      }
    }
    if (eol == nullptr) break;
    p = eol + 1;
  }
  // The table is loaded verbatim; audit lines from a previous boot would claim
  // times from a clock that no longer exists, so the ring starts empty.
  gAuth.audit_head = 0;
  gAuth.audit_count = 0;
  return auth_first_admin(&gAuth)>=0;
}

// Copy free text into a fixed field without cutting a UTF-8 sequence in half.
// A lone continuation byte makes the JSON this feeds unparseable for every client
// (2026-12-11: one workflow's error text ended mid-"息" and /api/workflows stopped
// parsing, which looked like "the workflow was not created").
static void utf8Copy(char* dst, size_t cap, const char* text) {
  if (dst == nullptr || cap == 0) return;
  const size_t len = text == nullptr ? 0 : strlen(text);
  size_t take = len < cap - 1 ? len : cap - 1;
  while (take > 0 && (static_cast<unsigned char>(text[take]) & 0xC0) == 0x80) --take;
  if (take > 0) memcpy(dst, text, take);
  dst[take] = '\0';
}

void whySet(char* why, size_t cap, const char* text) { utf8Copy(why, cap, text); }

const char* statusText(auth_status_t st) {
  switch (st) {
    case AUTH_ERR_NO_USER:
    case AUTH_ERR_BAD_PASSWORD: return "用户名或密码不对";
    case AUTH_ERR_LOCKED: return "失败次数过多，请一分钟后再试";
    case AUTH_ERR_FULL: return "会话已满，请先注销其他设备";
    case AUTH_ERR_INVALID: return "用户名或密码不符合要求（用户名 1-23 个字符，不能含空格、斜杠、冒号）";
    case AUTH_ERR_QUOTA: return "今日额度已用完";
    case AUTH_ERR_BUSY: return "该账号已有任务在跑";
    default: return auth_status_name(st);
  }
}

void jsonEsc(String& out, const char* s) {
  for (const char* p = s; p != nullptr && *p != '\0'; ++p) {
    const char c = *p;
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if ((unsigned char)c < 0x20) {
      out += ' ';
    } else {
      out += c;
    }
  }
}

// auth_add_user() validates that the digest it is handed is AUTH_HASH_HEX long,
// and the real digest only exists after auth_set_password() has run. "0" is not
// a digest, so the core refused the whole account and setup answered "invalid
// name or password" for a perfectly good one. The placeholder must never match
// a password, hence all zeros rather than something that could be typed.
const char* placeholderHash() {
  static char zeros[AUTH_HASH_HEX + 1];
  if (zeros[0] == '\0') memset(zeros, '0', AUTH_HASH_HEX);
  return zeros;
}

}  // namespace

namespace UserService {

bool begin(CaptureLog* log) {
  gLog = log;
  if (gMutex == nullptr) gMutex = xSemaphoreCreateRecursiveMutex();
  auth_init(&gAuth);
  Lock lock(portMAX_DELAY);
  if(!lock.held || !loadLocked())return false;
  loadSessionsLocked();
  logLine("user table loaded: %d account(s)", count());
  return true;
}

bool ready() { return gMutex != nullptr; }

bool needsSetup() {
  Lock lock(portMAX_DELAY);
  return auth_first_admin(&gAuth) < 0;
}

bool createFirstAdmin(const String& name, const String& pass, char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  const auth_t before=gAuth;
  if (auth_first_admin(&gAuth) >= 0) {
    whySet(why, why_cap, "已经存在管理员账号");
    return false;
  }
  if (pass.length() < 6) {
    whySet(why, why_cap, "密码至少 6 位");
    return false;
  }
  char salt[AUTH_SALT_HEX + 1];
  randomHex(salt, AUTH_SALT_HEX / 2);
  const auth_status_t st = auth_add_user(&gAuth, name.c_str(), salt, placeholderHash(), AUTH_ROLE_ADMIN, nowMs());
  if (st != AUTH_OK) {
    whySet(why, why_cap, statusText(st));
    return false;
  }
  const auth_status_t ps = auth_set_password(&gAuth, name.c_str(), salt, pass.c_str(), nowMs());
  if (ps != AUTH_OK) {
    auth_remove_user(&gAuth, name.c_str(), nowMs());
    whySet(why, why_cap, statusText(ps));
    return false;
  }
  if(!saveLocked()){gAuth=before;whySet(why,why_cap,"账户写入失败");return false;}
  logLine("created the first administrator");
  return true;
}

bool login(const String& name, const String& pass, String* token, char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  const auth_t before=gAuth;
  uint8_t raw[AUTH_TOKEN_HEX / 2];
  for (size_t i = 0; i < sizeof(raw); ++i) {
    const uint32_t r = esp_random();
    raw[i] = (uint8_t)(r ^ (r >> 8) ^ (r >> 16) ^ (r >> 24));
  }
  char issued[AUTH_TOKEN_HEX + 1];
  const auth_status_t st =
      auth_login(&gAuth, name.c_str(), pass.c_str(), raw, sizeof(raw), nowMs(), issued);
  if (st != AUTH_OK) {
    whySet(why, why_cap, statusText(st));
    logLine("login refused for '%s' (%s)", name.c_str(), auth_status_name(st));
    return false;
  }
  // 这一份明文刚刚被验证过，正好是把它换成拉伸哈希的唯一时机：
  // 老记录（单轮 SHA-256）在没有任何人重新设密码的情况下自动升级。
  if (auth_hash_is_legacy(&gAuth, name.c_str(), pass.c_str())) {
    char fresh[AUTH_SALT_HEX + 1];
    randomHex(fresh, AUTH_SALT_HEX / 2);
    if (auth_set_password(&gAuth, name.c_str(), fresh, pass.c_str(), nowMs()) == AUTH_OK) {
      if(!saveLocked()){gAuth=before;whySet(why,why_cap,"账户写入失败");return false;}
      // 换密码会作废该账号的所有会话——包括上一行刚发出去的这个。所以重新发一次：
      // 升级不该让用户看到"第一次登录成功、一刷新就掉线"。
      if (auth_login(&gAuth, name.c_str(), pass.c_str(), raw, sizeof(raw), nowMs(), issued) == AUTH_OK) {
        logLine("upgraded '%s' to the stretched password hash", name.c_str());
      } else {
        gAuth=before;
        whySet(why,why_cap,"会话创建失败，请重新登录");
        return false;
      }
    }
  }
  // The token itself is what the browser keeps; the table it points at must not
  // die with the next reset, so it is mirrored to flash right here (and only
  // here plus logout/sweep — a write per request would wear the flash out).
  if(!saveSessionsLocked()){
    auth_logout(&gAuth,issued,nowMs());
    whySet(why,why_cap,"会话写入失败，请稍后重试");
    return false;
  }
  if(token)*token=String(issued);
  logLine("'%s' signed in", name.c_str());
  return true;
}

bool logout(const String& token) {
  Lock lock(portMAX_DELAY);
  const auth_t before=gAuth;
  if(auth_logout(&gAuth,token.c_str(),nowMs())!=AUTH_OK)return true;
  if(!saveSessionsLocked()){gAuth=before;return false;}
  return true;
}

int check(const String& token, char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  int user = -1;
  char reason[32] = {};
  const auth_status_t st = auth_check(&gAuth, token.c_str(), nowMs(), &user, reason, sizeof(reason));
  if (st != AUTH_OK) {
    whySet(why, why_cap, reason[0] != '\0' ? reason : auth_status_name(st));
    return -1;
  }
  return user;
}

bool addUser(const String& name, const String& pass, bool admin, char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  const auth_t before=gAuth;
  if (pass.length() < 6) {
    whySet(why, why_cap, "密码至少 6 位");
    return false;
  }
  char salt[AUTH_SALT_HEX + 1];
  randomHex(salt, AUTH_SALT_HEX / 2);
  auth_status_t st = auth_add_user(&gAuth, name.c_str(), salt, placeholderHash(),
                                   admin ? AUTH_ROLE_ADMIN : AUTH_ROLE_USER, nowMs());
  if (st == AUTH_OK) {
    st = auth_set_password(&gAuth, name.c_str(), salt, pass.c_str(), nowMs());
    if (st != AUTH_OK) auth_remove_user(&gAuth, name.c_str(), nowMs());
  }
  if (st != AUTH_OK) {
    whySet(why, why_cap, statusText(st));
    return false;
  }
  if(!saveLocked()){gAuth=before;whySet(why,why_cap,"账户写入失败");return false;}
  return true;
}

bool removeUser(const String& name, char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  const auth_t before=gAuth;
  // Never remove the last administrator: that is the same as bricking setup,
  // except the device still boots and looks fine.
  const int index = auth_find_user(&gAuth, name.c_str());
  if (index < 0) {
    whySet(why, why_cap, "没有这个账号");
    return false;
  }
  if (gAuth.users[index].role == (uint8_t)AUTH_ROLE_ADMIN) {
    int admins = 0;
    for (int i = 0; i < AUTH_MAX_USERS; ++i) {
      if (gAuth.users[i].used && gAuth.users[i].role == (uint8_t)AUTH_ROLE_ADMIN) admins++;
    }
    if (admins <= 1) {
      whySet(why, why_cap, "至少要留一个管理员");
      return false;
    }
  }
  if (auth_remove_user(&gAuth, name.c_str(), nowMs()) != AUTH_OK) {
    whySet(why, why_cap, "删除失败");
    return false;
  }
  if(!saveLocked()){gAuth=before;whySet(why,why_cap,"账户写入失败");return false;}
  saveSessionsLocked();   // the removed account's sessions died with it
  return true;
}

bool setPassword(const String& name, const String& pass, char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  const auth_t before=gAuth;
  if (pass.length() < 6) {
    whySet(why, why_cap, "密码至少 6 位");
    return false;
  }
  char salt[AUTH_SALT_HEX + 1];
  randomHex(salt, AUTH_SALT_HEX / 2);
  const auth_status_t st = auth_set_password(&gAuth, name.c_str(), salt, pass.c_str(), nowMs());
  if (st != AUTH_OK) {
    whySet(why, why_cap, statusText(st));
    return false;
  }
  if(!saveLocked()){gAuth=before;whySet(why,why_cap,"账户写入失败");return false;}
  saveSessionsLocked();   // changing the password signs that account out everywhere
  return true;
}

bool setBudget(const String& name, uint32_t tokens, uint32_t milli, char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  const auth_t before=gAuth;
  const int index = auth_find_user(&gAuth, name.c_str());
  if (index < 0) {
    whySet(why, why_cap, "没有这个账号");
    return false;
  }
  if (tokens == 0) {
    // A zero token ceiling is refused rather than accepted: the core reads it as
    // "every request costs more than you have", so the account would be locked
    // out with no page able to explain why. 0 is only meaningful as a sentinel.
    whySet(why, why_cap, "每日 token 上限不能是 0（想不限额就填一个很大的数）");
    return false;
  }
  if (auth_set_budget(&gAuth, index, tokens, milli) != AUTH_OK) {
    whySet(why, why_cap, "设置失败");
    return false;
  }
  if(!saveLocked()){gAuth=before;whySet(why,why_cap,"账户写入失败");return false;}
  return true;
}

auth_role_t role(int user) {
  Lock lock(portMAX_DELAY);
  return auth_role_of(&gAuth, user);
}

bool copyAccountSalt(int user, char (&out)[AUTH_SALT_HEX + 1]) {
  Lock lock(portMAX_DELAY);
  if (user < 0 || user >= AUTH_MAX_USERS || !gAuth.users[user].used) return false;
  memcpy(out, gAuth.users[user].salt, sizeof(out));
  return true;
}

String nameOf(int user) {
  Lock lock(portMAX_DELAY);
  if (user < 0 || user >= AUTH_MAX_USERS || !gAuth.users[user].used) return String();
  return String(gAuth.users[user].name);
}

String userNameAt(int index) { return nameOf(index); }

int count() {
  int n = 0;
  for (int i = 0; i < AUTH_MAX_USERS; ++i) n += gAuth.users[i].used ? 1 : 0;
  return n;
}

int indexOf(const String& name) {
  Lock lock(portMAX_DELAY);
  return auth_find_user(&gAuth, name.c_str());
}

String usersJson() {
  Lock lock(portMAX_DELAY);
  String out;
  out.reserve(320);
  out += '[';
  bool first = true;
  for (int i = 0; i < AUTH_MAX_USERS; ++i) {
    const auth_user_t& u = gAuth.users[i];
    if (!u.used) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"name\":\"");
    jsonEsc(out, u.name);
    out += F("\",\"role\":\"");
    out += (u.role == (uint8_t)AUTH_ROLE_ADMIN) ? F("admin") : F("user");
    out += F("\",\"tokens_today\":");
    out += String((unsigned long)u.day_tokens);
    out += F(",\"tokens_max\":");
    out += String((unsigned long)u.day_tokens_max);
    out += F(",\"runs\":");
    out += String((unsigned)u.runs);
    out += F(",\"concurrent_max\":");
    out += String((unsigned)u.concurrent_max);
    // Money in thousandths of a yuan, and `cost_max` of 0 means "no money
    // budget". The page prints it as yuan because that is the unit an operator
    // thinks in; the wire keeps integers because a float in JSON here would be a
    // second rounding step between the price table and the ledger.
    out += F(",\"cost_today_milli\":");
    out += String((unsigned long)u.day_cost_milli);
    out += F(",\"cost_max_milli\":");
    out += String((unsigned long)u.day_cost_max_milli);
    out += F(",\"remaining_tokens\":");
    out += String((unsigned long)auth_remaining_tokens(&gAuth, i));
    out += F(",\"remaining_cost_milli\":");
    {
      const uint32_t left = auth_remaining_cost(&gAuth, i);
      // The unlimited sentinel is not a number the page should reason about.
      if (left == 0xFFFFFFFFu) {
        out += F("null");
      } else {
        out += String((unsigned long)left);
      }
    }
    out += '}';
  }
  out += ']';
  return out;
}

String auditJson() {
  auth_audit_t lines[AUTH_AUDIT_EVENTS];
  size_t n = 0;
  {
    Lock lock(portMAX_DELAY);
    n = auth_audit_tail(&gAuth, lines, AUTH_AUDIT_EVENTS);
    // Copy out under the lock; formatting happens after it is released so a slow
    // client cannot hold the user table while we build a string.
  }
  String out;
  out.reserve(64 + n * 96);
  out += '[';
  for (size_t i = 0; i < n; ++i) {
    if (i != 0) out += ',';
    out += F("{\"at\":");
    out += String((unsigned long)lines[i].at_ms);
    out += F(",\"event\":\"");
    out += auth_event_name((auth_event_t)lines[i].event);
    out += F("\",\"user\":\"");
    if (lines[i].user < AUTH_MAX_USERS && gAuth.users[lines[i].user].used) {
      jsonEsc(out, gAuth.users[lines[i].user].name);
    } else if (lines[i].text[0] != '\0') {
      jsonEsc(out, lines[i].text);
    }
    out += F("\",\"text\":\"");
    jsonEsc(out, lines[i].text);
    out += F("\"}");
  }
  out += ']';
  return out;
}

void tick() {
  Lock lock(pdMS_TO_TICKS(50));
  if (!lock.held) return;
  if (auth_sweep(&gAuth, nowMs()) > 0) {
    logLine("swept expired sessions");
    saveSessionsLocked();
  }
}

const auth_t* core() { return &gAuth; }
auth_t* mutableCore() { return &gAuth; }

String currentToken() {
  TaskIdentity* slot = identitySlot();
  return slot != nullptr ? slot->token : String();
}
void setCurrentToken(const String& token) {
  TaskIdentity* slot = identitySlot();
  if (slot != nullptr) strlcpy(slot->token, token.c_str(), sizeof(slot->token));
}

int currentUser() {
  TaskIdentity* slot = identitySlot();
  return slot != nullptr ? slot->user : -1;
}
void setCurrentUser(int user) {
  TaskIdentity* slot = identitySlot();
  if (slot != nullptr) slot->user = user;
}

// 2020-01-01 as a day number. The board may have no real clock, and a budget
// window that never rolls over is worse than one that rolls over at a guessed
// boundary: a device without NTP would refuse every request after the first
// day's worth of tokens forever.
uint32_t dayBucket() {
  const time_t now = time(nullptr);
  if (now < 1577836800) return 1;   // no clock yet: one single bucket
  return static_cast<uint32_t>(now / 86400);
}

bool beginRun(char* why, size_t why_cap) {
  Lock lock(portMAX_DELAY);
  const int user = currentUser();
  if (user < 0) return true;   // unauthenticated build (no filesystem)
  auth_status_t st = AUTH_OK;
  // Both budgets are checked before a slot is taken: the token counter says how
  // much the model reads, the money counter says what that costs, and a user can
  // run out of one long before the other.
  if (auth_remaining_tokens(&gAuth, user) == 0 || auth_remaining_cost(&gAuth, user) == 0) {
    st = AUTH_ERR_QUOTA;
    if (why != nullptr && why_cap > 0) {
      snprintf(why, why_cap, "%s",
               auth_remaining_cost(&gAuth, user) == 0 ? "今日费用预算已用完" : "今日额度已用完");
    }
  } else {
    st = auth_acquire_run(&gAuth, user, currentToken().c_str());
  }
  if (st != AUTH_OK) {
    if (why != nullptr && why_cap > 0 && why[0] == '\0') whySet(why, why_cap, statusText(st));
    auth_note(&gAuth, AUTH_EVENT_QUOTA, static_cast<uint8_t>(user), why != nullptr ? why : "",
              nowMs());
    return false;
  }
  return true;
}

void endRun() {
  Lock lock(portMAX_DELAY);
  if (currentUser() < 0) return;
  auth_release_run(&gAuth, currentToken().c_str());
}

void chargeRun(uint32_t out_chars) {
  Lock lock(portMAX_DELAY);
  const int user = currentUser();
  if (user < 0 || out_chars == 0) return;
  // The quota is counted in characters, not in the provider's tokens, and that is
  // deliberate: the usage block is only there when the provider feels like sending
  // it (a gateway never does), and the charge has to be the same number whether or
  // not this particular reply carried one. So: characters divided by the monitor
  // page's characters-per-token, floored at one so a tiny reply still costs
  // something.
  uint32_t tokens = out_chars / 3u;
  if (tokens == 0) tokens = 1;
  // Input is estimated from the same reply too: the prompt grows with the answer,
  // and a conversation with a short answer would otherwise look free. Charging the
  // reply twice is a conservative stand-in that keeps the budget from
  // under-reporting by an order of magnitude.
  const uint32_t cost = provider_cost_milli(tokens, tokens);
  auth_spend(&gAuth, user, tokens, dayBucket());
  auth_spend_cost(&gAuth, user, cost, dayBucket());
}

uint32_t remainingCostMilli() {
  Lock lock(portMAX_DELAY);
  const int user = currentUser();
  // No filesystem, no ledger: nothing can be refused, and 0xFFFFFFFF is how
  // every caller spells "no ceiling".
  if (user < 0) return 0xFFFFFFFFu;
  // auth_remaining_cost() already answers 0xFFFFFFFF for "no money budget set",
  // which is exactly the shape the callers want; one place decides this, not two.
  return auth_remaining_cost(&gAuth, user);
}

}  // namespace UserService
