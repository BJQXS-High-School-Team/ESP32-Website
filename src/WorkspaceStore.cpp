#include <esp_attr.h>
#include "WorkspaceStore.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <memory>
#include <new>

#include "PsramString.h"
#include "StorageService.h"
#include "appdata_core.h"
#include "workspace_core.h"

namespace WorkspaceStore {
// 版本清单的文件名由命名空间里的 manifestName() 拼（定义在文件后半段）。这里先声明，
// 因为下面那个"正文还有没有人在用"的检查（匿名命名空间里）也要问发布清单。
void manifestName(const char* project, const char* version, char* out, size_t cap);
}  // namespace WorkspaceStore

namespace {

SemaphoreHandle_t gMutex = nullptr;
CaptureLog* gLog = nullptr;
EXT_RAM_BSS_ATTR ws_state_t gState;
bool gLoaded = false;

// 应用数据与令牌的名字前缀。项目名最长 20，加前缀与 8 位键哈希仍在存储名字上限内
// （见 dataNameFor 的注释）。这几个常量要早于 remove() 出现：删项目时顺手把它的
// 应用数据一起删掉，否则它们会一直躺在 flash 里、还占着同步表的行。
constexpr const char* kTokenPrefix = "wst";
constexpr const char* kDataPrefix = "wad";
bool gReady = false;

// 索引只占一个 storage 值：它本来就是"一条记录一个项目"的纯文本。
constexpr const char* kIndexName = "wsp";
constexpr const char* kBlobPrefix = "wsb";
constexpr const char* kManifestPrefix = "wsm";
constexpr size_t kManifestMax = 4 + WS_MAX_FILES * (WS_PATH_MAX + 1 + 8 + 1 + 10 + 1);
constexpr size_t kNameMax = 48;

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
  gLog->add(CAP_HTTP, String("ws"), String("workspace"), 0, String(buf), 0);
}

// storage_core 的名字是 48 字节、值 64 KB；正文按内容寻址，所以名字只跟 hash 有关。
void blobName(uint32_t hash, char* out, size_t cap) {
  snprintf(out, cap, "%s%08lx", kBlobPrefix, static_cast<unsigned long>(hash));
}

// The board has no RTC. Until SNTP answers, time() counts seconds since boot, so a
// file written at 12 s uptime would claim 1970-01-01 00:00:12 and every later file
// would look NEWER than it. Anchoring a boot-relative clock at a fixed epoch keeps
// "which one did I just save" answerable, and once SNTP lands the real time takes
// over for everything after it.
uint32_t nowEpoch() {
  const time_t wall = time(nullptr);
  if (static_cast<long>(wall) >= 1600000000L) return static_cast<uint32_t>(wall);
  return 1600000000u + static_cast<uint32_t>(millis() / 1000u);
}

// ws_version_add does not invent an id: it validates the one it is handed and
// copies it in. So the id is the caller's job, and it has to be [a-z0-9]{1,12}
// because it also ends up in a URL. Time in base 36 is 7 characters and, unlike a
// random id, it sorts in the order the snapshots were taken.
void base36(unsigned long value, char* out, size_t cap) {
  char tmp[16];
  size_t n = 0;
  do {
    const unsigned digit = static_cast<unsigned>(value % 36ul);
    tmp[n++] = static_cast<char>(digit < 10 ? '0' + digit : 'a' + (digit - 10));
    value /= 36ul;
  } while (value != 0 && n < sizeof(tmp));
  size_t i = 0;
  while (n > 0 && i + 1 < cap) out[i++] = tmp[--n];
  out[i] = '\0';
}

void jsonEscape(String& out, const char* text, size_t len) {
  static const char* kHex = "0123456789abcdef";
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    switch (c) {
      case '"': out += F("\\\""); break;
      case '\\': out += F("\\\\"); break;
      case '\n': out += F("\\n"); break;
      case '\r': out += F("\\r"); break;
      case '\t': out += F("\\t"); break;
      default:
        if (c < 0x20) {
          out += F("\\u00");
          out += kHex[(c >> 4) & 0x0F];
          out += kHex[c & 0x0F];
        } else {
          out += static_cast<char>(c);
        }
    }
  }
}

String quoted(const char* text, size_t len) {
  String out;
  out.reserve(len + 8);
  out += '"';
  jsonEscape(out, text, len);
  out += '"';
  return out;
}

size_t sweepOrphanBlobsLocked();  // 定义在下面，loadIndexLocked 里要用
// 同上：删项目要连应用数据一起删，启动时要扫掉"项目已经不在"的那些。
const char* eraseAppDataLocked(const char* project);
size_t sweepOrphanAppDataLocked();

bool loadIndexLocked(char* whyOut = nullptr, size_t whyCap = 0) {
  if (gLoaded) return true;
  if (whyOut != nullptr && whyCap > 0) snprintf(whyOut, whyCap, "%s", "工作区索引不可用");
  if (!gReady) return false;
  // storage_get 没有"先问大小"的接口：超了只回 TOO_LARGE 并把长度留成 0，
  // 所以这里一次要够 sizeof(ws_index_max)，不能分两次读。
  char* buf = static_cast<char*>(malloc(WS_INDEX_MAX + 1024));
  if (buf == nullptr) return false;
  size_t len = 0;
  char why[WS_WHY_MAX] = {0};
  const storage_status_t st =
      StorageService::instance().get(kIndexName, buf, WS_INDEX_MAX + 1024, &len);
  bool ok = true;
  if (st == STORAGE_OK && len > 0) {
    const ws_status_t parsed = ws_parse(buf, len, &gState, why, sizeof(why));
    if (parsed != WS_OK) {
      logLine("index unreadable (%s): %s", ws_status_name(parsed), why);
      ok = false;
    }
  } else if (st != STORAGE_ERR_NOT_FOUND) {
    logLine("index read failed (%d)", static_cast<int>(st));
    ok = false;
  }
  free(buf);
  if (!ok) {
    ws_init(&gState);
    return false;
  }
  gLoaded = true;
  // A missing index can be a new volume or lost metadata. Reclaim only after
  // reading an existing, valid index, including a deliberately empty one.
  if (st == STORAGE_OK) {
    const size_t swept = sweepOrphanBlobsLocked();
    if (swept > 0) logLine("swept %u orphaned blob(s) left by an interrupted write",
                          static_cast<unsigned>(swept));
    const size_t appSwept = sweepOrphanAppDataLocked();
    if (appSwept > 0) logLine("swept %u app-data object(s) whose project is gone",
                             static_cast<unsigned>(appSwept));
  }
  if (whyOut != nullptr && whyCap > 0) whyOut[0] = '\0';
  return true;
}

bool saveIndexLocked() {
  if (!gReady) return false;
  char* buf = static_cast<char*>(malloc(WS_INDEX_MAX));
  if (buf == nullptr) return false;
  const size_t len = ws_serialize(&gState, buf, WS_INDEX_MAX);
  bool ok = false;
  if (len > 0) {
    ok = StorageService::instance().put(kIndexName, buf, len) == STORAGE_OK;
  }
  free(buf);
  if (!ok) logLine("index write failed (%u bytes)", static_cast<unsigned>(len));
  return ok;
}

class ProjectChange {
 public:
  ProjectChange(ws_project_t& project, char* why, size_t whyCap)
      : project_(project), previous_(new (std::nothrow) ws_project_t(project)),
        why_(why), whyCap_(whyCap) {
    if (!previous_) explain("内存不足，无法修改工作区");
  }
  ~ProjectChange() { rollback(); }
  explicit operator bool() const { return previous_ != nullptr; }

  void rollback() {
    if (!previous_) return;
    project_ = *previous_;
    previous_.reset();
  }

  bool commit() {
    if (!saveIndexLocked()) {
      rollback();
      explain("工作区索引写入失败");
      return false;
    }
    previous_.reset();
    return true;
  }

 private:
  void explain(const char* message) {
    if (why_ != nullptr && whyCap_ > 0) snprintf(why_, whyCap_, "%s", message);
  }

  ws_project_t& project_;
  std::unique_ptr<ws_project_t> previous_;
  char* why_;
  size_t whyCap_;
};

// 正文由当前文件和所有保留版本共同引用。清单读失败时保留正文供恢复。
bool hashInVersionManifestLocked(uint32_t hash) {
  struct Manifest {
    char text[kManifestMax];
    ws_file_t files[WS_MAX_FILES];
  };
  char name[kNameMax];
  std::unique_ptr<Manifest> manifest;
  for (const ws_project_t& project : gState.items) {
    if (!project.used) continue;
    for (const ws_version_t& version : project.versions) {
      if (!version.used) continue;
      if (!manifest) {
        manifest.reset(new (std::nothrow) Manifest);
        if (!manifest) return true;
      }
      WorkspaceStore::manifestName(project.name, version.id, name, sizeof(name));
      size_t len = 0;
      if (StorageService::instance().get(name, manifest->text, sizeof(manifest->text), &len) !=
          STORAGE_OK) return true;
      const int count = ws_manifest_parse(manifest->text, len, manifest->files, WS_MAX_FILES,
                                          STORAGE_VALUE_MAX);
      if (count != version.files) return true;
      for (int i = 0; i < count; ++i) {
        if (manifest->files[i].hash == hash) return true;
      }
    }
  }
  return false;
}

// 正文有没有别的文件也在用：删项目/删文件时要问一句，否则会删掉别人还在用的内容。
bool hashStillUsedLocked(uint32_t hash) {
  for (int p = 0; p < WS_MAX_PROJECTS; ++p) {
    const ws_project_t* proj = &gState.items[p];
    if (!proj->used) continue;
    for (int f = 0; f < WS_MAX_FILES; ++f) {
      if (!proj->files[f].used) continue;
      if (proj->files[f].hash == hash) return true;
    }
  }
  return hashInVersionManifestLocked(hash);
}

void dropBlobIfUnusedLocked(uint32_t hash) {
  if (hashStillUsedLocked(hash)) return;
  char name[kNameMax];
  blobName(hash, name, sizeof(name));
  StorageService::instance().erase(name);
}

// 断电会留下"正文写完了、索引没来得及指它"的孤儿（这是顺序修复的代价：宁可留垃圾，
// 也不留悬空的指针）。启动时清一次。只在没有任何项目带版本时才动手：发布清单 wsm 也
// 指着正文，而清单里有什么得先读出来才知道。
size_t sweepOrphanBlobsLocked() {
  for (int p = 0; p < WS_MAX_PROJECTS; ++p) {
    if (!gState.items[p].used) continue;
    for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
      if (gState.items[p].versions[v].used) return 0;
    }
  }
  constexpr size_t kListingCap = 8 * 1024;
  char* listing = static_cast<char*>(malloc(kListingCap));
  if (listing == nullptr) return 0;
  size_t listed = 0;
  size_t erased = 0;
  if (StorageService::instance().list(listing, kListingCap, &listed) == STORAGE_OK) {
    size_t pos = 0;
    while (pos < listed) {
      const char* nl_at = static_cast<const char*>(memchr(listing + pos, '\n', listed - pos));
      const size_t len = nl_at == nullptr ? listed - pos : static_cast<size_t>(nl_at - (listing + pos));
      // 正文 blob 的名字就是 wsb + 8 位十六进制，别的名字一概不碰。
      if (len == 11 && memcmp(listing + pos, "wsb", 3) == 0) {
        uint32_t hash = 0;
        bool looked = true;
        for (size_t i = 3; i < 11; ++i) {
          const char c = listing[pos + i];
          int digit = -1;
          if (c >= '0' && c <= '9') digit = c - '0';
          else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
          else { looked = false; break; }
          hash = (hash << 4) | static_cast<uint32_t>(digit);
        }
        if (looked && hash != 0 && !hashStillUsedLocked(hash)) {
          char name[kNameMax];
          blobName(hash, name, sizeof(name));
          if (StorageService::instance().erase(name) == STORAGE_OK) ++erased;
        }
      }
      pos = nl_at == nullptr ? listed : pos + len + 1;
    }
  }
  free(listing);
  return erased;
}

// 项目名长得一样才算在册：`go` 与 `go-fast` 是两个项目，前缀匹配会把前者当成后者。
bool projectInIndex(const char* name, size_t len) {
  for (int p = 0; p < WS_MAX_PROJECTS; ++p) {
    if (!gState.items[p].used) continue;
    const size_t have = strlen(gState.items[p].name);
    if (have == len && memcmp(gState.items[p].name, name, len) == 0) return true;
  }
  return false;
}

bool nameIsLowerHex(const char* text, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    const char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return len > 0;
}

// 存储里的一行要不要当作"这个项目的应用数据/令牌"，以及它属于哪个项目。
// wad 的名字形状是 wad + 项目名 + '-' + 8 位小写十六进制；wst 是 wst + 项目名。
// 返回项目名的长度，0 表示这一行根本不是应用数据/令牌的名字。
size_t appDataOwner(const char* name, size_t len) {
  if (len > 3 && memcmp(name, kTokenPrefix, 3) == 0) return len - 3;
  if (len < 3 + 1 + 9) return 0;
  if (memcmp(name, kDataPrefix, 3) != 0) return 0;
  if (name[len - 9] != '-') return 0;
  if (!nameIsLowerHex(name + len - 8, 8)) return 0;
  return len - 3 - 9;
}

// 删项目时连带删掉它的应用数据与令牌。项目名一消失，这些对象就没人认领了：它们
// 既占着 flash，又占着同步表的行（表只有 SYNC_MAX_RECORDS 行，满了新对象进不来）。
const char* eraseAppDataLocked(const char* project) {
  if (project == nullptr || project[0] == '\0') return nullptr;
  const size_t plen = strlen(project);
  constexpr size_t kListingCap = 8 * 1024;
  char* listing = static_cast<char*>(malloc(kListingCap));
  if (listing == nullptr) return nullptr;
  size_t listed = 0;
  size_t erased = 0;
  if (StorageService::instance().list(listing, kListingCap, &listed) == STORAGE_OK) {
    size_t pos = 0;
    while (pos < listed) {
      const char* nl_at = static_cast<const char*>(memchr(listing + pos, '\n', listed - pos));
      const size_t len = nl_at == nullptr ? listed - pos : static_cast<size_t>(nl_at - (listing + pos));
      const char* name = listing + pos;
      const size_t owner = appDataOwner(name, len);
      if (owner == plen && memcmp(name + 3, project, plen) == 0) {
        char scratch[kNameMax];
        if (len < sizeof(scratch)) {
          memcpy(scratch, name, len);
          scratch[len] = '\0';
          if (StorageService::instance().erase(scratch) == STORAGE_OK) ++erased;
        }
      }
      pos = nl_at == nullptr ? listed : pos + len + 1;
    }
  }
  free(listing);
  if (erased == 0) return nullptr;
  static char msg[64];
  snprintf(msg, sizeof(msg), "also removed %u app-data object(s)", static_cast<unsigned>(erased));
  return msg;
}

// 启动时扫一遍"项目已经不在"的应用数据与令牌（删项目没删干净、或者项目创建到一半
// 断电都会留下它们）。只在索引读成功之后调用：索引读失败时 gState 是空的，照扫会把
// 整块板子的应用数据当成垃圾。
size_t sweepOrphanAppDataLocked() {
  constexpr size_t kListingCap = 8 * 1024;
  char* listing = static_cast<char*>(malloc(kListingCap));
  if (listing == nullptr) return 0;
  size_t listed = 0;
  size_t erased = 0;
  if (StorageService::instance().list(listing, kListingCap, &listed) == STORAGE_OK) {
    size_t pos = 0;
    while (pos < listed) {
      const char* nl_at = static_cast<const char*>(memchr(listing + pos, '\n', listed - pos));
      const size_t len = nl_at == nullptr ? listed - pos : static_cast<size_t>(nl_at - (listing + pos));
      const char* name = listing + pos;
      const size_t owner = appDataOwner(name, len);
      if (owner > 0 && !projectInIndex(name + 3, owner)) {
        char scratch[kNameMax];
        if (len < sizeof(scratch)) {
          memcpy(scratch, name, len);
          scratch[len] = '\0';
          if (StorageService::instance().erase(scratch) == STORAGE_OK) ++erased;
        }
      }
      pos = nl_at == nullptr ? listed : pos + len + 1;
    }
  }
  free(listing);
  return erased;
}

}  // namespace

namespace WorkspaceStore {

bool begin(CaptureLog* log) {
  gLog = log;
  if (gMutex == nullptr) gMutex = xSemaphoreCreateRecursiveMutex();
  ws_init(&gState);
  gLoaded = false;
  gReady = gMutex != nullptr && StorageService::instance().mounted();
  return gReady;
}

bool ready() {
  return gReady;
}

bool persistent() {
  return gReady && StorageService::instance().mounted();
}

bool reload() {
  Lock lock;
  if (!lock.held) return false;
  gLoaded = false;
  ws_init(&gState);
  return loadIndexLocked();
}

int create(const String& name, const String& title, const String& root, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "存储还没准备好");
    return -1;
  }
  if (!loadIndexLocked(why, whyCap)) return -1;
  const int index = ws_create(&gState, name.c_str(), name.length(), title.c_str(), title.length(),
                              nowEpoch(), why, whyCap);
  if (index >= 0) {
    ws_project_t& project = gState.items[index];
    if (root.length() > 0 && ws_set_root(&project, root.c_str(), root.length()) != WS_OK) {
      project = {};
      if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "入口文件路径不合法");
      return -1;
    }
    if (!saveIndexLocked()) {
      project = {};
      if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "工作区索引写入失败");
      return -1;
    }
  }
  return index;
}

bool remove(int index, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  ws_project_t* proj = (index >= 0 && index < WS_MAX_PROJECTS) ? &gState.items[index] : nullptr;
  if (proj == nullptr || !proj->used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ProjectChange edit(*proj, why, whyCap);
  if (!edit) return false;
  // 先把正文都记下来（ws_remove 会把结构清空），再从表里删。
  uint32_t hashes[WS_MAX_FILES];
  memset(hashes, 0, sizeof(hashes));
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (proj->files[f].used) hashes[f] = proj->files[f].hash;
  }
  // 名字要在 ws_remove 之前留一份：它会把整个项目结构清掉，之后 proj->name 是空串，
  // 而清理应用数据正需要这个名字。
  char projectName[WS_NAME_MAX + 1];
  snprintf(projectName, sizeof(projectName), "%s", proj->name);
  const ws_status_t st = ws_remove(&gState, projectName, strlen(projectName));
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  if (!edit.commit()) return false;
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (hashes[f] != 0) dropBlobIfUnusedLocked(hashes[f]);
  }
  // 应用数据（wad<项目>-<8hex>）与令牌（wst<项目>）是独立对象：项目没了，它们就是
  // 没人认领的垃圾，既占 flash，又占同步表的行（96 行满了新对象就进不来）。
  const char* swept = eraseAppDataLocked(projectName);
  if (swept != nullptr) logLine("%s: %s", projectName, swept);
  return true;
}

bool setTitle(int index, const String& title, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ProjectChange edit(gState.items[index], why, whyCap);
  if (!edit) return false;
  const ws_status_t st = ws_set_title(&gState.items[index], title.c_str(), title.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  return edit.commit();
}

bool setRoot(int index, const String& root, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ProjectChange edit(gState.items[index], why, whyCap);
  if (!edit) return false;
  const ws_status_t st = ws_set_root(&gState.items[index], root.c_str(), root.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  return edit.commit();
}

int findProject(const String& name) {
  Lock lock;
  if (!lock.held) return -1;
  if (!loadIndexLocked()) return -1;
  return ws_find(&gState, name.c_str(), name.length());
}

bool listFiles(int index, String* outJson, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  const ws_project_t* proj = &gState.items[index];
  String out;
  out.reserve(512);
  out += F("{\"ok\":true,\"project\":");
  out += quoted(proj->name, strlen(proj->name));
  out += F(",\"files\":[");
  bool first = true;
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (!proj->files[f].used) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"path\":");
    out += quoted(proj->files[f].path, strlen(proj->files[f].path));
    out += F(",\"bytes\":");
    out += String(static_cast<unsigned long>(proj->files[f].bytes));
    out += F(",\"mtime\":");
    out += String(static_cast<unsigned long>(proj->files[f].mtime));
    out += F(",\"type\":");
    const char* type = ws_content_type(proj->files[f].path, strlen(proj->files[f].path));
    out += quoted(type, strlen(type));
    out += '}';
  }
  out += F("]}");
  if (outJson != nullptr) *outJson = out;
  return true;
}

bool readFile(int index, const String& path, PsramString* out, char* why, size_t whyCap) {
  if (out == nullptr) return false;
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  const int fi = ws_file_find(&gState.items[index], path.c_str(), path.length());
  if (fi < 0) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个文件");
    return false;
  }
  const ws_file_t* file = &gState.items[index].files[fi];
  if (!out->reserve(static_cast<size_t>(file->bytes) + 1)) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "内存不够读这个文件");
    return false;
  }
  char name[kNameMax];
  blobName(file->hash, name, sizeof(name));
  size_t len = 0;
  const storage_status_t st = StorageService::instance().get(name, out->mutableData(),
                                                             out->capacity(), &len);
  if (st == STORAGE_ERR_NOT_FOUND) {
    // 索引说有这么个文件，正文却没了：说出来，别假装是个空文件。
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "正文丢了（索引还在）");
    return false;
  }
  if (st != STORAGE_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "读正文失败");
    return false;
  }
  out->setLength(len);
  return true;
}

void manifestName(const char* project, const char* version, char* out, size_t cap);

bool readPublished(int index, const String& path, PsramString* out, bool* drafted,
                   char* why, size_t whyCap) {
  if (drafted != nullptr) *drafted = false;
  if (out == nullptr) return false;
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ws_project_t* proj = &gState.items[index];
  if (proj->published[0] == '\0') {
    // 还没发布过：草稿就是内容，不然建完项目到发布之间什么也看不到。
    if (drafted != nullptr) *drafted = true;
    return readFile(index, path, out, why, whyCap);
  }
  if (ws_published_offline(proj)) {
    // 发布过、后来被 app_unpublish 拿下来了：匿名访客就该拿到 404。
    // 作者还能从 /a/<project>/?draft=1 看草稿（那条路不走这里）。
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "这个应用已经下线了");
    return false;
  }

  char name[kNameMax];
  manifestName(proj->name, proj->published, name, sizeof(name));
  char* text = static_cast<char*>(malloc(kManifestMax + 64));
  if (text == nullptr) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "内存不够读版本清单");
    return false;
  }
  size_t len = 0;
  const storage_status_t st =
      StorageService::instance().get(name, text, kManifestMax + 64, &len);
  if (st != STORAGE_OK) {
    free(text);
    // 老版本（5.3 之前发的）没有清单：说实话，别悄悄退回当前文件——那会让
    // 一个已经发出去的 URL 跟着后续编辑漂移。
    logLine("manifest missing for published %s", proj->published);
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s",
                                               "这个版本没有清单，重新发布一次就有了");
    return false;
  }
  text[len] = '\0';

  uint32_t hash = 0;
  uint32_t bytes = 0;
  const int look = ws_manifest_lookup(text, len, path.c_str(), path.length(), &hash, &bytes);
  free(text);
  if (look < 0) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "这个版本的清单读不懂");
    return false;
  }
  if (look == 0) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "这个版本里没有这个文件");
    return false;
  }
  if (!out->reserve(static_cast<size_t>(bytes) + 1)) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "内存不够读这个文件");
    return false;
  }
  blobName(hash, name, sizeof(name));
  size_t got = 0;
  if (StorageService::instance().get(name, out->mutableData(), out->capacity(), &got) !=
      STORAGE_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "正文丢了（清单还在）");
    return false;
  }
  out->setLength(got);
  return true;
}

bool writeFile(int index, const String& path, const char* data, size_t len, bool* changed,
               char* why, size_t whyCap, bool createOnly) {
  if (changed != nullptr) *changed = false;
  if (data == nullptr) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有内容");
    return false;
  }
  if (len > kFileMax) {
    if (why != nullptr && whyCap > 0) {
      snprintf(why, whyCap, "文件太大（上限 %u KB）", static_cast<unsigned>(kFileMax / 1024));
    }
    return false;
  }
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ws_project_t* proj = &gState.items[index];
  const uint32_t hash = ws_hash(data, len);
  if (hash == 0 || !ws_path_ok(path.c_str(), path.length())) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "文件路径或正文指纹不合法");
    return false;
  }
  const int fi = ws_file_find(proj, path.c_str(), path.length());
  if (createOnly && fi >= 0) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "已有同名文件");
    return false;
  }
  const bool sameFile = fi >= 0 && proj->files[fi].hash == hash && proj->files[fi].bytes == len;
  char name[kNameMax];
  blobName(hash, name, sizeof(name));
  size_t received = 0;
  char probe = '\0';
  StorageService& store = StorageService::instance();
  const storage_status_t existing = store.get(name, &probe, sizeof(probe), &received);
  if (existing == STORAGE_OK || existing == STORAGE_ERR_TOO_LARGE) {
    // A hash match alone cannot authorize replacing a body shared by snapshots.
    PsramString stored;
    if (!stored.reserve(len + 1) ||
        store.get(name, stored.mutableData(), len, &received) != STORAGE_OK ||
        received != len || (len > 0 && memcmp(stored.data(), data, len) != 0)) {
      if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "现有正文无法校验");
      return false;
    }
  } else if (existing != STORAGE_ERR_NOT_FOUND || store.put(name, data, len) != STORAGE_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "写 flash 失败");
    logLine("blob write failed: %s (%u bytes)", path.c_str(), static_cast<unsigned>(len));
    return false;
  }
  if (sameFile) return true;

  const uint32_t oldHash = fi >= 0 ? proj->files[fi].hash : 0;
  ProjectChange edit(*proj, why, whyCap);
  if (!edit) {
    dropBlobIfUnusedLocked(hash);
    return false;
  }
  bool didChange = false;
  const ws_status_t st = ws_file_put(proj, path.c_str(), path.length(), len, hash,
                                     nowEpoch(), &didChange);
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    edit.rollback();
    dropBlobIfUnusedLocked(hash);
    return false;
  }
  // 先落盘索引，再回收旧正文：顺序反过来时，断电会留下"索引还指着刚被删掉的
  // 正文"，于是这个文件永久返回"正文丢了（索引还在）"。反过来的坏结果只是一块
  // 没人指着的数据——那是垃圾，不是坏数据。（tools/powerloss_check.py 实测出来的）
  if (!edit.commit()) {
    dropBlobIfUnusedLocked(hash);
    return false;
  }
  if (changed != nullptr) *changed = didChange;
  if (didChange && oldHash != 0 && oldHash != hash) {
    dropBlobIfUnusedLocked(oldHash);
  }
  return true;
}

bool removeFile(int index, const String& path, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ws_project_t* proj = &gState.items[index];
  const int fi = ws_file_find(proj, path.c_str(), path.length());
  if (fi < 0) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个文件");
    return false;
  }
  const uint32_t hash = proj->files[fi].hash;
  ProjectChange edit(*proj, why, whyCap);
  if (!edit) return false;
  const ws_status_t st = ws_file_remove(proj, path.c_str(), path.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  // 同上：索引先落盘，正文后回收。
  if (!edit.commit()) return false;
  dropBlobIfUnusedLocked(hash);
  return true;
}

bool renameFile(int index, const String& from, const String& to, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ProjectChange edit(gState.items[index], why, whyCap);
  if (!edit) return false;
  const ws_status_t st = ws_file_rename(&gState.items[index], from.c_str(), from.length(),
                                       to.c_str(), to.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  return edit.commit();
}

bool patchFile(int index, const String& path, const String& oldText, const String& newText,
               unsigned* hits, bool* changed, char* why, size_t whyCap) {
  if (hits != nullptr) *hits = 0;
  if (changed != nullptr) *changed = false;
  Lock lock;
  if (!lock.held) return false;
  PsramString body;
  if (!readFile(index, path, &body, why, whyCap)) return false;
  // 读进一块、写进另一块：ws_patch_apply 不承诺能就地改（源和目标重叠时
  // 往后看已经写过的字节就被覆盖了），而这种错只在替换文本比原文长时出现。
  PsramString outBuf;
  if (!outBuf.reserve(static_cast<size_t>(body.length()) + newText.length() + 32)) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "内存不够做这次替换");
    return false;
  }
  size_t outLen = 0;
  unsigned found = 0;
  const ws_patch_t pr = ws_patch_apply(body.c_str(), body.length(), oldText.c_str(),
                                       oldText.length(), newText.c_str(), newText.length(),
                                       outBuf.mutableData(), outBuf.capacity(), &outLen, &found);
  if (hits != nullptr) *hits = found;
  if (pr != WS_PATCH_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_patch_text(pr));
    return false;
  }
  outBuf.setLength(outLen);
  return writeFile(index, path, outBuf.c_str(), outLen, changed, why, whyCap);
}

// 版本的清单：把"这一刻每个文件的路径、内容哈希、字节数"写成一个值。名字用
// wsm<版本号>，和正文 blob 一样按名取——发布之后 /a/ 只认这张表，所以改文件
// 不会再改已经发出去的 URL。
// 版本号只在项目内唯一（ws_version_add 查的是项目自己的表），所以清单名必须
// 带上项目名：两个项目在同一秒拍照会拿到同一个 id，光用 id 会互相覆盖清单。
// 当前文件和保留版本都可引用同一正文。只有两处都没有引用才能回收。
void manifestName(const char* project, const char* version, char* out, size_t cap) {
  snprintf(out, cap, "%s%.*s-%.*s", kManifestPrefix, WS_NAME_MAX, project, WS_VERSION_MAX, version);
}

bool writeManifestLocked(const ws_project_t* proj, const char* version) {
  if (proj == nullptr || version == nullptr || version[0] == '\0') return false;
  char text[kManifestMax];
  size_t used = 0;
  used += (size_t)snprintf(text + used, sizeof(text) - used, "v1\n");
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (!proj->files[f].used) continue;
    const int wrote = snprintf(text + used, sizeof(text) - used, "%s|%08lx|%lu\n",
                               proj->files[f].path,
                               static_cast<unsigned long>(proj->files[f].hash),
                               static_cast<unsigned long>(proj->files[f].bytes));
    if (wrote <= 0 || used + (size_t)wrote >= sizeof(text)) return false;
    used += (size_t)wrote;
  }
  char name[kNameMax];
  manifestName(proj->name, version, name, sizeof(name));
  if (StorageService::instance().put(name, text, used) != STORAGE_OK) {
    logLine("manifest write failed: %s (%u bytes)", version, static_cast<unsigned>(used));
    return false;
  }
  return true;
}

bool snapshot(int index, const String& label, String* outId, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ws_project_t& project = gState.items[index];
  ProjectChange edit(project, why, whyCap);
  if (!edit) return false;
  const uint32_t now = nowEpoch();
  char base[12];
  base36(static_cast<unsigned long>(now), base, sizeof(base));
  ws_status_t st = WS_ERR_EXISTS;
  char id[WS_VERSION_MAX + 1] = {0};
  // 版本表满了会挤掉最老的未发布版本；它的清单也要跟着删，否则 flash 上留下
  // 永远不会被读到、也不会被回收的清单。
  char before[WS_MAX_VERSIONS][WS_VERSION_MAX + 1];
  for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
    before[v][0] = '\0';
    if (project.versions[v].used) {
      snprintf(before[v], sizeof(before[v]), "%s", project.versions[v].id);
    }
  }
  // Two snapshots inside one second would collide on the timestamp alone, and the
  // second one is the one the user just asked for. A one-letter suffix is enough
  // for 26 of them and still fits the 12-character budget.
  for (char suffix = 'a'; suffix <= 'z'; ++suffix) {
    snprintf(id, sizeof(id), "%s%c", base, suffix);
    st = ws_version_add(&project, label.c_str(), label.length(), id, strlen(id), now);
    if (st != WS_ERR_EXISTS) break;
  }
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  if (!writeManifestLocked(&project, id)) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "写版本清单失败（flash 满？）");
    return false;
  }
  if (!edit.commit()) {
    char name[kNameMax];
    manifestName(project.name, id, name, sizeof(name));
    StorageService::instance().erase(name);
    return false;
  }
  for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
    if (before[v][0] == '\0') continue;
    bool stillThere = false;
    for (int w = 0; w < WS_MAX_VERSIONS; ++w) {
      if (project.versions[w].used && strcmp(project.versions[w].id, before[v]) == 0) {
        stillThere = true;
        break;
      }
    }
    if (!stillThere) {
      char gone[kNameMax];
      manifestName(project.name, before[v], gone, sizeof(gone));
      StorageService::instance().erase(gone);
      logLine("version %s evicted, manifest erased", before[v]);
    }
  }

  if (outId != nullptr) *outId = id;
  return true;
}

// 把旧版本的内容装回工作区：清单说有哪些文件、各自哪份正文，索引照抄一遍即可。
// 只改索引、不碰 blob（正文按 hash 寻址，清单指过的正文都还在）。
bool restoreVersion(int index, const String& versionId, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ws_project_t* proj = &gState.items[index];
  const ws_version_t* ver = nullptr;
  for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
    if (proj->versions[v].used && versionId == proj->versions[v].id) {
      ver = &proj->versions[v];
      break;
    }
  }
  if (ver == nullptr) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个版本");
    return false;
  }

  char name[kNameMax];
  manifestName(proj->name, ver->id, name, sizeof(name));
  char* text = static_cast<char*>(malloc(kManifestMax + 64));
  if (text == nullptr) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "内存不够读版本清单");
    return false;
  }
  size_t len = 0;
  if (StorageService::instance().get(name, text, kManifestMax + 64, &len) != STORAGE_OK) {
    free(text);
    if (why != nullptr && whyCap > 0) {
      snprintf(why, whyCap, "%s", "这个版本没有清单，回滚不了（重新发布一次就会有）");
    }
    return false;
  }
  text[len] = '\0';

  // 解析交给 protocol/workspace_core.c 那一份。它认第一行的 "v1" 格式头，
  // 而这里原来的紧循环把表头当坏行——所以 2026-12-09 之前 workspace_rollback
  // 在任何真实清单上都回"清单读不懂"（`writeManifestLocked()` 就写那行表头）。
  ws_file_t fresh[WS_MAX_FILES] = {};
  const int count = ws_manifest_parse(text, len, fresh, WS_MAX_FILES, kFileMax);
  free(text);
  if (len == 0 || count != ver->files) {
    if (why != nullptr && whyCap > 0) {
      snprintf(why, whyCap, "%s", "这个版本的清单读不懂");
    }
    return false;
  }
  const uint32_t now = nowEpoch();
  for (int i = 0; i < count; ++i) {
    blobName(fresh[i].hash, name, sizeof(name));
    char probe;
    size_t got = 0;
    const storage_status_t st = StorageService::instance().get(name, &probe, sizeof(probe), &got);
    const bool valid = st == STORAGE_OK ? got == fresh[i].bytes
                       : st == STORAGE_ERR_TOO_LARGE && fresh[i].bytes > sizeof(probe);
    if (!valid) {
      if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "该版本缺少文件正文");
      return false;
    }
    fresh[i].mtime = now;
  }

  ProjectChange edit(*proj, why, whyCap);
  if (!edit) return false;
  uint32_t old[WS_MAX_FILES];
  int oldCount = 0;
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (proj->files[f].used && proj->files[f].hash != 0) old[oldCount++] = proj->files[f].hash;
  }
  memcpy(proj->files, fresh, sizeof(fresh));
  proj->updated = now;
  if (!edit.commit()) return false;
  for (int i = 0; i < oldCount; ++i) dropBlobIfUnusedLocked(old[i]);
  logLine("restored %s to version %s (%d file(s))", proj->name, ver->id, count);
  return true;
}

bool publish(int index, const String& versionId, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  if (!loadIndexLocked(why, whyCap)) return false;
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ProjectChange edit(gState.items[index], why, whyCap);
  if (!edit) return false;
  const ws_status_t st = ws_publish(&gState.items[index], versionId.c_str(), versionId.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  return edit.commit();
}

String projectJson(int index) {
  Lock lock;
  if (!lock.held) return String("{}");
  if (!loadIndexLocked()) return String("{}");
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) return String("{}");
  const ws_project_t* proj = &gState.items[index];
  String out;
  out.reserve(768);
  out += F("{\"name\":");
  out += quoted(proj->name, strlen(proj->name));
  out += F(",\"title\":");
  out += quoted(proj->title, strlen(proj->title));
  out += F(",\"root\":");
  out += quoted(proj->root, strlen(proj->root));
  out += F(",\"published\":");
  // 下线标记不往页面上露：published 只该是真版本 id，下线另外说一句。
  if (ws_published_offline(proj)) {
    out += quoted("", 0);
    out += F(",\"offline\":true");
  } else {
    out += quoted(proj->published, strlen(proj->published));
  }
  out += F(",\"files\":[");
  bool first = true;
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (!proj->files[f].used) continue;
    if (!first) out += ',';
    first = false;
    out += quoted(proj->files[f].path, strlen(proj->files[f].path));
  }
  out += F("],\"versions\":[");
  first = true;
  for (int v = 0; v < WS_MAX_VERSIONS; ++v) {
    if (!proj->versions[v].used) continue;
    if (!first) out += ',';
    first = false;
    out += F("{\"id\":");
    out += quoted(proj->versions[v].id, strlen(proj->versions[v].id));
    out += F(",\"label\":");
    out += quoted(proj->versions[v].label, strlen(proj->versions[v].label));
    out += F(",\"files\":");
    out += String(static_cast<unsigned long>(proj->versions[v].files));
    out += F(",\"bytes\":");
    out += String(static_cast<unsigned long>(proj->versions[v].bytes));
    out += F(",\"created\":");
    out += String(static_cast<unsigned long>(proj->versions[v].created));
    out += '}';
  }
  out += F("],\"bytes\":");
  out += String(static_cast<unsigned long>(ws_project_bytes(proj)));
  out += F(",\"updated\":");
  out += String(static_cast<unsigned long>(proj->updated));
  out += '}';
  return out;
}

String projectsJson() {
  Lock lock;
  if (!lock.held) return String("[]");
  if (!loadIndexLocked()) return String("[]");
  String out;
  out.reserve(768);
  out += '[';
  bool first = true;
  for (int i = 0; i < WS_MAX_PROJECTS; ++i) {
    if (!gState.items[i].used) continue;
    if (!first) out += ',';
    first = false;
    out += projectJson(i);
  }
  out += ']';
  return out;
}

bool ensureLoaded() {
  Lock lock;
  if (!lock.held) return false;
  return loadIndexLocked();
}

const ws_state_t* core() {
  return &gState;
}

// ------------------------------ 应用数据（5.5） ------------------------------

namespace {

constexpr const char* kTokenPrefix = "wst";
constexpr const char* kDataPrefix = "wad";
// `wrv<项目>`：应用的版本号，十进制文本。最初把"这个应用改过几次"存在索引里，
// 但那等于给每一行索引加一个字段（`P|` 行的 title 是最后一个字段、可以含 `|`，
// 追加字段会破坏老解析），而一个独立的存储项既不用迁移也不需要新的格式版本。
constexpr const char* kRevPrefix = "wrv";

void whySay(char* why, size_t cap, const char* text) {
  if (why != nullptr && cap > 0) snprintf(why, cap, "%s", text);
}

// 键名先过 appdata_core 的规则，落盘时再压成 8 位十六进制：
// `wad` + 项目名（≤20）+ `-` + 8 = 最坏 32 字节，存储名字上限是 48。
uint32_t keyHash(const String& key) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < key.length(); ++i) {
    h ^= static_cast<uint8_t>(key[i]);
    h *= 16777619u;
  }
  return h;
}

void dataNameFor(const char* project, const String& key, char* out, size_t cap) {
  snprintf(out, cap, "%s%s-%08lx", kDataPrefix, project,
           static_cast<unsigned long>(keyHash(key)));
}

void tokenNameFor(const char* project, char* out, size_t cap) {
  snprintf(out, cap, "%s%s", kTokenPrefix, project);
}

void revNameFor(const char* project, char* out, size_t cap) {
  snprintf(out, cap, "%s%s", kRevPrefix, project);
}

// 调用方必须已经拿着 Lock。读失败一律当 0（"这个应用还没有数据"），因为一个读不出
// 来的版本号最坏只是让下一次条件写失败，而把它猜成别的数字会让两个写者都以为自己是
// 最新的。
uint32_t readRevLocked(const char* project) {
  char name[STORAGE_NAME_MAX];
  revNameFor(project, name, sizeof(name));
  char text[16];
  size_t len = 0;
  if (StorageService::instance().get(name, text, sizeof(text) - 1, &len) != STORAGE_OK) return 0;
  text[len] = '\0';
  uint32_t rev = 0;
  if (!appdata_rev_parse(text, len, &rev)) return 0;
  return rev;
}

uint32_t bumpRevLocked(const char* project) {
  const uint32_t next = readRevLocked(project) + 1u;
  char name[STORAGE_NAME_MAX];
  revNameFor(project, name, sizeof(name));
  char text[16];
  const size_t n = appdata_rev_text(next == 0 ? 1u : next, text, sizeof(text));
  if (n > 0 && StorageService::instance().put(name, text, n) != STORAGE_OK) {
    logLine("rev for %s did not persist", project);
  }
  return next;
}

// 值的第一行是键名，后面才是正文：列表只能给出名字（哈希过），
// 所以"这个文件是哪个键"只能靠它自己写下来。
bool readDataRecord(const char* name, String* key, PsramString* value) {
  constexpr size_t kMax = APPDATA_VALUE_MAX + APPDATA_KEY_MAX + 64;
  char* raw = static_cast<char*>(malloc(kMax));
  if (raw == nullptr) return false;
  size_t len = 0;
  const storage_status_t st = StorageService::instance().get(name, raw, kMax, &len);
  bool ok = false;
  if (st == STORAGE_OK && len > 4 && strncmp(raw, "v1\n", 3) == 0) {
    const char* start = raw + 3;
    const char* nl = static_cast<const char*>(memchr(start, '\n', len - 3));
    if (nl != nullptr) {
      if (key != nullptr) *key = String(start, static_cast<unsigned int>(nl - start));
      if (value != nullptr) {
        value->assign(nl + 1, static_cast<size_t>(len - 3 - (nl - start) - 1));
      }
      ok = true;
    }
  }
  free(raw);
  return ok;
}

// 列表是"一行一个名字、每行以 \n 结尾"，不是 NUL 分隔的。把 listing+pos 直接当
// C 字符串用，strlen 会一路读到缓冲区末尾，于是所有名字都比对失败——
// PageStore 上个月正是这么坏过一次（每个页面都是 invalid-name）。
bool nextName(const char* listing, size_t listed, size_t* pos, char* out, size_t cap) {
  while (*pos < listed) {
    const char* line = listing + *pos;
    const char* nl = static_cast<const char*>(memchr(line, '\n', listed - *pos));
    const size_t len = nl != nullptr ? static_cast<size_t>(nl - line) : listed - *pos;
    *pos += len + 1;
    if (len == 0 || len >= cap) continue;
    memcpy(out, line, len);
    out[len] = '\0';
    return true;
  }
  return false;
}

// 这个项目已经用了多少字节、多少个键。不存计数器而是每次算：
// 计数器漂了没人会发现，扫描只有二十几次读，换来一个不会说谎的数。
void usedByAppLocked(const char* project, uint32_t* bytes, uint16_t* keys) {
  *bytes = 0;
  *keys = 0;
  char listing[4096];
  size_t listed = 0;
  if (StorageService::instance().list(listing, sizeof(listing), &listed) != STORAGE_OK) return;
  char prefix[40];
  snprintf(prefix, sizeof(prefix), "%s%s-", kDataPrefix, project);
  const size_t prefixLen = strlen(prefix);
  size_t pos = 0;
  char name[STORAGE_NAME_MAX];
  while (nextName(listing, listed, &pos, name, sizeof(name))) {
    if (strlen(name) == prefixLen + 8 && strncmp(name, prefix, prefixLen) == 0) {
      String key;
      PsramString value;
      if (readDataRecord(name, &key, &value)) {
        *bytes += static_cast<uint32_t>(value.length());
        ++*keys;
      }
    }
  }
}

const ws_state_t* projectAt(int index) {
  const ws_state_t* state = WorkspaceStore::core();
  if (state == nullptr || index < 0 || index >= WS_MAX_PROJECTS) return nullptr;
  if (!state->items[index].used) return nullptr;
  return state;
}

}  // namespace

String appToken(int index) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return String();
  const char* project = state->items[index].name;
  char name[STORAGE_NAME_MAX];
  tokenNameFor(project, name, sizeof(name));
  char stored[APPDATA_TOKEN_LEN + 8];
  size_t len = 0;
  if (StorageService::instance().get(name, stored, sizeof(stored) - 1, &len) == STORAGE_OK &&
      len > 0) {
    stored[len] = '\0';
    if (appdata_token_ok(stored, len)) return String(stored);
  }
  // 第一次发页面时才生成：没人打开过的项目不该占一个存储项。
  char fresh[APPDATA_TOKEN_LEN + 1];
  snprintf(fresh, sizeof(fresh), "%08lx%08lx", static_cast<unsigned long>(esp_random()),
           static_cast<unsigned long>(esp_random()));
  if (StorageService::instance().put(name, fresh, APPDATA_TOKEN_LEN) != STORAGE_OK) {
    logLine("token for %s could not be persisted", project);
  }
  return String(fresh);
}

// 版本号对不上就别写 —— 这是 5.5 里"后写的赢"的那个补丁。**调用方必须拿着 Lock**：
// 读到版本号和真正落盘之间要是能被插进来一次写，这个检查就白做了。
appdata_status_t checkRevLocked(const char* project, bool hasRev, const char* revText, size_t revLen,
                                uint32_t* revOut) {
  const uint32_t current = readRevLocked(project);
  if (revOut != nullptr) *revOut = current;
  if (!hasRev) return APPDATA_OK;
  uint32_t want = 0;
  // 不是数字是**参数错**，不是冲突：403/409 会让调用方以为"再读一次就好"。
  if (!appdata_rev_parse(revText, revLen, &want)) return APPDATA_ERR_VALUE;
  return want == current ? APPDATA_OK : APPDATA_ERR_CONFLICT;
}

// 写一个键。**调用方必须拿着 Lock。**
appdata_status_t appDataSetLocked(int index, const String& key, const char* data, size_t len,
                                  char* why, size_t why_cap) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return APPDATA_ERR_APP;
  if (!appdata_key_ok(key.c_str(), key.length())) return APPDATA_ERR_KEY;
  const char* project = state->items[index].name;
  char name[STORAGE_NAME_MAX];
  dataNameFor(project, key, name, sizeof(name));

  uint32_t used = 0;
  uint16_t keys = 0;
  usedByAppLocked(project, &used, &keys);

  PsramString old;
  String oldKey;
  bool replacing = false;
  if (readDataRecord(name, &oldKey, &old)) {
    if (oldKey != key) {
      // 哈希撞车：两个键落到同一个存储名。宁可拒绝，也不能悄悄覆盖别人的值。
      whySay(why, why_cap, "键名和另一个键的存储名撞了，换一个键名");
      return APPDATA_ERR_KEY;
    }
    replacing = true;
    // 替换时先减掉旧值，否则一个 8 KB 的键改两次就说"满了"。
    used = used >= old.length() ? used - static_cast<uint32_t>(old.length()) : 0;
    keys = keys > 0 ? static_cast<uint16_t>(keys - 1) : 0;
  }

  const appdata_status_t fit = appdata_check_write(len, used, keys, replacing);
  if (fit != APPDATA_OK) return fit;

  PsramString record;
  if (!record.reserve(len + key.length() + 8)) {
    whySay(why, why_cap, "内存不够，先别存这么大的值");
    return APPDATA_ERR_VALUE;
  }
  record.append("v1\n", 3);
  record.append(key.c_str(), key.length());
  record.append("\n", 1);
  record.append(data, len);
  if (StorageService::instance().put(name, record.data(), record.length()) != STORAGE_OK) {
    whySay(why, why_cap, "写 flash 失败（满了？）");
    return APPDATA_ERR_VALUE;
  }
  logLine("app %s key %s %u B", project, key.c_str(), static_cast<unsigned>(len));
  return APPDATA_OK;
}

bool appDataSet(int index, const String& key, const char* data, size_t len, char* why,
                size_t why_cap) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_APP));
    return false;
  }
  if (!appdata_key_ok(key.c_str(), key.length())) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_KEY));
    return false;
  }
  Lock lock(pdMS_TO_TICKS(4000));
  if (!lock.held) {
    whySay(why, why_cap, "存储忙，稍后再试");
    return false;
  }
  const appdata_status_t st = appDataSetLocked(index, key, data, len, why, why_cap);
  if (st != APPDATA_OK) {
    if (why[0] == '\0') whySay(why, why_cap, appdata_status_text(st));
    return false;
  }
  bumpRevLocked(state->items[index].name);
  return true;
}

// 带版本号的一次写：版本号对不上就一个字节都不动，回 APPDATA_ERR_CONFLICT，
// 并且把当前版本号交给调用方（409 的正文要给客户端一个能重试的数字）。
appdata_status_t appDataSetRev(int index, const String& key, const char* data, size_t len,
                               bool hasRev, const char* revText, size_t revLen, uint32_t* revOut,
                               char* why, size_t why_cap) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return APPDATA_ERR_APP;
  if (!appdata_key_ok(key.c_str(), key.length())) return APPDATA_ERR_KEY;
  Lock lock(pdMS_TO_TICKS(4000));
  if (!lock.held) {
    whySay(why, why_cap, "存储忙，稍后再试");
    return APPDATA_ERR_VALUE;
  }
  const char* project = state->items[index].name;
  const appdata_status_t seen = checkRevLocked(project, hasRev, revText, revLen, revOut);
  if (seen == APPDATA_ERR_CONFLICT) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_CONFLICT));
    return seen;
  }
  if (seen != APPDATA_OK) {
    whySay(why, why_cap, "rev 要是十进制数字（比如 rev=7）");
    return seen;
  }
  const appdata_status_t st = appDataSetLocked(index, key, data, len, why, why_cap);
  if (st != APPDATA_OK) {
    if (why[0] == '\0') whySay(why, why_cap, appdata_status_text(st));
    return st;
  }
  if (revOut != nullptr) *revOut = bumpRevLocked(project);
  return APPDATA_OK;
}

bool appDataGet(int index, const String& key, PsramString* out, char* why, size_t why_cap) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_APP));
    return false;
  }
  if (!appdata_key_ok(key.c_str(), key.length())) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_KEY));
    return false;
  }
  Lock lock(pdMS_TO_TICKS(4000));
  if (!lock.held) {
    whySay(why, why_cap, "存储忙，稍后再试");
    return false;
  }
  char name[STORAGE_NAME_MAX];
  dataNameFor(state->items[index].name, key, name, sizeof(name));
  String storedKey;
  if (!readDataRecord(name, &storedKey, out) || storedKey != key) {
    whySay(why, why_cap, "这个键还没有值");
    return false;
  }
  return true;
}

// 删一个键。**调用方必须拿着 Lock。**
appdata_status_t appDataRemoveLocked(int index, const String& key, bool* removed, char* why,
                                     size_t why_cap) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return APPDATA_ERR_APP;
  if (!appdata_key_ok(key.c_str(), key.length())) return APPDATA_ERR_KEY;
  char name[STORAGE_NAME_MAX];
  dataNameFor(state->items[index].name, key, name, sizeof(name));
  const storage_status_t st = StorageService::instance().erase(name);
  if (st != STORAGE_OK && st != STORAGE_ERR_NOT_FOUND) {
    whySay(why, why_cap, "删不掉这个键");
    return APPDATA_ERR_VALUE;
  }
  // 删一个本来就不存在的键不算改动：版本号不动，否则"我一个都没删"也会让别人的
  // 条件写失败。
  if (removed != nullptr) *removed = st == STORAGE_OK;
  return APPDATA_OK;
}

bool appDataRemove(int index, const String& key, char* why, size_t why_cap) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_APP));
    return false;
  }
  if (!appdata_key_ok(key.c_str(), key.length())) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_KEY));
    return false;
  }
  Lock lock(pdMS_TO_TICKS(4000));
  if (!lock.held) {
    whySay(why, why_cap, "存储忙，稍后再试");
    return false;
  }
  bool removed = false;
  const appdata_status_t st = appDataRemoveLocked(index, key, &removed, why, why_cap);
  if (st != APPDATA_OK) {
    if (why[0] == '\0') whySay(why, why_cap, appdata_status_text(st));
    return false;
  }
  if (removed) bumpRevLocked(state->items[index].name);
  return true;
}

appdata_status_t appDataRemoveRev(int index, const String& key, bool hasRev, const char* revText,
                                  size_t revLen, uint32_t* revOut, char* why, size_t why_cap) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return APPDATA_ERR_APP;
  if (!appdata_key_ok(key.c_str(), key.length())) return APPDATA_ERR_KEY;
  Lock lock(pdMS_TO_TICKS(4000));
  if (!lock.held) {
    whySay(why, why_cap, "存储忙，稍后再试");
    return APPDATA_ERR_VALUE;
  }
  const char* project = state->items[index].name;
  const appdata_status_t seen = checkRevLocked(project, hasRev, revText, revLen, revOut);
  if (seen == APPDATA_ERR_CONFLICT) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_CONFLICT));
    return seen;
  }
  if (seen != APPDATA_OK) {
    whySay(why, why_cap, "rev 要是十进制数字（比如 rev=7）");
    return seen;
  }
  bool removed = false;
  const appdata_status_t st = appDataRemoveLocked(index, key, &removed, why, why_cap);
  if (st != APPDATA_OK) {
    if (why[0] == '\0') whySay(why, why_cap, appdata_status_text(st));
    return st;
  }
  if (revOut != nullptr) *revOut = removed ? bumpRevLocked(project) : readRevLocked(project);
  return APPDATA_OK;
}

String appDataJson(int index) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return String(F("{\"ok\":false,\"message\":\"没有这个应用\"}"));
  char listing[4096];
  size_t listed = 0;
  StorageService::instance().list(listing, sizeof(listing), &listed);
  char prefix[40];
  snprintf(prefix, sizeof(prefix), "%s%s-", kDataPrefix, state->items[index].name);
  const size_t prefixLen = strlen(prefix);

  String out(F("{\"ok\":true,\"keys\":["));
  bool first = true;
  uint32_t total = 0;
  size_t pos = 0;
  char name[STORAGE_NAME_MAX];
  while (nextName(listing, listed, &pos, name, sizeof(name))) {
    if (strlen(name) == prefixLen + 8 && strncmp(name, prefix, prefixLen) == 0) {
      String key;
      PsramString value;
      if (readDataRecord(name, &key, &value)) {
        if (!first) out += ',';
        first = false;
        out += F("{\"key\":\"");
        // jsonEscape 只转义、不加引号——和 PortalRoutes 的 jsonString 一样，引号得自己写。
        jsonEscape(out, key.c_str(), key.length());
        out += '"';
        out += F(",\"bytes\":");
        out += String(static_cast<unsigned long>(value.length()));
        out += '}';
        total += static_cast<uint32_t>(value.length());
      }
    }
  }
  out += F("],\"bytes\":");
  out += String(static_cast<unsigned long>(total));
  out += F(",\"bytes_max\":");
  out += String(static_cast<unsigned long>(APPDATA_APP_BYTES));
  out += F(",\"keys_max\":");
  out += String(static_cast<unsigned long>(APPDATA_KEYS_MAX));
  out += F(",\"rev\":");
  out += String(static_cast<unsigned long>(appDataRev(index)));
  out += '}';
  return out;
}

uint32_t appDataRev(int index) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return 0;
  Lock lock;
  if (!lock.held) return 0;
  return readRevLocked(state->items[index].name);
}

namespace {

// 一个 PATCH 最多改 24 个键（和总键数同一个上限），留 4 个位置给"删掉的键"这种
// 不需要额外空间的项，也让一个 30 项的请求体在解析阶段就被拒绝，而不是写到一半。
constexpr size_t kPatchEntries = APPDATA_KEYS_MAX + 4;

struct PatchEntry {
  // 键最多 32 字节，用 String 就够了；值可能到 8 KB，必须留在 PSRAM 里。
  String key;
  PsramString value;
};

struct PatchCtx {
  PatchEntry entries[kPatchEntries];
  size_t count;
};

// PATCH 请求体的一个成员。**只检查不写**：调用方等整份请求体都过了才动 flash。
appdata_status_t patchCollect(void* user, const char* key, size_t key_len, const char* value,
                              size_t value_len) {
  PatchCtx* ctx = static_cast<PatchCtx*>(user);
  if (!appdata_key_ok(key, key_len)) return APPDATA_ERR_KEY;
  if (value_len > APPDATA_VALUE_MAX) return APPDATA_ERR_VALUE;
  // 同一个键在一个请求体里出现两次：最后一次说了算（HTTP 头也是这个规矩），
  // 但不能因此多算一次配额。
  for (size_t i = 0; i < ctx->count; ++i) {
    if (ctx->entries[i].key.length() == key_len &&
        memcmp(ctx->entries[i].key.c_str(), key, key_len) == 0) {
      ctx->entries[i].value.assign(value, value_len);
      return ctx->entries[i].value.length() == value_len ? APPDATA_OK : APPDATA_ERR_VALUE;
    }
  }
  if (ctx->count >= kPatchEntries) return APPDATA_ERR_KEYS;
  PatchEntry& slot = ctx->entries[ctx->count];
  // Arduino 的 String 没有 assign(ptr, len)，而且这里的 key 不一定以 NUL 结尾
  // （它是请求体里的一段），所以一个字节一个字节地接。
  slot.key.reserve(key_len);
  for (size_t i = 0; i < key_len; ++i) slot.key += key[i];
  slot.value.assign(value, value_len);
  if (slot.key.length() != key_len || slot.value.length() != value_len) return APPDATA_ERR_VALUE;
  ++ctx->count;
  return APPDATA_OK;
}

// `dels` 是逗号分隔的键名。空的项（"a,,b" 或者结尾的逗号）跳过；坏名字直接报错，
// 因为"我没删掉它"比"我悄悄忽略了你的意思"好。
size_t parseDelList(const String& dels, PatchEntry* out, size_t cap, bool* bad) {
  *bad = false;
  size_t n = 0;
  size_t i = 0;
  while (i <= dels.length()) {
    const int comma = dels.indexOf(',', i);
    const size_t end = comma < 0 ? dels.length() : static_cast<size_t>(comma);
    const size_t len = end - i;
    if (len > 0) {
      if (!appdata_key_ok(dels.c_str() + i, len)) {
        *bad = true;
        return n;
      }
      if (n >= cap) {
        *bad = true;
        return n;
      }
      out[n].key = String(dels.c_str() + i, static_cast<unsigned int>(len));
      ++n;
    }
    if (comma < 0) break;
    i = static_cast<size_t>(comma) + 1;
  }
  return n;
}

// 这个键现在占了多少字节。返回 -1 = 还没有这个键，-2 = 存储名撞了别人的键
// （哈希碰撞）。撞了必须拒绝：拿别人的旧长度去算配额，会让配额变成一个假数。
long dataBytesForKeyLocked(const char* project, const char* key, size_t key_len) {
  char name[STORAGE_NAME_MAX];
  dataNameFor(project, String(key, static_cast<unsigned int>(key_len)), name, sizeof(name));
  String stored;
  PsramString value;
  if (!readDataRecord(name, &stored, &value)) return -1;
  if (stored.length() != key_len || memcmp(stored.c_str(), key, key_len) != 0) return -2;
  return static_cast<long>(value.length());
}

bool writeRecordLocked(const char* project, const char* key, size_t key_len, const char* value,
                       size_t value_len) {
  char name[STORAGE_NAME_MAX];
  dataNameFor(project, String(key, static_cast<unsigned int>(key_len)), name, sizeof(name));
  PsramString record;
  if (!record.reserve(value_len + key_len + 8)) return false;
  record.append("v1\n", 3);
  record.append(key, key_len);
  record.append("\n", 1);
  record.append(value, value_len);
  return StorageService::instance().put(name, record.data(), record.length()) == STORAGE_OK;
}

// 8 KB 的转义暂存区放栈上会撑爆 HTTP 任务的栈，所以借一块堆内存，出函数自动还。
struct ScratchBuf {
  char* p;
  explicit ScratchBuf(size_t n) : p(static_cast<char*>(malloc(n))) {}
  ~ScratchBuf() {
    if (p != nullptr) free(p);
  }
  bool ok() const { return p != nullptr; }
};

}  // namespace

appdata_status_t appDataPatch(int index, const char* body, size_t len, const String& dels,
                              bool hasRev, const char* revText, size_t revLen, size_t* written,
                              size_t* removed, uint32_t* revOut, char* why, size_t why_cap) {
  if (written != nullptr) *written = 0;
  if (removed != nullptr) *removed = 0;
  if (revOut != nullptr) *revOut = 0;
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) {
    whySay(why, why_cap, appdata_status_text(APPDATA_ERR_APP));
    return APPDATA_ERR_APP;
  }
  Lock lock(pdMS_TO_TICKS(4000));
  if (!lock.held) {
    whySay(why, why_cap, "存储忙，稍后再试");
    return APPDATA_ERR_VALUE;
  }
  const char* project = state->items[index].name;
  const uint32_t current = readRevLocked(project);
  if (revOut != nullptr) *revOut = current;
  if (hasRev) {
    uint32_t want = 0;
    if (!appdata_rev_parse(revText, revLen, &want)) {
      whySay(why, why_cap, "rev 要是十进制数字（比如 rev=7）");
      return APPDATA_ERR_VALUE;
    }
    if (want != current) {
      whySay(why, why_cap, appdata_status_text(APPDATA_ERR_CONFLICT));
      return APPDATA_ERR_CONFLICT;
    }
  }

  ScratchBuf scratch(APPDATA_VALUE_MAX);
  if (!scratch.ok()) {
    whySay(why, why_cap, "内存不够，先别一次改这么多键");
    return APPDATA_ERR_VALUE;
  }
  PatchCtx ctx;
  ctx.count = 0;
  size_t pairs = 0;
  char parse_why[APPDATA_STATUS_MAX];
  parse_why[0] = '\0';
  const appdata_status_t walked =
      appdata_each_pair(body, len, patchCollect, &ctx, scratch.p, APPDATA_VALUE_MAX, &pairs,
                        parse_why, sizeof(parse_why));
  if (walked != APPDATA_OK) {
    whySay(why, why_cap, parse_why[0] != '\0' ? parse_why : appdata_status_text(walked));
    return walked;
  }

  PatchEntry dels_[kPatchEntries];
  bool bad_del = false;
  const size_t del_count = parseDelList(dels, dels_, kPatchEntries, &bad_del);
  if (bad_del) {
    whySay(why, why_cap, "dels 里有一个不像键名的东西（只收逗号分隔的键名）");
    return APPDATA_ERR_KEY;
  }
  if (ctx.count == 0 && del_count == 0) {
    // 空请求不算改动：版本号不动，否则别人的条件写会被一次"什么都没做"打回。
    return APPDATA_OK;
  }

  uint32_t used = 0;
  uint16_t keys = 0;
  usedByAppLocked(project, &used, &keys);
  int64_t used_adj = static_cast<int64_t>(used);
  int64_t keys_adj = static_cast<int64_t>(keys);

  // 先算删除：它们腾出来的空间可以被同一份请求体里的写入用掉。
  for (size_t i = 0; i < del_count; ++i) {
    const long old = dataBytesForKeyLocked(project, dels_[i].key.c_str(), dels_[i].key.length());
    if (old == -2) {
      whySay(why, why_cap, "键名和另一个键的存储名撞了，换一个键名");
      return APPDATA_ERR_KEY;
    }
    if (old >= 0) {
      used_adj -= old;
      keys_adj -= 1;
    }
  }
  // 再算写入。写入超过旧的量就按"替换后还要多占这么多"检查配额。
  for (size_t i = 0; i < ctx.count; ++i) {
    const long old = dataBytesForKeyLocked(project, ctx.entries[i].key.c_str(),
                                           ctx.entries[i].key.length());
    if (old == -2) {
      whySay(why, why_cap, "键名和另一个键的存储名撞了，换一个键名");
      return APPDATA_ERR_KEY;
    }
    const bool replacing = old >= 0;
    const int64_t room_used = old >= 0 ? used_adj - old : used_adj;
    const int64_t room_keys = old >= 0 ? keys_adj - 1 : keys_adj;
    const appdata_status_t fit = appdata_check_write(
        ctx.entries[i].value.length(),
        room_used < 0 ? 0 : static_cast<uint32_t>(room_used),
        room_keys < 0 ? 0 : static_cast<uint16_t>(room_keys), replacing);
    if (fit != APPDATA_OK) {
      whySay(why, why_cap, appdata_status_text(fit));
      return fit;
    }
    used_adj += ctx.entries[i].value.length();
    keys_adj = room_keys + 1;
  }

  // 到这里所有检查都过了，才动 flash。
  size_t erased = 0;
  for (size_t i = 0; i < del_count; ++i) {
    char name[STORAGE_NAME_MAX];
    dataNameFor(project, dels_[i].key, name, sizeof(name));
    const storage_status_t st = StorageService::instance().erase(name);
    if (st == STORAGE_OK) {
      ++erased;
    } else if (st != STORAGE_ERR_NOT_FOUND) {
      if (removed != nullptr) *removed = erased;
      if (revOut != nullptr) *revOut = erased > 0 ? bumpRevLocked(project) : current;
      whySay(why, why_cap, "删不掉其中一个键");
      return APPDATA_ERR_VALUE;
    }
  }
  size_t wrote = 0;
  for (size_t i = 0; i < ctx.count; ++i) {
    if (!writeRecordLocked(project, ctx.entries[i].key.c_str(), ctx.entries[i].key.length(),
                           ctx.entries[i].value.c_str(), ctx.entries[i].value.length())) {
      if (written != nullptr) *written = wrote;
      if (removed != nullptr) *removed = erased;
      // 已经删的、已经写的都得算数，所以版本号照样 +1：这个应用确实变了。
      if (revOut != nullptr) *revOut = bumpRevLocked(project);
      whySay(why, why_cap, "写 flash 失败（已经写进去前面那些键了，剩下的没写）");
      return APPDATA_ERR_VALUE;
    }
    ++wrote;
  }

  const uint32_t next = bumpRevLocked(project);
  if (revOut != nullptr) *revOut = next;
  if (written != nullptr) *written = wrote;
  if (removed != nullptr) *removed = erased;
  logLine("app %s patch: %u set, %u del (rev %lu)", project, static_cast<unsigned>(wrote),
          static_cast<unsigned>(erased), static_cast<unsigned long>(next));
  return APPDATA_OK;
}

bool appDataStats(int index, uint16_t* keys, uint32_t* bytes) {
  const ws_state_t* state = projectAt(index);
  if (state == nullptr) return false;
  if (keys != nullptr) *keys = 0;
  if (bytes != nullptr) *bytes = 0;
  Lock lock;
  uint32_t used = 0;
  uint16_t count = 0;
  usedByAppLocked(state->items[index].name, &used, &count);
  if (keys != nullptr) *keys = count;
  if (bytes != nullptr) *bytes = used;
  return true;
}

void persist(const char* why) {
  Lock lock;
  if (!lock.held) return;
  if (loadIndexLocked() && saveIndexLocked() && why != nullptr) logLine("persisted (%s)", why);
}

}  // namespace WorkspaceStore
