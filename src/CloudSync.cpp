#include "CloudSync.h"

#include <mbedtls/sha256.h>
#include <string.h>
#include <time.h>

#include "BackupStore.h"
#include "AiClient.h"
#include "Cloud.h"
#include "Config.h"
#include "PsramString.h"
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

void logLine(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (gLog != nullptr) gLog->add(CAP_HTTP, "cloud", "sync", 0, buf, strlen(buf));
  Serial.printf("[cloud] %s\n", buf);
}

void setWhy(char* why, size_t cap, const char* text) {
  if (why == nullptr || cap == 0) return;
  snprintf(why, cap, "%s", text == nullptr ? "" : text);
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
  if (ESP.getFreeHeap() < 45000) {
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
  json += gLastWhy;
  json += F("\"}}");
  return json;
}

void begin(CaptureLog* log) { gLog = log; }
}  // namespace CloudSync
