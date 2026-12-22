#include <esp_attr.h>
#include "SyncStore.h"

#include <mbedtls/sha256.h>

#include <stdio.h>
#include <string.h>

#include "C5Link.h"
#include "CaptureLog.h"
#include "StorageService.h"

namespace {
// 导出/扫描要把每个对象的正文读一遍，中间只要有一次 flash 读等窗口等到看门狗
// 时限，整块板子就重启（2026-12-08 实测 abort 落在 fs_size，经 /api/sync/export
// 复现）。这期间让 SDIO 链路安静：上行晚几秒，比同步做到一半重启好。
struct LinkQuiet {
  LinkQuiet() { C5Link::instance().quiet(true); }
  ~LinkQuiet() { C5Link::instance().quiet(false); }
};


SemaphoreHandle_t gMutex = nullptr;
CaptureLog* gLog = nullptr;
// 96 条记录约 7.7 KB。放在 .bss 里就是直接从堆里拿走 7.7 KB——TLS 握手要
// 60 KB 连续堆，这笔钱不能出在内部 RAM 上。PSRAM 分配失败才退回 malloc。
sync_state_t* syncState() {
  static sync_state_t* table = nullptr;
  if (table == nullptr) {
    table = static_cast<sync_state_t*>(
        heap_caps_malloc(sizeof(sync_state_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (table == nullptr) table = static_cast<sync_state_t*>(malloc(sizeof(sync_state_t)));
    if (table != nullptr) sync_init(table);
  }
  return table;
}

// 导出/导入要一份"成品表"：192 条 × 80 字节 ≈ 15 KB。这曾经是函数里的局部变量，
// 96 条时 7.7 KB 勉强躺在 HTTP 任务的栈上；抬到 192 之后它把栈打穿了 ——
// 实测 `/api/sync/export` 不再回答，而 `/api/status` 回 `reset {"code":4,"why":"panic"}`。
// 和上面那张表一样放 PSRAM；导出与导入都拿着 Lock，所以两块可以共用一份。
sync_state_t* syncScratch() {
  static sync_state_t* table = nullptr;
  if (table == nullptr) {
    table = static_cast<sync_state_t*>(
        heap_caps_malloc(sizeof(sync_state_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (table == nullptr) table = static_cast<sync_state_t*>(malloc(sizeof(sync_state_t)));
    if (table != nullptr) sync_init(table);
  }
  return table;
}

#define gState (*syncState())
EXT_RAM_BSS_ATTR sync_queue_t gQueue;
bool gReady = false;
bool gLoaded = false;

constexpr const char* kStateName = "syncstate";  // 不在可同步白名单里
// 192 条记录 × 约 100 字节 + 头 ≈ 20 KB。16 KB 是 96 条时的尺寸，留着它会让
// saveLocked() 里 sync_serialize() 返回 0，于是**状态从来没被落盘**（而每次开机
// 都从表满开始）。40 KB 给 192 条留了余量，这块缓冲在 PSRAM。
constexpr size_t kStateMax = 40 * 1024;
constexpr const char* kBodiesMarker = "#BODIES\n";
// 用 sizeof 数，不手数："#BODIES\n" 是 8 个字节，手写成 9 的话比较时会多算上
// 终止符，于是永远找不到标记 —— 导出能写、导入读不回来，两边看起来都对。
constexpr size_t kBodiesMarkerLen = sizeof("#BODIES\n") - 1;
constexpr size_t kBlobMax = STORAGE_VALUE_MAX;
constexpr size_t kNameMax = STORAGE_NAME_MAX;

struct Lock {
  explicit Lock(uint32_t ticks = portMAX_DELAY) {
    held = gMutex != nullptr && xSemaphoreTakeRecursive(gMutex, ticks) == pdTRUE;
  }
  ~Lock() {
    if (held) xSemaphoreGiveRecursive(gMutex);
  }
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
  bool held = false;
};

void logLine(const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  gLog->add(CAP_HTTP, String("sync"), String("sync"), 0, String(buf), 0);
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

void setWhy(char* why, size_t cap, const char* text) { utf8Copy(why, cap, text); }

// 云端用 sha256 认"这份字节和那份字节是不是同一份"，所以板子也必须用同一个
// 函数：两边各算各的、算法不同的话，一次成功的同步会被下一轮读成"两边都改过"，
// 然后永远冲突下去。sha256 的 32 字节再折成 32 位（FNV-1a over the digest），
// 因为记录行里的 hash 字段是 32 位的；折叠不会让"同一份字节"变成两个值。
uint32_t hashOf(const char* data, size_t len) {
  unsigned char digest[32];
  mbedtls_sha256(reinterpret_cast<const unsigned char*>(data), len, digest, 0);
  uint32_t h = 2166136261u;  // 0 表示"没有这一条"，所以不用 0 当种子
  for (int i = 0; i < 32; ++i) {
    h ^= digest[i];
    h *= 16777619u;
  }
  return h;
}

// 板子没有 RTC：SNTP 之前 time() 是开机秒数。同步表记的 mtime 也用它，
// 所以这里和 WorkspaceStore 一样锚在固定纪元上。
uint32_t nowEpoch() {
  const time_t wall = time(nullptr);
  if (static_cast<long>(wall) >= 1600000000L) return static_cast<uint32_t>(wall);
  return 1600000000u + static_cast<uint32_t>(millis() / 1000u);
}

void base36(uint32_t value, char* out, size_t cap) {
  char tmp[16];
  size_t n = 0;
  do {
    const unsigned d = value % 36u;
    tmp[n++] = static_cast<char>(d < 10 ? '0' + d : 'a' + (d - 10));
    value /= 36u;
  } while (value != 0 && n + 1 < sizeof(tmp));
  size_t i = 0;
  while (n > 0 && i + 1 < cap) out[i++] = tmp[--n];
  out[i] = '\0';
}

// 冲突留档名：<原名>@conflict-<base36 mtime>。storage 名字上限 48，所以原名
// 按需截短——留档名短一点，好过写不进去。
constexpr const char* kArchiveMark = "@conflict-";

bool conflictName(const char* key, uint32_t mtime, char* out, size_t cap) {
  char stamp[16];
  base36(mtime, stamp, sizeof(stamp));
  const size_t suffix = 10 + strlen(stamp);  // "@conflict-"
  if (cap <= suffix + 1) return false;
  size_t keep = strlen(key);
  const size_t room = cap - suffix - 1;
  if (keep > room) {
    keep = room;
    // 别把 UTF-8 字符截成半个
    while (keep > 0 && (static_cast<unsigned char>(key[keep]) & 0xC0) == 0x80) --keep;
  }
  memcpy(out, key, keep);
  memcpy(out + keep, kArchiveMark, 10);
  memcpy(out + keep + 10, stamp, strlen(stamp));
  out[keep + suffix] = '\0';
  return true;
}

// scanLocked() 为了算哈希已经把每个可同步对象的正文读过一遍了，而导出紧接着
// 又要读同样的字节。在这块板子上多读一次就是多一次文件系统往返（一个对象约
// 140 ms，47 个对象就是 13 秒），所以扫描时把装得下的正文顺手留下。
//
// 只留 kBundleBodyMax 那么点：导出包本来就只有这么大，超过预算的那些对象在导出
// 时再读一遍——少见，而且总比让一次扫描吃掉几百 KB PSRAM 好。
struct BodyCache {
  PsramString text;
  uint32_t off[SYNC_MAX_RECORDS];
  uint32_t len[SYNC_MAX_RECORDS];
  bool have[SYNC_MAX_RECORDS];
  bool armed;
};

EXT_RAM_BSS_ATTR BodyCache gBodies = {{}, {0}, {0}, {false}, false};

void resetBodiesLocked() {
  gBodies.text.clear();
  memset(gBodies.off, 0, sizeof(gBodies.off));
  memset(gBodies.len, 0, sizeof(gBodies.len));
  memset(gBodies.have, 0, sizeof(gBodies.have));
}

void keepBodyLocked(int index, const PsramString& body) {
  if (index < 0 || index >= SYNC_MAX_RECORDS) return;
  if (gBodies.have[index]) return;
  if (gBodies.text.length() + body.length() > SyncStore::kBundleBodyMax + 1024) return;
  if (!gBodies.text.reserve(SyncStore::kBundleBodyMax + 2048)) return;
  const uint32_t off = static_cast<uint32_t>(gBodies.text.length());
  if (!gBodies.text.append(body.c_str(), body.length())) return;
  gBodies.off[index] = off;
  gBodies.len[index] = static_cast<uint32_t>(body.length());
  gBodies.have[index] = true;
}

// 读一个 storage 值到 PSRAM。storage_get 没有"先问大小"的接口，超了只回
// TOO_LARGE 且长度留 0，所以一次按 64 KB 要（PSRAM 里不心疼）。
bool readBlob(const char* name, PsramString* out) {
  out->clear();
  if (!out->reserve(kBlobMax + 1)) return false;
  size_t len = 0;
  const storage_status_t st =
      StorageService::instance().get(name, out->mutableData(), kBlobMax, &len);
  if (st == STORAGE_ERR_NOT_FOUND) return false;
  if (st != STORAGE_OK) return false;
  out->setLength(len);
  return true;
}

// storage 的 list 是 "name\nname\n"（每行没有 NUL），所以必须按换行切，
// 不能 strlen —— 这个坑 PageStore 和工作区都踩过。
bool nextName(const char* listing, size_t listed, size_t* pos, char* out, size_t cap) {
  while (*pos < listed) {
    const char* start = listing + *pos;
    const char* nl = static_cast<const char*>(memchr(start, '\n', listed - *pos));
    const size_t len = nl != nullptr ? static_cast<size_t>(nl - start) : listed - *pos;
    *pos += len + 1;
    if (len == 0 || len >= cap) continue;
    memcpy(out, start, len);
    out[len] = '\0';
    return true;
  }
  return false;
}

void saveLocked() {
  if (!gReady) return;
  PsramString text;
  if (!text.reserve(kStateMax)) return;
  const size_t len = sync_serialize(&gState, &gQueue, text.mutableData(), text.capacity());
  if (len == 0) return;
  StorageService::instance().put(kStateName, text.c_str(), len);
}

void loadLocked() {
  if (gLoaded) return;
  gLoaded = true;
  sync_init(&gState);
  sync_queue_init(&gQueue);
  if (!gReady) return;
  PsramString text;
  if (!readBlob(kStateName, &text)) return;  // 第一次上电：空表就是对的
  char why[SYNC_WHY_MAX] = {0};
  if (sync_parse(text.c_str(), text.length(), &gState, &gQueue, why, sizeof(why)) != SYNC_OK) {
    logLine("state unreadable (%s) - starting empty", why);
  }
}

// 扫一遍 storage，把本地这一侧的状态刷新到同步表里。
//
// 只有"内容和上次记的不一样"才推 local_mtime：文件系统没有可信的 mtime，
// 每次扫描都盖一个新时间戳，墓碑比较就永远判"刚刚改过"。
void scanLocked() {
  LinkQuiet linkQuiet;
  static bool seen[SYNC_MAX_RECORDS];
  memset(seen, 0, sizeof(seen));

  PsramString listing;
  if (listing.reserve(4096)) {
    size_t listed = 0;
    if (StorageService::instance().list(listing.mutableData(), listing.capacity(), &listed) ==
        STORAGE_OK) {
      size_t pos = 0;
      char name[kNameMax + 1];
      int fullWarned = 0;
      while (nextName(listing.c_str(), listed, &pos, name, sizeof(name))) {
    // 让出一拍：这一个循环是纯 flash 读取，中间没有阻塞点，而 IDLE0 正是靠
    // "被调度到"来喂任务看门狗的。2026-12-08 实测连读 74 个对象、17 秒没让出，
    // task_wdt 把整块板子 abort 掉。1 毫秒换不重启，值得。
    delay(1);
        const size_t nlen = strlen(name);
        if (!SyncStore::syncable(name, nlen)) continue;
        PsramString body;
        if (!readBlob(name, &body)) continue;
        const uint32_t hash = hashOf(body.c_str(), body.length());
        sync_record_t* r = sync_find(&gState, name, nlen);
        if (r == nullptr) {
          if (sync_upsert(&gState, name, nlen, &r) != SYNC_OK) {
            // 表满：这一条既不会被推上去，也不会被当成"云端多了一条"。悄悄跳过是最
            // 坏的——2026-12-08 实测板上 96/96 行、云端只有 47 个对象，而统计里写的
            // 是"同步成功"。所以至少说三句。
            if (fullWarned < 3) {
              logLine("sync table full (%u records) - %s has nowhere to go",
                      static_cast<unsigned>(SYNC_MAX_RECORDS), name);
              ++fullWarned;
            }
            continue;
          }
          r->local_hash = hash;
          r->local_mtime = nowEpoch();
          r->bytes = static_cast<uint32_t>(body.length());
          r->local_deleted = false;
        } else if (r->local_hash != hash) {
          r->local_hash = hash;
          r->local_mtime = nowEpoch();
          r->bytes = static_cast<uint32_t>(body.length());
          r->local_deleted = false;
        } else if (r->local_deleted) {
          r->local_deleted = false;  // 又写回来了
          r->local_mtime = nowEpoch();
        }
        if (r >= gState.items && r < gState.items + SYNC_MAX_RECORDS) {
          const int index = static_cast<int>(r - gState.items);
          seen[index] = true;
          // 导出要用同一份字节，别让它再读一次（见 BodyCache）。
          if (gBodies.armed) keepBodyLocked(index, body);
        }
      }
    }
  }

  // 表里有、盘上没有：本地删了。墓碑要留着，否则对面会把它"补"回来。
  const uint32_t now = nowEpoch();
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    sync_record_t* r = &gState.items[i];
    if (!r->used || seen[i]) continue;
    if (r->local_hash == 0 && r->local_deleted) continue;
    if (r->local_hash == 0) continue;
    r->local_hash = 0;
    r->local_deleted = true;
    // 删掉的东西没有体积：留档的 bytes 会让导出写出一份"承诺了正文却没有正文"
    // 的头，导入端当场就报长度对不上。
    r->bytes = 0;
    r->local_mtime = now;
    logLine("%s disappeared - tombstoned", r->key);
  }

  // 两边都删干净的记录该退休：墓碑已经推上去、云端也回执了，这一行再也没有信息。
  // 不退休的话表会只进不出——96 行满了以后新对象永远进不来（每一条都"表满"），
  // 而界面上显示的是"同步成功，跳过了 52 条"。全零就是"这一行空着"。
  int retired = 0;
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    sync_record_t* r = &gState.items[i];
    if (!r->used) continue;
    if (r->local_hash != 0 || !r->local_deleted) continue;
    if (r->remote_hash != 0 && !r->remote_deleted) continue;  // 云端还在：留着提醒对面
    memset(r, 0, sizeof(*r));
    ++retired;
  }
  if (retired > 0) {
    logLine("retired %d finished record(s); the table now has room", retired);
  }
}

// 数一数盘上有几份冲突存档。不进同步表，只报个数：存档是给人看的证据，
// 不是要同步的对象。
size_t countArchivesLocked() {
  PsramString listing;
  if (!listing.reserve(4096)) return 0;
  size_t listed = 0;
  if (StorageService::instance().list(listing.mutableData(), listing.capacity(), &listed) !=
      STORAGE_OK) {
    return 0;
  }
  size_t count = 0;
  size_t pos = 0;
  char name[kNameMax + 1];
  while (nextName(listing.c_str(), listed, &pos, name, sizeof(name))) {
    if (strstr(name, kArchiveMark) != nullptr) ++count;
  }
  return count;
}

}  // namespace

namespace SyncStore {

bool begin(CaptureLog* log) {
  gLog = log;
  if (gMutex == nullptr) gMutex = xSemaphoreCreateRecursiveMutex();
  gReady = StorageService::instance().mounted();
  if (!gReady) {
    logLine("no filesystem - sync stays in RAM");
  }
  return gReady;
}

bool ready() { return gReady; }

bool syncable(const char* name, size_t len) {
  if (name == nullptr || len == 0 || len > kNameMax) return false;
  // 带 @ 的名字是冲突存档，不是"一个东西"：它是某条记录的旧副本，靠记录名 +
  // 时间戳活着。把它当对象同步出去，对面会多出一条谁也没创建过的记录，
  // 再导回来又是新的冲突。真名字里不可能有 @（见 sync_name_ok 的字符集）。
  for (size_t i = 0; i < len; ++i) {
    if (name[i] == '@') return false;
  }
  // 会话、页面
  if (len > 5 && memcmp(name, "sess.", 5) == 0) return true;
  if (len > 5 && memcmp(name, "page.", 5) == 0) return true;
  // 工作区：索引、正文、版本清单。wst（应用令牌）不在里面，见头文件。
  if (len == 3 && memcmp(name, "wsp", 3) == 0) return true;
  if (len > 3 && memcmp(name, "wsb", 3) == 0) return true;
  if (len > 3 && memcmp(name, "wsm", 3) == 0) return true;
  // 知识库索引与分块
  if (len > 3 && memcmp(name, "kbi", 3) == 0) return true;
  if (len > 3 && memcmp(name, "kbc", 3) == 0) return true;
  // 应用自己的数据（不含令牌）
  if (len > 3 && memcmp(name, "wad", 3) == 0) return true;
  return false;
}

String statusJson(bool scan) {
  Lock lock;
  if (!lock.held) return F("{\"ok\":false,\"message\":\"同步表忙\"}");
  loadLocked();
  if (scan) scanLocked();

  uint32_t bytes = 0;
  int live = 0;
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    if (!gState.items[i].used) continue;
    ++live;
    bytes += gState.items[i].bytes;
  }

  String out;
  out.reserve(320);
  out += F("{\"ok\":true,\"ready\":");
  out += gReady ? "true" : "false";
  out += F(",\"records\":");
  out += live;
  out += F(",\"bytes\":");
  out += bytes;
  out += F(",\"queued\":");
  out += static_cast<unsigned>(sync_queue_pending(&gQueue));
  out += F(",\"lastSync\":");
  out += gState.last_sync;
  out += F(",\"maxRecords\":");
  out += SYNC_MAX_RECORDS;
  out += F(",\"maxBytes\":");
  out += SYNC_TOTAL_BYTES;
  out += F(",\"budget\":");
  out += static_cast<unsigned>(kBundleBodyMax);
  // 冲突存档数：存档不进同步表（见 syncable），但用户必须知道它们存在，
  // 否则一份被改名留档的旧副本就永远看不见了。
  out += F(",\"conflicts\":");
  out += static_cast<unsigned>(countArchivesLocked());
  out += F(",\"scanned\":");
  out += scan ? "true" : "false";
  out += F(",\"server\":\"none\"");
  out += F("}");

  // 只有真扫过才值得落盘：没扫就写一遍，等于把"我什么都不知道"记成答案。
  if (scan) saveLocked();
  return out;
}

bool exportBundle(PsramString* out, size_t* records, size_t* leftOut, char* why, size_t whyCap) {
  LinkQuiet linkQuiet;
  if (out == nullptr) {
    setWhy(why, whyCap, "没有地方放这份包");
    return false;
  }
  Lock lock;
  if (!lock.held) {
    setWhy(why, whyCap, "同步表忙");
    return false;
  }
  loadLocked();
  resetBodiesLocked();
  gBodies.armed = true;
  scanLocked();
  gBodies.armed = false;

  // 两段式，顺序和直觉相反：先把正文装好，再按"真正装进去的那些"写状态头。
  //
  // 反过来写（先写头、再逐条append正文）第一次实现就是那样，问题是头一旦写出去
  // 就改不了了：某条正文读不出来、或者长度和记录对不上时只能跳过，于是包里
  // 出现了"头上有 162 字节、后面没有"的记录，导入端从那里开始全部错位。
  // 导出要么完整，要么少一条并说清楚少了几条 —— 不能写出一个自己都读不回来的包。
  // 15 KB 的成品表不进栈（见 syncScratch 的注释）。
  sync_state_t* pick = syncScratch();
  if (pick == nullptr) {
    setWhy(why, whyCap, "PSRAM 不够放这份包");
    return false;
  }
  sync_init(pick);
  PsramString bodies;
  if (!bodies.reserve(kBundleBodyMax + 1024)) {
    setWhy(why, whyCap, "PSRAM 不够放这份包");
    return false;
  }
  size_t count = 0;
  size_t bodyBytes = 0;
  size_t skipped = 0;
  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    // 让出一拍：这一个循环是纯 flash 读取，中间没有阻塞点，而 IDLE0 正是靠
    // "被调度到"来喂任务看门狗的。2026-12-08 实测连读 74 个对象、17 秒没让出，
    // task_wdt 把整块板子 abort 掉。1 毫秒换不重启，值得。
    delay(1);
    const sync_record_t* r = &gState.items[i];
    if (!r->used) continue;
    if (r->local_hash == 0 && !r->local_deleted) continue;

    if (r->local_hash == 0) {
      // 墓碑：只带"删过"这件事，没有正文，所以占 0 字节。
      sync_record_t* slot = &pick->items[pick->count];
      *slot = *r;
      slot->bytes = 0;
      ++pick->count;
      ++count;
      continue;
    }

    // 扫描时已经读过的正文直接用；装不下的那种才再读一次。
    PsramString fresh;
    const char* body = nullptr;
    size_t bodyLen = 0;
    const int index = static_cast<int>(r - gState.items);
    if (index >= 0 && index < SYNC_MAX_RECORDS && gBodies.have[index]) {
      body = gBodies.text.c_str() + gBodies.off[index];
      bodyLen = gBodies.len[index];
    } else {
      if (!readBlob(r->key, &fresh)) {
        logLine("%s unreadable while exporting - left out", r->key);
        ++skipped;
        continue;
      }
      body = fresh.c_str();
      bodyLen = fresh.length();
    }
    if (bodyLen != r->bytes) {
      // 扫过之后被删/被改：如实少带这一条，不要带一段空正文冒充原文。
      logLine("%s changed while exporting (%u != %u) - left out", r->key,
              (unsigned)bodyLen, (unsigned)r->bytes);
      ++skipped;
      continue;
    }
    if (bodyBytes + bodyLen > kBundleBodyMax || !bodies.append(body, bodyLen)) {
      // Say which one and why: a bundle that quietly holds 73 of 74 objects is a
      // bundle that reads as complete.
      logLine("%s does not fit in one bundle (%u B, %u of %u B used) - left out", r->key,
              (unsigned)bodyLen, (unsigned)bodyBytes, (unsigned)kBundleBodyMax);
      ++skipped;
      continue;
    }
    sync_record_t* slot = &pick->items[pick->count];
    *slot = *r;
    slot->bytes = static_cast<uint32_t>(bodyLen);
    ++pick->count;
    bodyBytes += bodyLen;
    ++count;
  }

  PsramString header;
  if (!header.reserve(kStateMax) || !out->reserve(header.capacity())) {
    setWhy(why, whyCap, "PSRAM 不够放这份包");
    return false;
  }
  const size_t headerLen = sync_serialize(pick, nullptr, header.mutableData(), header.capacity());
  if (headerLen == 0) {
    setWhy(why, whyCap, "状态头写不出来");
    return false;
  }
  header.setLength(headerLen);

  out->clear();
  if (!out->append(header.c_str(), headerLen) || !out->append(kBodiesMarker) ||
      !out->append(bodies.c_str(), bodies.length())) {
    setWhy(why, whyCap, "PSRAM 不够放这份包");
    return false;
  }

  // 导出不算同步：last_sync 说的是"上次把别人的包应用到本机是什么时候"，
  // 拿它当"上次导出"用，界面就会报一个从没发生过的同步。
  saveLocked();
  if (records != nullptr) *records = count;
  if (leftOut != nullptr) *leftOut = skipped;
  return true;
}

// ---- 云端那一半 -----------------------------------------------------------
namespace {
// 四条 note* 共用的收尾：把某条记录改成"两边一样"，然后落盘。
bool settleLocked(const char* key, size_t keyLen, uint32_t hash, uint32_t version, uint32_t mtime,
                  uint32_t bytes, bool localDeleted, bool remoteDeleted) {
  sync_record_t* r = sync_find(&gState, key, keyLen);
  if (r == NULL) {
    if (sync_upsert(&gState, key, keyLen, &r) != SYNC_OK) return false;
  }
  r->local_hash = localDeleted ? 0 : hash;
  r->remote_hash = remoteDeleted ? 0 : hash;
  // base_hash 就是"两边都同意的那一版"：同步完成之后它必须跟着走，否则下一次
  // 会把一次成功的写入记成冲突。
  r->base_hash = (localDeleted || remoteDeleted) ? 0 : hash;
  r->remote_version = version;
  r->local_mtime = localDeleted ? r->local_mtime : mtime;
  r->remote_mtime = mtime;
  r->bytes = remoteDeleted ? 0 : bytes;
  r->local_deleted = localDeleted;
  r->remote_deleted = remoteDeleted;
  gState.last_sync = nowEpoch();
  saveLocked();
  return true;
}
}  // namespace

bool rescan() {
  if (!gReady) return false;
  Lock lock;
  if (!lock.held) return false;
  loadLocked();
  scanLocked();
  saveLocked();
  return true;
}

const sync_state_t* snapshot() {
  if (!gReady) return NULL;
  Lock lock;
  if (!lock.held) return NULL;
  loadLocked();
  return &gState;
}

bool readObject(const char* key, PsramString* out) {
  if (!gReady || key == NULL || out == NULL) return false;
  if (!syncable(key, strlen(key))) return false;
  return readBlob(key, out);
}

bool eraseObject(const char* key) {
  if (!gReady || key == NULL) return false;
  Lock lock;
  if (!lock.held) return false;
  loadLocked();
  StorageService::instance().erase(key);
  sync_record_t* r = sync_find(&gState, key, strlen(key));
  if (r != NULL) {
    r->local_hash = 0;
    r->local_deleted = true;
    r->bytes = 0;
    r->local_mtime = nowEpoch();
  }
  saveLocked();
  return true;
}

bool notePulled(const char* key, const char* data, size_t len, uint32_t hash, int32_t version,
                uint32_t mtime) {
  if (!gReady || key == NULL || data == NULL) return false;
  const size_t keyLen = strlen(key);
  if (!syncable(key, keyLen)) return false;
  Lock lock;
  if (!lock.held) return false;
  loadLocked();
  if (StorageService::instance().put(key, data, len) != STORAGE_OK) return false;
  return settleLocked(key, keyLen, hash, (uint32_t)(version < 0 ? 0 : version), mtime,
                      (uint32_t)len, false, false);
}

bool notePushed(const char* key, uint32_t hash, uint32_t bytes, int32_t version, uint32_t mtime) {
  if (!gReady || key == NULL) return false;
  Lock lock;
  if (!lock.held) return false;
  loadLocked();
  return settleLocked(key, strlen(key), hash, (uint32_t)(version < 0 ? 0 : version), mtime, bytes,
                      false, false);
}

bool noteRemoteDeleted(const char* key, int32_t version, uint32_t mtime) {
  if (!gReady || key == NULL) return false;
  const size_t keyLen = strlen(key);
  Lock lock;
  if (!lock.held) return false;
  loadLocked();
  // 云端说这条没了：本地那份也没了意义。删掉正文，留墓碑，这样下一次同步不会
  // 把本地这份"看起来还在的东西"当成新改动又推上去。
  StorageService::instance().erase(key);
  return settleLocked(key, keyLen, 0, (uint32_t)(version < 0 ? 0 : version), mtime, 0, true, true);
}

bool notePushedDeleted(const char* key, int32_t version, uint32_t mtime) {
  if (!gReady || key == NULL) return false;
  Lock lock;
  if (!lock.held) return false;
  loadLocked();
  return settleLocked(key, strlen(key), 0, (uint32_t)(version < 0 ? 0 : version), mtime, 0, true,
                      true);
}

bool importBundle(const char* text, size_t len, size_t* applied, size_t* conflicts, size_t* queued,
                  size_t* skipped, char* why, size_t whyCap) {
  if (applied != nullptr) *applied = 0;
  if (conflicts != nullptr) *conflicts = 0;
  if (queued != nullptr) *queued = 0;
  if (skipped != nullptr) *skipped = 0;
  if (text == nullptr || len == 0) {
    setWhy(why, whyCap, "包是空的");
    return false;
  }

  // 状态头和正文的分界：第一个 "#BODIES\n"。状态头里只有 S1| 和 R| 行，
  // 记录名限定在 [a-z0-9._-]，所以这个标记不可能出现在头里。
  const char* marker = nullptr;
  for (size_t i = 0; i + kBodiesMarkerLen <= len; ++i) {
    if (memcmp(text + i, kBodiesMarker, kBodiesMarkerLen) == 0) {
      marker = text + i;
      break;
    }
  }
  if (marker == nullptr) {
    setWhy(why, whyCap, "这份包没有正文分界（不是 sync 导出的？）");
    return false;
  }
  const size_t headerLen = static_cast<size_t>(marker - text);

  sync_state_t* incoming = syncScratch();
  sync_queue_t incomingQueue;
  if (incoming == nullptr) {
    setWhy(why, whyCap, "PSRAM 不够放这份包");
    return false;
  }
  sync_init(incoming);
  sync_queue_init(&incomingQueue);
  char parseWhy[SYNC_WHY_MAX] = {0};
  if (sync_parse(text, headerLen, incoming, &incomingQueue, parseWhy, sizeof(parseWhy)) !=
      SYNC_OK) {
    setWhy(why, whyCap, parseWhy[0] != '\0' ? parseWhy : "包里的状态头读不出来");
    return false;
  }

  // 先把正文长度整体核对一遍，一个字节都还没改。半份导入比拒绝更危险：
  // 用户看到"导入成功"，却发现有一部分数据没进来，而且没法知道是哪部分。
  {
    size_t check = headerLen + kBodiesMarkerLen;
    if (check > len) {
      setWhy(why, whyCap, "包里的正文长度和记录对不上");
      return false;
    }
    for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
      const sync_record_t* remote = &incoming->items[i];
      if (!remote->used) continue;
      if (remote->bytes > len - check) {
        setWhy(why, whyCap, "包里的正文长度和记录对不上");
        return false;
      }
      check += remote->bytes;
    }
  }

  Lock lock;
  if (!lock.held) {
    setWhy(why, whyCap, "同步表忙");
    return false;
  }
  loadLocked();
  // 决定之前必须重新扫一遍本地：表里存的 local_hash 是上次导出时的样子，
  // 而用户可能在导出之后改过。拿旧画像去比，改过的那一条会"打平"成 SKIP，
  // 于是导入看起来成功、实际什么也没发生 —— 正是这张表最该抓住的情况。
  scanLocked();

  size_t pos = headerLen + kBodiesMarkerLen;
  size_t nApplied = 0;
  size_t nConflicts = 0;
  size_t nQueued = 0;
  size_t nSkipped = 0;

  for (int i = 0; i < SYNC_MAX_RECORDS; ++i) {
    const sync_record_t* remote = &incoming->items[i];
    if (!remote->used) continue;

    const char* body = text + pos;
    if (remote->bytes > len - pos) {
      setWhy(why, whyCap, "包里的正文长度和记录对不上");
      return false;
    }
    pos += remote->bytes;

    sync_record_t* local = sync_find(&gState, remote->key, strlen(remote->key));
    if (local == nullptr) {
      if (sync_upsert(&gState, remote->key, strlen(remote->key), &local) != SYNC_OK) {
        setWhy(why, whyCap, "同步表满了，这一条进不来");
        return false;
      }
    }

    // 从本机看：对面那份就是 remote。
    local->remote_hash = remote->local_hash;
    local->remote_mtime = remote->local_mtime;
    local->remote_deleted = remote->local_deleted;
    if (remote->bytes > 0) local->bytes = remote->bytes;

    const sync_action_t action = sync_decide(local);
    switch (action) {
      case SYNC_PULL: {
        if (StorageService::instance().put(local->key, body, remote->bytes) != STORAGE_OK) {
          setWhy(why, whyCap, "正文写不进 flash");
          return false;
        }
        local->local_hash = remote->local_hash;
        local->local_mtime = remote->local_mtime;
        local->local_deleted = false;
        local->base_hash = local->local_hash;
        ++nApplied;
        break;
      }
      case SYNC_CONFLICT: {
        // 两边都改过：本机这份留着，对面那份改名留档。不选边，因为选错一次
        // 就是一位用户的劳动成果没了。
        char name[kNameMax + 1];
        if (conflictName(local->key, local->remote_mtime, name, sizeof(name))) {
          if (StorageService::instance().put(name, body, remote->bytes) == STORAGE_OK) {
            logLine("%s conflicted - kept as %s", local->key, name);
          } else {
            setWhy(why, whyCap, "冲突存档写不进 flash");
            return false;
          }
        }
        sync_queue_add(&gQueue, SYNC_OP_PUSH, local->key, strlen(local->key), local->local_hash);
        // 这份远端已经留档了：把它记成"见过的版本"，否则同一份包再导一次会
        // 再留一份档，用户看到的冲突数会随着重试次数一直涨。记成 base 之后，
        // 同一份包再来是 PUSH（本机这份要发出去），远端真又改了才会再冲突。
        local->base_hash = local->remote_hash;
        ++nConflicts;
        break;
      }
      case SYNC_PUSH:
        // 本机这份是新的：排进队列，下一次导出会把它带走。
        sync_queue_add(&gQueue, SYNC_OP_PUSH, local->key, strlen(local->key), local->local_hash);
        ++nQueued;
        break;
      case SYNC_DELETE_LOCAL: {
        StorageService::instance().erase(local->key);
        local->local_hash = 0;
        local->local_deleted = true;
        local->local_mtime = remote->local_mtime;
        local->base_hash = 0;
        ++nApplied;
        break;
      }
      case SYNC_DELETE_REMOTE:
        // 对面还在，本机已经删了：这个删除要随下一份包走。
        sync_queue_add(&gQueue, SYNC_OP_DELETE_REMOTE, local->key, strlen(local->key), 0);
        ++nQueued;
        break;
      case SYNC_SKIP:
      default:
        if (local->local_hash != 0 && local->local_hash == local->remote_hash) {
          local->base_hash = local->local_hash;  // 收敛：这就是"上次同步时"的样子
        }
        ++nSkipped;
        break;
    }
  }

  gState.last_sync = nowEpoch();
  saveLocked();
  logLine("import: %u applied, %u conflicted, %u queued, %u skipped", (unsigned)nApplied,
          (unsigned)nConflicts, (unsigned)nQueued, (unsigned)nSkipped);

  if (applied != nullptr) *applied = nApplied;
  if (conflicts != nullptr) *conflicts = nConflicts;
  if (queued != nullptr) *queued = nQueued;
  if (skipped != nullptr) *skipped = nSkipped;
  return true;
}

}  // namespace SyncStore
