#include "PortalPages.h"
#include "native_io.h"
#include "CloudSync.h"

#include <mbedtls/sha256.h>
#include <string.h>
#include <time.h>

#include "BackupStore.h"
#include "AiClient.h"
#include "Cloud.h"
#include "Config.h"
#include "PsramString.h"
#include "StorageService.h"
#include "SyncStore.h"
#include "cloudlink_core.h"
#include "sync_core.h"

namespace {
CaptureLog* gLog = nullptr;
// 96 条的清单约 7 KB：放栈上会把同步任务剩下的栈吃掉一半，放 .bss 又是直接从
// 内部 RAM 里挖走一块。PSRAM 里留一份，进程活多久它活多久。
cl_list_t* gCloud = nullptr;

cl_list_t* cloudList() {
  if (gCloud == nullptr) {
    gCloud = static_cast<cl_list_t*>(
        heap_caps_malloc(sizeof(cl_list_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (gCloud == nullptr) gCloud = static_cast<cl_list_t*>(malloc(sizeof(cl_list_t)));
    if (gCloud != nullptr) cl_init(gCloud);
  }
  return gCloud;
}
uint32_t gLastAt = 0;
int gLastPushed = 0;
int gLastPulled = 0;
int gLastDeleted = 0;
int gLastConflicts = 0;
bool gLastOk = false;
char gLastWhy[128] = {0};

// 定时同步的开关。默认 0（关）；开机从 `cauto` 里读回来。
uint32_t gAutoMinutes = 0;

// 手动同步的队列。一次只排一轮，一次只跑一轮：两轮并行会同时改同一张同步表，
// 也会同时开两条 TLS 会话（各约 38 KB 内部堆）。
std::atomic<bool> gRunning{false};
bool gWantRun = false;
uint32_t gWantSince = 0;
// 下一轮的到时时刻（millis 基准，允许回绕比较）。
uint32_t gAutoNextAt = 0;

constexpr uint32_t kAutoMaxMinutes = 1440;  // 一天；再长就没人记得它在跑
constexpr const char* kAutoName = "cauto";

void logLine(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (gLog != nullptr) gLog->add(CAP_HTTP, "cloud", "sync", 0, buf, strlen(buf));
  deviceTrace("[cloud] %s\n", buf);
}

void setWhy(char* why, size_t cap, const char* text) {
  if (why == nullptr || cap == 0) return;
  snprintf(why, cap, "%s", text == nullptr ? "" : text);
}

// 键名进 JSON 前要转义：storage 允许 '"' 和 '\\' 出现在名字里（只禁 / \\ 空格 *
// 控制字符与非 ASCII），而这个页面是给浏览器看的。规则与 PortalRoutes::jsonString
// 一致：引号与反斜杠转义，控制字符走 \u00XX。
void appendJsonString(String& out, const char* text) {
  out += '"';
  for (const char* p = text; p != nullptr && *p != '\0'; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c < 0x20) {
      char buf[8];
      snprintf(buf, sizeof(buf), "\\u%04x", c);
      out += buf;
    } else {
      out += static_cast<char>(c);
    }
  }
  out += '"';
}

String encode(const char* key) {
  char buf[CL_URL_MAX];
  const size_t n = cl_encode_key(key, strlen(key), buf, sizeof(buf));
  return n == 0 ? String(key) : String(buf);
}

uint32_t nowEpochish() {
  const time_t t = time(nullptr);
  if (t > 1600000000) return static_cast<uint32_t>(t);
  // 板子没有 RTC：SNTP 之前 time() 是开机秒数，加个锚点让 mtime 看上去像时间。
  return 1600000000u + static_cast<uint32_t>(millis() / 1000);
}

// 和云端认同一份字节的方式：sha256 的 32 字节再折成 32 位。SyncStore.cpp 里
// 的 hashOf 是同一个函数——两边算法不一样的话，一次成功的写入会被下一轮读成
// "两边都改过"，然后永远冲突。
uint32_t foldedHash(const char* data, size_t len) {
  unsigned char digest[32];
  mbedtls_sha256(reinterpret_cast<const unsigned char*>(data), len, digest, 0);
  uint32_t h = 2166136261u;
  for (int i = 0; i < 32; ++i) {
    h ^= digest[i];
    h *= 16777619u;
  }
  return h;
}

// 从一段 JSON 里读一个整数字段（够用就好：云端回的都是我们自己发的形状）。
long readNumber(const char* json, size_t len, const char* key) {
  if (json == nullptr || key == nullptr) return -1;
  const size_t keyLen = strlen(key);
  for (size_t i = 0; i + keyLen + 2 <= len; ++i) {
    if (json[i] != '"') continue;
    if (memcmp(json + i + 1, key, keyLen) != 0) continue;
    if (json[i + 1 + keyLen] != '"') continue;
    size_t j = i + 2 + keyLen;
    while (j < len && (json[j] == ' ' || json[j] == ':')) ++j;
    bool neg = false;
    if (j < len && json[j] == '-') {
      neg = true;
      ++j;
    }
    long v = 0;
    bool any = false;
    while (j < len && json[j] >= '0' && json[j] <= '9') {
      v = v * 10 + (json[j] - '0');
      any = true;
      if (v > 200000000L) return -1;
      ++j;
    }
    if (!any) return -1;
    return neg ? -v : v;
  }
  return -1;
}

struct Tally {
  int pushed = 0;
  int pulled = 0;
  int deleted = 0;
  int skipped = 0;
  int conflicts = 0;
};

void publish(const Tally& t, int objects, bool ok, const char* why, CloudSync::Stats* out) {
  gLastPushed = t.pushed;
  gLastPulled = t.pulled;
  gLastDeleted = t.deleted;
  gLastConflicts = t.conflicts;
  gLastOk = ok;
  setWhy(gLastWhy, sizeof(gLastWhy), why);
  if (out != nullptr) {
    out->pushed = t.pushed;
    out->pulled = t.pulled;
    out->deleted = t.deleted;
    out->skipped = t.skipped;
    out->conflicts = t.conflicts;
    out->objects = objects;
    out->at = gLastAt;
    out->ok = ok;
  }
}

bool pullOne(const cl_remote_t* rem, Tally* t) {
  PsramString body;
  int status = 0;
  String err;
  const String path = String(F("/api/v1/sync/object?key=")) + encode(rem->key);
  if (!Cloud::apiGet(path, body, status, err)) {
    logLine("pull %s: %s", rem->key, err.c_str());
    return false;
  }
  if (status == 404) {
    // 清单说有、取正文说没有：这一轮先跳过，下一轮清单会自己纠正。
    logLine("pull %s: 404 while the list said it exists", rem->key);
    return true;
  }
  if (status != 200) {
    logLine("pull %s: cloud answered %d", rem->key, status);
    return false;
  }
  if (body.length() != rem->bytes) {
    logLine("pull %s: %u bytes, list said %u", rem->key, (unsigned)body.length(),
            (unsigned)rem->bytes);
    return false;
  }
  if (!SyncStore::notePulled(rem->key, body.c_str(), body.length(), rem->hash, rem->version,
                             rem->mtime)) {
    logLine("pull %s: could not write it locally", rem->key);
    return false;
  }
  ++t->pulled;
  return true;
}

bool deleteRemoteOne(const sync_record_t* rec, Tally* t) {
  PsramString reply;
  int status = 0;
  String err;
  const String path = String(F("/api/v1/sync/object?key=")) + encode(rec->key) + F("&base=") +
                      String(static_cast<long>(rec->remote_version));
  if (!Cloud::apiDelete(path, reply, status, err)) {
    logLine("delete %s: %s", rec->key, err.c_str());
    return false;
  }
  if (status == 409) {
    // 云端在我们决定之后又动了：下一轮清单会告诉我们发生了什么。
    logLine("delete %s: cloud moved on, next round", rec->key);
    return true;
  }
  if (status != 200) {
    logLine("delete %s: cloud answered %d", rec->key, status);
    return false;
  }
  const long version = readNumber(reply.c_str(), reply.length(), "version");
  SyncStore::notePushedDeleted(rec->key, static_cast<int32_t>(version > 0 ? version : rec->remote_version + 1),
                               nowEpochish());
  ++t->deleted;
  return true;
}

bool pushOne(const sync_record_t* rec, Tally* t, char* why, size_t whyCap) {
  PsramString body;
  if (!SyncStore::readObject(rec->key, &body)) {
    logLine("push %s: nothing to read locally", rec->key);
    ++t->skipped;
    return true;
  }
  const uint32_t mtime = nowEpochish();
  const String path = String(F("/api/v1/sync/object?key=")) + encode(rec->key) + F("&base=") +
                      String(static_cast<long>(rec->remote_version)) + F("&mtime=") +
                      String(static_cast<unsigned long>(mtime));
  PsramString reply;
  int status = 0;
  String err;
  if (!Cloud::apiPut(path, body.c_str(), body.length(), reply, status, err)) {
    setWhy(why, whyCap, err.c_str());
    logLine("push %s: %s", rec->key, err.c_str());
    return false;
  }
  if (status == 409) {
    // 两边都改过：不替人做决定，谁都不覆盖。
    ++t->conflicts;
    logLine("push %s: conflict, left alone", rec->key);
    return true;
  }
  if (status != 200) {
    char msg[64];
    snprintf(msg, sizeof(msg), "云端回了 %d", status);
    setWhy(why, whyCap, msg);
    logLine("push %s: cloud answered %d", rec->key, status);
    return false;
  }
  const long version = readNumber(reply.c_str(), reply.length(), "version");
  SyncStore::notePushed(rec->key, foldedHash(body.c_str(), body.length()),
                        static_cast<uint32_t>(body.length()),
                        static_cast<int32_t>(version > 0 ? version : rec->remote_version + 1), mtime);
  ++t->pushed;
  return true;
}
}  // namespace

namespace CloudSync {
bool ready() { return Cloud::apiConfigured() && SyncStore::ready(); }

bool run(Stats* out, char* why, size_t whyCap) {
  if (out != nullptr) *out = Stats();
  // 一次 HTTPS 请求要在内部 RAM 里开一个 mbedtls 会话（实测：47 个对象一轮
  // 同步把 heap 低水位从 57 KB 压到 19 KB）。剩下的内存不够时宁可这一轮不动，
  // 也不要在握手途中失败——失败会在表里留下"这一条动过"的假记录，下一轮就
  // 变成冲突。
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT) < 45000) {
    setWhy(why, whyCap, "内存不够了（一个 HTTPS 请求要 ~38 KB），这次不同步");
    publish(Tally(), 0, false, why, out);
    return false;
  }
  // 模型回合正在跑的时候同步：两条 TLS 会话同时要内存，工作区也可能正被改写。
  // 等它结束只要几秒，猜错了要付一次冲突。
  if (AiClient::runBusy()) {
    setWhy(why, whyCap, "模型正在跑，等这一轮结束再同步");
    publish(Tally(), 0, false, why, out);
    return false;
  }
  gLastAt = nowEpochish();
  Tally t;

  if (!Cloud::apiConfigured()) {
    setWhy(why, whyCap, "没配设备令牌（include/Secrets.h 里的 SECRET_CLOUD_DEVICE_TOKEN）");
    publish(t, 0, false, why, out);
    return false;
  }
  if (!SyncStore::ready()) {
    setWhy(why, whyCap, "同步表没起来（没有文件系统？）");
    publish(t, 0, false, why, out);
    return false;
  }

  // 1. 云端清单：只有元数据，没有正文。
  PsramString list;
  int status = 0;
  String err;
  if (!Cloud::apiGet(String(F("/api/v1/sync")), list, status, err)) {
    setWhy(why, whyCap, err.c_str());
    publish(t, 0, false, why, out);
    return false;
  }
  if (status == 401) {
    setWhy(why, whyCap, "云端不认这个设备令牌（被吊销了？去服务器 device-add 一个）");
    publish(t, 0, false, why, out);
    return false;
  }
  if (status != 200) {
    char msg[64];
    snprintf(msg, sizeof(msg), "云端清单回 %d", status);
    setWhy(why, whyCap, msg);
    publish(t, 0, false, why, out);
    return false;
  }
  cl_list_t* cloudPtr = cloudList();
  if (cloudPtr == nullptr) {
    setWhy(why, whyCap, "内存不足，清单放不下");
    publish(t, 0, false, why, out);
    return false;
  }
  cl_init(cloudPtr);
  cl_list_t& cloud = *cloudPtr;
  char parseWhy[CL_WHY_MAX] = {0};
  if (!cl_parse_list(list.c_str(), list.length(), cloudPtr, parseWhy, sizeof(parseWhy))) {
    setWhy(why, whyCap, parseWhy);
    publish(t, 0, false, why, out);
    return false;
  }

  // 2. 本地表里的每一条。先把本地那一侧重算一遍：新写的对象还没进表，
  // 没进表的东西这一轮既不会被推上去，也不会被记成"云端多了一条"。
  if (!SyncStore::rescan()) {
    setWhy(why, whyCap, "本地同步表重算失败");
    publish(t, cloud.count, false, why, out);
    return false;
  }
  const sync_state_t* table = SyncStore::snapshot();
  if (table == nullptr) {
    setWhy(why, whyCap, "同步表读不出来");
    publish(t, cloud.count, false, why, out);
    return false;
  }
  bool failed = false;
  for (int i = 0; i < SYNC_MAX_RECORDS && !failed; ++i) {
    if (!table->items[i].used) continue;
    // 拷一份：note* 会改表，而 table 指的就是那张表。
    const sync_record_t rec = table->items[i];
    const cl_remote_t* rem = cl_find(&cloud, rec.key, strlen(rec.key));
    switch (cl_plan(&rec, rem)) {
      case SYNC_PUSH:
        failed = !pushOne(&rec, &t, why, whyCap);
        break;
      case SYNC_PULL:
        if (rem != nullptr) {
          if (rem->deleted) {
            SyncStore::noteRemoteDeleted(rec.key, rem->version, rem->mtime);
            ++t.deleted;
          } else {
            failed = !pullOne(rem, &t);
          }
        }
        break;
      case SYNC_DELETE_REMOTE:
        failed = !deleteRemoteOne(&rec, &t);
        break;
      case SYNC_DELETE_LOCAL:
        if (SyncStore::eraseObject(rec.key)) ++t.deleted;
        break;
      case SYNC_CONFLICT:
        ++t.conflicts;
        logLine("%s: both sides changed, left alone", rec.key);
        break;
      default:
        ++t.skipped;
        break;
    }
  }

  // 3. 云端有、本地表里没有的：别的设备写的，或者我们还没有的。
  for (uint16_t i = 0; i < cloud.count && !failed; ++i) {
    const cl_remote_t* rem = &cloud.items[i];
    if (!rem->used) continue;
    if (sync_find_const(table, rem->key, strlen(rem->key)) != nullptr) continue;
    if (rem->deleted) {
      ++t.skipped;
      continue;
    }
    failed = !pullOne(rem, &t);
  }

  if (failed) {
    if (why == nullptr || why[0] == '\0') setWhy(why, whyCap, "同步中途失败");
    logLine("stopped early after %d pushed / %d pulled", t.pushed, t.pulled);
    publish(t, cloud.count, false, why, out);
    return false;
  }

  logLine("done: %d pushed, %d pulled, %d deleted, %d conflicts, %d unchanged", t.pushed, t.pulled,
          t.deleted, t.conflicts, t.skipped);
  publish(t, cloud.count, true, "", out);
  return true;
}

bool pushBackup(char* why, size_t whyCap, size_t* bytes, int* backupId) {
  if (backupId != nullptr) *backupId = 0;
  if (bytes != nullptr) *bytes = 0;
  if (!Cloud::apiConfigured()) {
    setWhy(why, whyCap, "没配设备令牌");
    return false;
  }
  if (!BackupStore::ready()) {
    setWhy(why, whyCap, "备份没起来（没有文件系统？）");
    return false;
  }
  size_t len = 0;
  size_t entries = 0;
  size_t leftOut = 0;
  const char* pkg = BackupStore::exportBundle(&len, &entries, &leftOut, why, whyCap);
  if (pkg == nullptr || len == 0) {
    if (why == nullptr || why[0] == '\0') setWhy(why, whyCap, "备份包没打出来");
    return false;
  }
  PsramString reply;
  int status = 0;
  String err;
  if (!Cloud::apiPost(String(F("/api/v1/backups?label=board")), pkg, len, reply, status, err)) {
    setWhy(why, whyCap, err.c_str());
    return false;
  }
  if (status != 200) {
    char msg[80];
    snprintf(msg, sizeof(msg), "云端存备份回了 %d", status);
    setWhy(why, whyCap, msg);
    return false;
  }
  // 云端回的字段叫 id（cloud/service.py h_backup_put），不是 backup_id。
  const long id = readNumber(reply.c_str(), reply.length(), "id");
  if (backupId != nullptr) *backupId = static_cast<int>(id > 0 ? id : 0);
  if (bytes != nullptr) *bytes = len;
  logLine("backup pushed: %u bytes, %u entries, id %ld", (unsigned)len, (unsigned)entries, id);
  return true;
}

bool listBackups(String* json, char* why, size_t whyCap) {
  if (json != nullptr) *json = "";
  if (!Cloud::apiConfigured()) {
    setWhy(why, whyCap, "没配设备令牌");
    return false;
  }
  PsramString reply;
  int status = 0;
  String err;
  if (!Cloud::apiGet(String(F("/api/v1/backups")), reply, status, err)) {
    setWhy(why, whyCap, err.c_str());
    return false;
  }
  if (status != 200) {
    char msg[80];
    snprintf(msg, sizeof(msg), "云端列备份回了 %d", status);
    setWhy(why, whyCap, msg);
    return false;
  }
  // 服务器给的已经是人要看的东西，不再拆开重拼：多一层解析就多一层和云端
  // 字段名对不上的机会，而这一份只有页面在看。
  if (json != nullptr) *json = String(reply.c_str(), reply.length());
  return true;
}

bool restore(int backupId, bool dryRun, Restore* out, char* why, size_t whyCap) {
  if (out != nullptr) *out = Restore();
  if (!Cloud::apiConfigured()) {
    setWhy(why, whyCap, "没配设备令牌");
    return false;
  }
  if (!BackupStore::ready()) {
    setWhy(why, whyCap, "备份没起来（没有文件系统？）");
    return false;
  }
  if (backupId <= 0) {
    setWhy(why, whyCap, "要带上 id：GET /api/cloud/backups 里每一份都有编号");
    return false;
  }
  char path[48];
  snprintf(path, sizeof(path), "/api/v1/backups/%d", backupId);
  PsramString pkg;
  int status = 0;
  String err;
  if (!Cloud::apiGet(String(path), pkg, status, err)) {
    setWhy(why, whyCap, err.c_str());
    return false;
  }
  if (status == 404) {
    setWhy(why, whyCap, "云端没有这一份（编号不对，或者已经被清掉了）");
    return false;
  }
  if (status != 200) {
    char msg[80];
    snprintf(msg, sizeof(msg), "云端取备份回了 %d", status);
    setWhy(why, whyCap, msg);
    return false;
  }
  if (pkg.length() == 0) {
    setWhy(why, whyCap, "云端这一份是空的");
    return false;
  }
  // 和页面上传走同一条通道：整包先进 RAM，`bk_parse` 校验通过才开始写 flash。
  // 这条规矩不是洁癖——半途发现包不完整时，盘上不能有任何一条已经写下去了。
  BackupStore::uploadCancel();
  size_t filled = 0;
  const size_t total = pkg.length();
  if (!BackupStore::uploadAppend(pkg.data(), total, 0, &filled, why, whyCap)) {
    BackupStore::uploadCancel();
    if (why == nullptr || why[0] == '\0') setWhy(why, whyCap, "包没能进内存");
    return false;
  }
  size_t added = 0;
  size_t overwritten = 0;
  size_t skipped = 0;
  size_t refused = 0;
  const bool applied =
      BackupStore::apply(dryRun, &added, &overwritten, &skipped, &refused, why, whyCap);
  BackupStore::uploadCancel();
  if (out != nullptr) {
    out->bytes = total;
    out->added = static_cast<int>(added);
    out->overwritten = static_cast<int>(overwritten);
    out->skipped = static_cast<int>(skipped);
    out->refused = static_cast<int>(refused);
    out->dryRun = dryRun;
  }
  if (!applied) {
    if (why == nullptr || why[0] == '\0') setWhy(why, whyCap, "这份包被整体拒绝了");
    return false;
  }
  logLine("restore from cloud id %d: %u bytes, +%u ~%u =%u !%u%s", backupId, (unsigned)total,
          (unsigned)added, (unsigned)overwritten, (unsigned)skipped, (unsigned)refused,
          dryRun ? " (dry run)" : "");
  return true;
}

// 现取云端清单：冲突是"云端此刻 vs 我此刻"的关系，本地表里那一行回答不了 ——
// 表里的 remote_hash 是上一次成功同步时云端的样子，云端后来又改了它不会知道。
// 一次 GET 只有几百毫秒，而错的答案会让人点"用本地"覆盖掉别人的改动。
bool fetchRemoteList(cl_list_t** out, char* why, size_t whyCap) {
  *out = nullptr;
  if (!Cloud::apiConfigured()) {
    setWhy(why, whyCap, "没配设备令牌（include/Secrets.h 里的 SECRET_CLOUD_DEVICE_TOKEN）");
    return false;
  }
  PsramString list;
  int status = 0;
  String err;
  if (!Cloud::apiGet(String(F("/api/v1/sync")), list, status, err)) {
    setWhy(why, whyCap, err.c_str());
    return false;
  }
  if (status == 401) {
    setWhy(why, whyCap, "云端不认这个设备令牌（被吊销了？去服务器 device-add 一个）");
    return false;
  }
  if (status != 200) {
    char msg[64];
    snprintf(msg, sizeof(msg), "云端清单回 %d", status);
    setWhy(why, whyCap, msg);
    return false;
  }
  cl_list_t* cloudPtr = cloudList();
  if (cloudPtr == nullptr) {
    setWhy(why, whyCap, "内存不足，清单放不下");
    return false;
  }
  cl_init(cloudPtr);
  char parseWhy[CL_WHY_MAX] = {0};
  if (!cl_parse_list(list.c_str(), list.length(), cloudPtr, parseWhy, sizeof(parseWhy))) {
    setWhy(why, whyCap, parseWhy);
    return false;
  }
  *out = cloudPtr;
  return true;
}

// 用 cl_plan 数冲突：与 run() 同一把尺子（sync_decide 只认一份，cl_plan 把云端那
// 一遍摊成右半边再交给它）。顺手把 JSON 行拼出来。
int conflictsInto(const cl_list_t& cloud, const sync_state_t& table, String& items) {
  int waiting = 0;
  for (uint16_t i = 0; i < table.count; i++) {
    const sync_record_t& rec = table.items[i];
    if (!rec.used) continue;
    const cl_remote_t* rem = cl_find(&cloud, rec.key, strlen(rec.key));
    if (cl_plan(&rec, rem) != static_cast<uint8_t>(SYNC_CONFLICT)) continue;
    ++waiting;
    if (items.length() > 0) items += ',';
    items += F("{\"key\":");
    appendJsonString(items, rec.key);
    items += F(",\"bytes\":");
    items += String(static_cast<unsigned long>(rem != nullptr && rem->bytes > 0 ? rem->bytes : rec.bytes));
    items += F(",\"local\":");
    items += String(static_cast<unsigned long>(rec.local_mtime));
    items += F(",\"remote\":");
    items += String(static_cast<unsigned long>(rem == nullptr ? rec.remote_mtime : rem->mtime));
    items += F(",\"version\":");
    items += String(static_cast<long>(rem == nullptr ? rec.remote_version : rem->version));
    items += F("}");
  }
  return waiting;
}

// 与 conflictsInto() 同一把尺子：cl_plan() 说 CONFLICT 的才收。列表页与批量
// 解决共用这个判定，所以"页面上看到的几行"永远等于"批量会动的那几条"。
int collectConflicts(const cl_list_t& cloud, const sync_state_t& table, String* keys, int max) {
  int total = 0;
  for (uint16_t i = 0; i < table.count; i++) {
    const sync_record_t& rec = table.items[i];
    if (!rec.used) continue;
    const cl_remote_t* rem = cl_find(&cloud, rec.key, strlen(rec.key));
    if (cl_plan(&rec, rem) != static_cast<uint8_t>(SYNC_CONFLICT)) continue;
    if (total < max) keys[total] = rec.key;
    ++total;
  }
  return total;
}

String conflictsJson() {
  String json;
  json.reserve(512);
  char why[96] = {0};
  cl_list_t* cloud = nullptr;
  const sync_state_t* table = SyncStore::snapshot();
  // 取不到清单就说"不知道"，不要回一个空表：空的读起来像"没有冲突"。
  if (!fetchRemoteList(&cloud, why, sizeof(why)) || table == nullptr) {
    json += F("{\"ok\":false,\"waiting\":0,\"items\":[],\"message\":\"");
    appendJsonString(json, why[0] != '\0' ? why : "同步表读不出来");
    json += F("\"}");
    return json;
  }
  String items;
  items.reserve(384);
  const int waiting = conflictsInto(*cloud, *table, items);
  json += F("{\"ok\":true,\"waiting\":");
  json += String(waiting);
  json += F(",\"items\":[");
  json += items;
  json += F("]}");
  return json;
}

// 一条一条解，而不是"全部用本地覆盖"：冲突的形态不一样，同一秒钟里一条可能是
// 别人的新改动、另一条是自己刚写的。批量按钮看起来省事，代价是替人做了它没看见
// 的那个决定。
bool resolve(const char* key, bool keepLocal, char* why, size_t whyCap) {
  if (key == nullptr || key[0] == '\0') {
    setWhy(why, whyCap, "要带 key（哪一条冲突）");
    return false;
  }
  if (!ready()) {
    setWhy(why, whyCap, "没配设备令牌，或者同步表没起来");
    return false;
  }
  const sync_state_t* table = SyncStore::snapshot();
  const sync_record_t* found =
      table == nullptr ? nullptr : sync_find_const(table, key, strlen(key));
  if (found == nullptr) {
    setWhy(why, whyCap, "同步表里没有这一条");
    return false;
  }
  // 拷一份：notePushed / notePulled 会改表里的这一条，指针不能跨调用用。
  const sync_record_t rec = *found;
  // "是不是冲突"要问云端：表里的 remote_hash 是上一次同步时的样子。这里取一次
  // 清单，用与 run() 相同的 cl_plan() 判，顺手拿到真正的 remote_version 当 base。
  cl_list_t* cloud = nullptr;
  char listWhy[96] = {0};
  if (!fetchRemoteList(&cloud, listWhy, sizeof(listWhy))) {
    setWhy(why, whyCap, listWhy);
    return false;
  }
  const cl_remote_t* rem = cl_find(cloud, rec.key, strlen(rec.key));
  if (cl_plan(&rec, rem) != static_cast<uint8_t>(SYNC_CONFLICT)) {
    setWhy(why, whyCap, "这一条现在不是冲突，跑一次同步就好");
    return false;
  }
  const int32_t remoteVersion = rem != nullptr ? rem->version : rec.remote_version;
  const uint32_t remoteMtime = rem != nullptr ? rem->mtime : rec.remote_mtime;

  if (keepLocal) {
    PsramString body;
    if (!SyncStore::readObject(rec.key, &body)) {
      setWhy(why, whyCap, "本地读不出这一条");
      return false;
    }
    const uint32_t mtime = nowEpochish();
    const String path = String(F("/api/v1/sync/object?key=")) + encode(rec.key) + F("&base=") +
                        String(static_cast<long>(remoteVersion)) + F("&mtime=") +
                        String(static_cast<unsigned long>(mtime));
    PsramString reply;
    int status = 0;
    String err;
    if (!Cloud::apiPut(path, body.c_str(), body.length(), reply, status, err)) {
      setWhy(why, whyCap, err.c_str());
      logLine("resolve %s: %s", rec.key, err.c_str());
      return false;
    }
    if (status == 409) {
      setWhy(why, whyCap, "云端这一条在我们决定之后又变了，刷新一下再决定");
      return false;
    }
    if (status != 200) {
      char msg[64];
      snprintf(msg, sizeof(msg), "云端回了 %d", status);
      setWhy(why, whyCap, msg);
      return false;
    }
    const long version = readNumber(reply.c_str(), reply.length(), "version");
    SyncStore::notePushed(rec.key, foldedHash(body.c_str(), body.length()),
                          static_cast<uint32_t>(body.length()),
                          static_cast<int32_t>(version > 0 ? version : rec.remote_version + 1),
                          mtime);
    logLine("resolve %s: kept the local copy, cloud is now v%ld", rec.key, version);
    return true;
  }

  PsramString body;
  int status = 0;
  String err;
  const String path = String(F("/api/v1/sync/object?key=")) + encode(rec.key);
  if (!Cloud::apiGet(path, body, status, err)) {
    setWhy(why, whyCap, err.c_str());
    logLine("resolve %s: %s", rec.key, err.c_str());
    return false;
  }
  if (status == 404) {
    setWhy(why, whyCap, "云端这一条已经不在了，跑一次同步会把它按墓碑处理");
    return false;
  }
  if (status != 200) {
    char msg[64];
    snprintf(msg, sizeof(msg), "云端回了 %d", status);
    setWhy(why, whyCap, msg);
    return false;
  }
  // 版本号与时间用现取清单里的：表里那个是上一次同步的值，用它当 base 会让下一次
  // PUT 撞 409，用它当 pulled 的版本会让清单永远落后一轮。
  if (!SyncStore::notePulled(rec.key, body.c_str(), body.length(),
                             foldedHash(body.c_str(), body.length()), remoteVersion, remoteMtime)) {
    setWhy(why, whyCap, "云端这一份写不回本地");
    return false;
  }
  logLine("resolve %s: took the cloud copy, %u bytes", rec.key, (unsigned)body.length());
  return true;
}

// 页面上列着几行就解掉几行，前提是"行"由服务端自己数出来。一次取清单、逐条
// 走同一条 resolve()，所以单条解不动的理由（409、读不出、云端 404）在这里也
// 会照样出现，只是不中断其余的条数。
int resolveAll(bool keepLocal, int* failed, char* why, size_t whyCap) {
  if (failed != nullptr) *failed = 0;
  constexpr int kBatchMax = 16;
  cl_list_t* cloud = nullptr;
  char listWhy[96] = {0};
  const sync_state_t* table = SyncStore::snapshot();
  if (!fetchRemoteList(&cloud, listWhy, sizeof(listWhy)) || table == nullptr) {
    setWhy(why, whyCap, listWhy[0] != '\0' ? listWhy : "同步表读不出来");
    return 0;
  }
  String keys[kBatchMax];
  const int found = collectConflicts(*cloud, *table, keys, kBatchMax);
  if (found == 0) {
    setWhy(why, whyCap, "现在没有等决定的冲突");
    return 0;
  }
  const int todo = found < kBatchMax ? found : kBatchMax;
  int done = 0;
  int bad = 0;
  char lastWhy[96] = {0};
  for (int i = 0; i < todo; i++) {
    char one[96] = {0};
    if (resolve(keys[i].c_str(), keepLocal, one, sizeof(one))) {
      ++done;
    } else {
      ++bad;
      if (one[0] != '\0') {
        strncpy(lastWhy, one, sizeof(lastWhy) - 1);
        lastWhy[sizeof(lastWhy) - 1] = '\0';
      }
    }
  }
  if (failed != nullptr) *failed = bad;
  logLine("resolve all (%s): %d of %d done, %d failed", keepLocal ? "local" : "cloud", done, found,
          bad);
  if (done == 0) {
    setWhy(why, whyCap, lastWhy[0] != '\0' ? lastWhy : "一条都没解开");
    return 0;
  }
  if (bad > 0) {
    char msg[160];
    snprintf(msg, sizeof(msg), "%d 条解开了，%d 条还在：%s", done, bad, lastWhy);
    setWhy(why, whyCap, msg);
  }
  return done;
}

String statusJson() {
  String json;
  json.reserve(320);
  json += F("{\"ok\":true,\"ready\":");
  json += ready() ? F("true") : F("false");
  json += F(",\"configured\":");
  json += Cloud::apiConfigured() ? F("true") : F("false");
  json += F(",\"last\":{\"at\":");
  json += String(static_cast<unsigned long>(gLastAt));
  json += F(",\"ok\":");
  json += gLastOk ? F("true") : F("false");
  json += F(",\"pushed\":");
  json += String(gLastPushed);
  json += F(",\"pulled\":");
  json += String(gLastPulled);
  json += F(",\"deleted\":");
  json += String(gLastDeleted);
  json += F(",\"conflicts\":");
  json += String(gLastConflicts);
  json += F(",\"why\":\"");
  json += PortalPages::jsonEscape(gLastWhy);
  json += F("\"}");
  // running / queued 属于这一份状态，不属于"上一轮"（`last`）。放进 last 里会让
  // `last.why` 永远少一个收尾引号 —— 实测页面拿到的是
  // {"why":","running":false,…}，JSON 直接解析失败。
  json += F(",\"running\":");
  json += gRunning ? F("true") : F("false");
  json += F(",\"queued\":");
  json += gWantRun ? F("true") : F("false");
  json += F(",\"auto\":{\"minutes\":");
  json += String(static_cast<unsigned long>(gAutoMinutes));
  json += F(",\"nextIn\":");
  json += String(static_cast<unsigned long>(autoNextInSeconds()));
  json += F("}}");
  return json;
}

void scheduleAuto() {
  if (gAutoMinutes == 0) {
    gAutoNextAt = 0;
    return;
  }
  gAutoNextAt = millis() + gAutoMinutes * 60000UL;
}

void loadAuto() {
  gAutoMinutes = 0;
  char buf[24] = {0};
  size_t len = 0;
  if (StorageService::instance().get(kAutoName, buf, sizeof(buf) - 1, &len) != STORAGE_OK) return;
  buf[len] = '\0';
  const long minutes = strtol(buf, nullptr, 10);
  if (minutes > 0 && static_cast<uint32_t>(minutes) <= kAutoMaxMinutes) {
    gAutoMinutes = static_cast<uint32_t>(minutes);
  }
}

void begin(CaptureLog* log) {
  gLog = log;
  loadAuto();
  scheduleAuto();
  if (gAutoMinutes > 0) {
    logLine("auto sync every %u min", static_cast<unsigned>(gAutoMinutes));
  }
}

uint32_t autoMinutes() { return gAutoMinutes; }

uint32_t autoNextInSeconds() {
  if (gAutoMinutes == 0 || gAutoNextAt == 0) return 0;
  const int32_t left = static_cast<int32_t>(gAutoNextAt - millis());
  if (left <= 0) return 0;
  return static_cast<uint32_t>(left / 1000);
}

bool setAutoMinutes(uint32_t minutes, char* why, size_t whyCap) {
  if (minutes > kAutoMaxMinutes) {
    setWhy(why, whyCap, "分钟数上限 1440（一天）");
    return false;
  }
  char buf[24];
  const int n = snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(minutes));
  if (StorageService::instance().put(kAutoName, buf, static_cast<size_t>(n)) != STORAGE_OK) {
    setWhy(why, whyCap, "这个设置写不进 flash");
    return false;
  }
  gAutoMinutes = minutes;
  scheduleAuto();
  logLine("auto sync set to %u min%s", static_cast<unsigned>(minutes),
          minutes == 0 ? " (off)" : "");
  return true;
}

// 到点了就自己跑一轮。三道闸和手动同步一样，只是理由写进日志而不是回答体：
// 内存不够、模型正在跑、没配令牌——这些时候"等下一拍"比"跑到一半失败"好，
// 失败会在表里留下"这一条动过"的假记录，下一轮就变成冲突。
//
// 手动排的那一轮优先：它不受"定时同步关着"的影响（开关只决定"自己多久跑一次"，
// 不是"允许不允许跑"）。三道闸一样要过，理由只写日志——请求早就回过了。
// 手动与定时共用的那一轮：同样的三道闸，理由进日志。
//
// 闸不是形式：一轮同步要开一条 TLS 会话（约 38 KB 内部堆），它和模型回合、
// 备份导出、上行流量分同一块内存。内存不够时"等下一拍"比"跑到一半失败"好——
// 失败会在表里留下"这一条动过"的假记录，下一轮就变成冲突。
void runOnce(const char* who) {
  if (!ready()) {
    logLine("%s sync skipped: no device token or no sync table", who);
    return;
  }
  if (AiClient::runBusy()) {
    logLine("%s sync skipped: a model turn is running", who);
    return;
  }
  const uint32_t waitMs = static_cast<uint32_t>(millis() - gWantSince);
  const uint32_t heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  if (heap < 45000) {
    logLine("%s sync skipped: heap %u B", who, static_cast<unsigned>(heap));
    return;
  }
  gRunning = true;
  Stats st;
  char why[96] = {0};
  const bool ok = run(&st, why, sizeof(why));
  gRunning = false;
  if (ok) {
    logLine("%s sync ok: pushed %d, pulled %d, deleted %d, conflicts %d (queued %lu ms)",
            who, st.pushed, st.pulled, st.deleted, st.conflicts,
            static_cast<unsigned long>(waitMs));
  } else {
    logLine("%s sync failed: %s", who, why[0] != '\0' ? why : "没给理由");
  }
}

bool due() {
  return !gRunning && (gWantRun || (gAutoMinutes && gAutoNextAt &&
                                   static_cast<int32_t>(millis() - gAutoNextAt) >= 0));
}

void poll() {
  if (gWantRun && !gRunning) {
    gWantRun = false;
    runOnce("manual");
    return;
  }
  if (gAutoMinutes == 0 || gAutoNextAt == 0) return;
  if (static_cast<int32_t>(millis() - gAutoNextAt) < 0) return;
  scheduleAuto();  // 先排下一轮：这一轮失败也不能让定时器停住
  if (!ready()) {
    logLine("auto sync skipped: no device token or no sync table");
    return;
  }
  runOnce("auto");
}

bool requestRun(char* why, size_t whyCap) {
  if (gRunning) {
    setWhy(why, whyCap, "上一轮同步还没跑完，等它跑完再说");
    return false;
  }
  if (gWantRun) {
    setWhy(why, whyCap, "已经排上一轮了，几秒后就开始");
    return false;
  }
  gWantRun = true;
  gWantSince = millis();
  logLine("manual sync queued");
  return true;
}

bool running() { return gRunning; }
bool queued() { return gWantRun; }

}  // namespace CloudSync
