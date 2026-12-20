#include "BackupStore.h"

#include "NativeText.h"
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "C5Link.h"
#include "CaptureLog.h"
#include "KnowledgeStore.h"
#include "StorageService.h"
#include "WorkflowStore.h"
#include "WorkspaceStore.h"
#include "backup_core.h"

namespace BackupStore {
// 导出一份备份要把每个对象从头读一遍，中间只要有一次 flash 读等窗口等到
// 看门狗时限，整块板子就重启（2026-12-08 实测 abort 落在 fs_size）。这期间
// 让链路安静下来：上行晚几秒，比备份做到一半重启好。
struct LinkQuiet {
  LinkQuiet() { C5Link::instance().quiet(true); }
  ~LinkQuiet() { C5Link::instance().quiet(false); }
};

namespace {

constexpr size_t kLockWaitMs = 6000;
constexpr size_t kListingMax = 24 * 1024;
// 一份包最多收 96 KB：导出走 out.raw 不占内部堆，上传按 48 KB 分段。
// 更大的数据量是同步通道（6.2）的事，不让"备份"长成第二个同步。
constexpr size_t kBundleMax = 96 * 1024;

bool gReady = false;
CaptureLog* gLog = nullptr;
SemaphoreHandle_t gLock = nullptr;

// 三份缓冲都放 PSRAM：内部堆只剩几十 KB，一份包能整块把它拿走。
// 导出用两块轮换：响应是在路由返回之后由 HTTP 任务写出去的，
// 如果只有一块，紧跟着的第二次导出会把还没传完的正文改掉。
PsramString gBundle[2];
uint8_t gBundleNext = 0;
PsramString gUpload;   // 上传中的包

// 捕获日志会把"同一个 kind+host+peer"的连续条目合并成一行（CaptureLog.cpp 的
// CAPTURE_DEDUPE_MS 逻辑）。备份导出时每条 left out 都是同一个 host/peer，于是十几条
// 原因被压成一条、最后还被 summary 覆盖——诊断信息就此消失。让对象名做 peer，
// 每一行就都能留下来。
void logObject(const char* name, const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[160];
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  gLog->add(CAP_HTTP, String("backup"), String(name), 0, String(buf), 0);
}

void logLine(const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[160];
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  gLog->add(CAP_HTTP, String("backup"), String("store"), 0, String(buf), 0);
}

class Lock {
 public:
  Lock() {
    if (gLock != nullptr) held_ = xSemaphoreTakeRecursive(gLock, pdMS_TO_TICKS(kLockWaitMs)) == pdTRUE;
  }
  ~Lock() {
    if (held_) xSemaphoreGiveRecursive(gLock);
  }
  bool held() const { return held_; }

 private:
  bool held_ = false;
};

void setWhy(char* why, size_t cap, const char* text) {
  if (why == nullptr || cap == 0) return;
  std::snprintf(why, cap, "%s", text != nullptr ? text : "");
}

bool prefix(const char* name, size_t len, const char* want) {
  const size_t n = std::strlen(want);
  return len >= n && std::memcmp(name, want, n) == 0;
}

// StorageService::list() 写的是 "a\nb\n"，行尾没有 NUL：
// 用 strlen 会把后面所有行当成一个名字（PageStore 与 WorkspaceStore 都栽过）。
bool nextName(const char* listing, size_t listed, size_t* pos, char* out, size_t cap) {
  if (listing == nullptr || pos == nullptr || out == nullptr || cap == 0) return false;
  if (*pos >= listed) return false;
  const char* line = listing + *pos;
  const char* nl = static_cast<const char*>(std::memchr(line, '\n', listed - *pos));
  const size_t len = nl != nullptr ? static_cast<size_t>(nl - line) : listed - *pos;
  *pos += len + (nl != nullptr ? 1u : 0u);
  if (len == 0 || len >= cap) return true;  // 空行与超长名字跳过，继续往下
  std::memcpy(out, line, len);
  out[len] = '\0';
  return true;
}

uint32_t nowEpoch() {
  const time_t t = time(nullptr);
  if (t >= 1600000000L) return static_cast<uint32_t>(t);
  return 1600000000u + static_cast<uint32_t>(millis() / 1000u);
}

// 索引类对象：它们指向别的东西，所以最后写。
bool isIndexName(const char* name, size_t len) {
  if (len == 3 && std::memcmp(name, "wsp", 3) == 0) return true;
  if (len == 7 && std::memcmp(name, "wfstate", 7) == 0) return true;
  if (prefix(name, len, "kbi")) return true;  // 知识库索引：正文是 kbc*
  return false;
}

char* allocValue() {
  char* p = static_cast<char*>(heap_caps_malloc(BK_VALUE_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (p == nullptr) p = static_cast<char*>(malloc(BK_VALUE_MAX));
  return p;
}

}  // namespace

bool begin(CaptureLog* log) {
  gLog = log;
  if (gLock == nullptr) gLock = xSemaphoreCreateRecursiveMutex();
  gReady = StorageService::instance().mounted();
  if (gReady) {
    logLine("ready: pages, sessions, workspaces, knowledge and workflows are all covered");
  }
  return gReady;
}

bool ready() { return gReady; }

bool backupable(const char* name, size_t len) {
  if (name == nullptr || len == 0 || len >= BK_NAME_MAX) return false;
  if (prefix(name, len, "syncstate")) return false;  // 远端画像，恢复它等于说谎
  if (prefix(name, len, "page.")) return true;
  if (prefix(name, len, "sess.")) return true;
  if (prefix(name, len, "wsp")) return true;
  if (prefix(name, len, "wsb")) return true;
  if (prefix(name, len, "wsm")) return true;
  if (prefix(name, len, "wst")) return true;
  if (prefix(name, len, "wad")) return true;
  if (prefix(name, len, "kbi")) return true;
  if (prefix(name, len, "kbc")) return true;
  if (prefix(name, len, "wfp")) return true;
  if (prefix(name, len, "wfstate")) return true;
  return false;
}

const char* exportBundle(size_t* len, size_t* entries, size_t* leftOut, char* why, size_t whyCap) {
  LinkQuiet linkQuiet;
  if (entries != nullptr) *entries = 0;
  if (leftOut != nullptr) *leftOut = 0;
  if (len != nullptr) *len = 0;
  if (!gReady) {
    setWhy(why, whyCap, "存储没挂上，没什么可备份的");
    return nullptr;
  }
  Lock lock;
  if (!lock.held()) {
    setWhy(why, whyCap, "存储忙，稍后再试");
    return nullptr;
  }

  char* listing = static_cast<char*>(malloc(kListingMax));
  char* body = allocValue();
  if (listing == nullptr || body == nullptr) {
    free(listing);
    free(body);
    setWhy(why, whyCap, "内存不够读一遍存储");
    return nullptr;
  }
  size_t listed = 0;
  const uint32_t tList0 = millis();
  if (StorageService::instance().list(listing, kListingMax, &listed) != STORAGE_OK) {
    free(listing);
    free(body);
    setWhy(why, whyCap, "读不到文件清单");
    return nullptr;
  }

  const uint32_t tListMs = millis() - tList0;
  uint32_t tGetMs = 0;
  uint32_t tYieldMs = 0;

  // 128 条记录的档案约 9 KB：HTTP 任务栈只有 20 KB，而且这里还要放 16 KB 的读缓冲。
  bk_archive_t* archivePtr = static_cast<bk_archive_t*>(
      heap_caps_malloc(sizeof(bk_archive_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (archivePtr == nullptr) archivePtr = static_cast<bk_archive_t*>(malloc(sizeof(bk_archive_t)));
  if (archivePtr == nullptr) {
    free(listing);
    free(body);
    setWhy(why, whyCap, "内存不够放下这份清单");
    return nullptr;
  }
  bk_archive_t& archive = *archivePtr;
  struct ArchiveGuard {
    bk_archive_t* ptr;
    ~ArchiveGuard() { free(ptr); }
  } guard{archivePtr};
  bk_init(&archive);
  archive.created = nowEpoch();
  std::snprintf(archive.board, sizeof(archive.board), "%s", "esp32-s3");

  // 正文按加入顺序堆在一块 PSRAM 里，偏移量另记：bk_serialize 需要同时看到全部正文。
  PsramString bodies;
  uint32_t offs[BK_MAX_ENTRIES];
  uint32_t lens[BK_MAX_ENTRIES];
  size_t skipped = 0;
  char name[BK_NAME_MAX];
  // 两遍走同一份名单：先正文、后索引（索引指向前面的东西，恢复时要最后写才一致）。
  // 第二遍一定有位置：第一遍在表里给索引留出 kIndexReserve 格。2026-12-12 实测这块
  // 板子有 137 个可备份对象、表只有 128 格，先被挤掉的正是 `wsp` —— 一份"成功"的
  // 备份里没有项目索引，而调用方只能从 X-Backup-Left-Out 看出少了东西。
  // 栈上三张表（offs/lens/values 各 256 项，共 3 KB）随 BK_MAX_ENTRIES 一起长大，
  // 2026-12-12 在同一份固件上连打四次导出、全部 0.4 s 返回，没有溢出迹象。
  constexpr size_t kIndexReserve = 24;
  size_t droppedForReserve = 0;
  for (int pass = 0; pass < 2; ++pass) {
    size_t pos = 0;
    while (nextName(listing, listed, &pos, name, sizeof(name))) {
      // 让出一拍：这一个循环是纯 flash 读取，中间没有阻塞点，而 IDLE0 正是靠
      // "被调度到"来喂任务看门狗的。2026-12-08 实测连读 74 个对象、17 秒没让出，
      // task_wdt 把整块板子 abort 掉。1 毫秒换不重启，值得。
      const uint32_t ty = millis();
      delay(1);
      tYieldMs += millis() - ty;
      const size_t nameLen = std::strlen(name);
      if (nameLen == 0 || !backupable(name, nameLen)) continue;
      if (isIndexName(name, nameLen) != (pass == 1)) continue;
      if (pass == 0 && archive.count >= BK_MAX_ENTRIES - kIndexReserve) {
        // 名额留给索引。这一条不是"读不出来"，是"这份包装不下这么多东西"。
        ++droppedForReserve;
        continue;
      }
      size_t got = 0;
      const uint32_t tg = millis();
      const storage_status_t read = StorageService::instance().get(name, body, BK_VALUE_MAX, &got);
      tGetMs += millis() - tg;
      if (read == STORAGE_ERR_NOT_FOUND) {
        // 列名单和读正文之间被删掉了（工作区回收、同步墓碑、探针删项目都会这样）。
        // 这不是"这一份备份漏了东西"，是"这个东西已经不存在了"——混在一起数会
        // 让一个正常的导出看起来像残缺的导出。
        continue;
      }
      if (read != STORAGE_OK || got > BK_VALUE_MAX) {
        ++skipped;
        logObject(name, "left out (unreadable or over %u B)", static_cast<unsigned>(BK_VALUE_MAX));
        continue;
      }
      if (bodies.length() + got > kBundleMax) {
        ++skipped;  // 装不下了，剩下的都算没进这份包
        logObject(name, "left out (%u B over budget)", static_cast<unsigned>(got));
        continue;
      }
      bk_status_t add = BK_OK;
      if (!bk_entry_add(&archive, name, nameLen, static_cast<uint32_t>(got), bk_hash(body, got), 0, &add)) {
        ++skipped;
        logObject(name, "left out (name or table refused it: %s)", bk_status_name(add));
        continue;
      }
      offs[archive.count - 1] = static_cast<uint32_t>(bodies.length());
      lens[archive.count - 1] = static_cast<uint32_t>(got);
      bodies.append(body, got);
    }
  }
  if (droppedForReserve > 0) {
    // 一次说清，不逐条刷日志：日志环只有 64 条，137 行会把现场挤掉。
    skipped += droppedForReserve;
    logObject("(table)", "left out (%u entries: the table keeps %u slots for the indexes)",
              static_cast<unsigned>(droppedForReserve), static_cast<unsigned>(kIndexReserve));
  }
  free(listing);
  free(body);
  if (leftOut != nullptr) *leftOut = skipped;
  if (entries != nullptr) *entries = archive.count;

  if (len == nullptr) {  // 只是问大小
    return nullptr;
  }

  // 指针只能等正文全部落定之后再取：中途 append 会搬家。
  const char* values[BK_MAX_ENTRIES];
  for (uint16_t i = 0; i < archive.count; ++i) values[i] = bodies.data() + offs[i];

  PsramString& target = gBundle[gBundleNext];
  gBundleNext = static_cast<uint8_t>(1 - gBundleNext);
  if (!target.reserve(kBundleMax + 4 * 1024)) {
    setWhy(why, whyCap, "拼不出这么大的缓冲");
    return nullptr;
  }
  const size_t written = bk_serialize(&archive, values, lens, target.mutableData(), target.capacity());
  if (written == 0) {
    setWhy(why, whyCap, "打包失败（正文和记录对不上？）");
    return nullptr;
  }
  target.setLength(written);
  logLine("export: %u entries, %u bytes, %u left out", static_cast<unsigned>(archive.count),
          static_cast<unsigned>(written), static_cast<unsigned>(skipped));
  logLine("export timing: list %u ms, get %u ms, yield %u ms (%u entries)",
          static_cast<unsigned>(tListMs), static_cast<unsigned>(tGetMs),
          static_cast<unsigned>(tYieldMs), static_cast<unsigned>(archive.count));
  *len = written;
  return target.data();
}

bool uploadAppend(const char* data, size_t len, size_t ofs, size_t* filled, char* why, size_t whyCap) {
  if (data == nullptr || len == 0) {
    setWhy(why, whyCap, "这段是空的");
    return false;
  }
  Lock lock;
  if (!lock.held()) {
    setWhy(why, whyCap, "存储忙，稍后再试");
    return false;
  }
  if (ofs == 0) {  // 从头开始：上一包作废
    gUpload.clear();
  } else if (ofs != gUpload.length()) {
    setWhy(why, whyCap, "分段顺序不对：接着上次的位置往上写");
    return false;
  }
  if (gUpload.length() + len > kBundleMax) {
    setWhy(why, whyCap, "包太大了（最多 96 KB），分两次恢复");
    return false;
  }
  if (!gUpload.append(data, len)) {
    setWhy(why, whyCap, "内存不够接下这一段");
    return false;
  }
  if (filled != nullptr) *filled = gUpload.length();
  return true;
}

size_t uploadSize() { return gUpload.length(); }

void uploadCancel() {
  gUpload.clear();
  gUpload.truncate(0);
}

bool apply(bool dryRun, size_t* added, size_t* overwritten, size_t* skipped, size_t* refused, char* why,
           size_t whyCap) {
  LinkQuiet linkQuiet;
  if (added != nullptr) *added = 0;
  if (overwritten != nullptr) *overwritten = 0;
  if (skipped != nullptr) *skipped = 0;
  if (refused != nullptr) *refused = 0;
  if (!gReady) {
    setWhy(why, whyCap, "存储没挂上");
    return false;
  }
  if (gUpload.length() == 0) {
    setWhy(why, whyCap, "还没有上传任何包");
    return false;
  }

  // 校验在锁外做：parsing 不碰 flash，失败时一个字都没写过。
  // 128 条记录的档案加 128 条计划约 16 KB：HTTP 任务栈只有 20 KB，放栈上会撞栈底。
  bk_archive_t* archivePtr = static_cast<bk_archive_t*>(
      heap_caps_malloc(sizeof(bk_archive_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (archivePtr == nullptr) archivePtr = static_cast<bk_archive_t*>(malloc(sizeof(bk_archive_t)));
  if (archivePtr == nullptr) {
    setWhy(why, whyCap, "内存不够放下这份包");
    return false;
  }
  struct ApplyGuard {
    bk_archive_t* archive;
    void* steps;
    ~ApplyGuard() {
      free(archive);
      free(steps);
    }
  } guard{archivePtr, nullptr};
  bk_archive_t& archive = *archivePtr;
  char parseWhy[BK_WHY_MAX];
  parseWhy[0] = '\0';
  const bk_status_t parsed = bk_parse(gUpload.data(), gUpload.length(), &archive, parseWhy, sizeof(parseWhy));
  if (parsed != BK_OK) {
    setWhy(why, whyCap, parseWhy[0] != '\0' ? parseWhy : bk_status_text(parsed));
    logLine("apply refused: %s", bk_status_name(parsed));
    return false;
  }

  Lock lock;
  if (!lock.held()) {
    setWhy(why, whyCap, "存储忙，稍后再试");
    return false;
  }

  char* body = allocValue();
  if (body == nullptr) {
    setWhy(why, whyCap, "内存不够比对现有内容");
    return false;
  }

  bk_plan_t plan;
  bk_plan_begin(&plan);
  struct Step {
    const char* name;
    const char* bytes;
    size_t len;
    bk_action_t action;
  };
  Step* steps = static_cast<Step*>(malloc(sizeof(Step) * BK_MAX_ENTRIES));
  if (steps == nullptr) {
    free(body);
    setWhy(why, whyCap, "内存不够排这份计划");
    return false;
  }
  guard.steps = steps;
  size_t stepCount = 0;

  for (uint16_t i = 0; i < archive.count; ++i) {
    // 让出一拍：这一个循环是纯 flash 读取，中间没有阻塞点，而 IDLE0 正是靠
    // "被调度到"来喂任务看门狗的。2026-12-08 实测连读 74 个对象、17 秒没让出，
    // task_wdt 把整块板子 abort 掉。1 毫秒换不重启，值得。
    delay(1);
    const bk_entry_t* e = &archive.entries[i];
    const char* bytes = nullptr;
    size_t len = 0;
    if (!bk_value(&archive, gUpload.data(), gUpload.length(), static_cast<size_t>(i), &bytes, &len)) {
      ++plan.refused;
      continue;
    }
    size_t haveLen = 0;
    bool has = false;
    uint32_t localHash = 0;
    const storage_status_t st = StorageService::instance().get(e->name, body, BK_VALUE_MAX, &haveLen);
    if (st == STORAGE_OK) {
      has = true;
      localHash = bk_hash(body, haveLen);
    } else if (st != STORAGE_ERR_NOT_FOUND) {
      ++plan.refused;
      continue;
    }
    const bk_action_t action = bk_decide(has, localHash, e->hash);
    bk_plan_note(&plan, action);
    if (action == BK_SKIP) continue;
    steps[stepCount].name = e->name;
    steps[stepCount].bytes = bytes;
    steps[stepCount].len = len;
    steps[stepCount].action = action;
    ++stepCount;
  }
  free(body);

  if (added != nullptr) *added = plan.add;
  if (overwritten != nullptr) *overwritten = plan.overwrite;
  if (skipped != nullptr) *skipped = plan.skip;
  if (refused != nullptr) *refused = plan.refused;
  if (dryRun) {
    setWhy(why, whyCap, "只预演，没写盘");
    return true;
  }

  // 两遍：先写正文，再写索引。中途断电时宁可留下没人指着的正文，
  // 也不要留下指着不存在的正文的索引。
  size_t writes = 0;
  for (int pass = 0; pass < 2; ++pass) {
    for (size_t i = 0; i < stepCount; ++i) {
      const Step& s = steps[i];
      const bool index = isIndexName(s.name, std::strlen(s.name));
      if ((pass == 0 && index) || (pass == 1 && !index)) continue;
      if (StorageService::instance().put(s.name, s.bytes, s.len) != STORAGE_OK) {
        setWhy(why, whyCap, "写某一项的时候失败，恢复了前面的部分");
        logLine("apply aborted after %u writes at %s", static_cast<unsigned>(writes), s.name);
        return false;
      }
      ++writes;
    }
  }
  // 写进 flash 不算恢复完成：三个存"索引"的地方各自在 RAM 里有一份，
  // 不叫它们重读，板子会继续用旧的那一份回答，直到重启。
  WorkspaceStore::reload();
  WorkflowStore::reload();
  KnowledgeStore::reload();
  gUpload.clear();
  logLine("apply: %u written (%u new, %u replaced), %u already the same", static_cast<unsigned>(writes),
          static_cast<unsigned>(plan.add), static_cast<unsigned>(plan.overwrite),
          static_cast<unsigned>(plan.skip));
  return true;
}

String statusJson() {
  String out(F("{\"ok\":true,\"ready\":"));
  out += ready() ? "true" : "false";
  out += F(",\"uploadBytes\":");
  out += static_cast<unsigned long>(gUpload.length());
  out += F(",\"bundleMax\":");
  out += static_cast<unsigned long>(kBundleMax);
  out += F(",\"covers\":[\"page.\",\"sess.\",\"wsp\",\"wsb\",\"wsm\",\"wst\",\"wad\",\"kbi\",\"kbc\",\"wfp\",\"wfstate\"],");
  out += F("\"skips\":[\"syncstate\"]}");
  return out;
}

}  // namespace BackupStore
