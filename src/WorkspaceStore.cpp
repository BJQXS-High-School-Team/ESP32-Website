#include "WorkspaceStore.h"

#include <stdio.h>
#include <string.h>

#include "PsramString.h"
#include "StorageService.h"
#include "workspace_core.h"

namespace {

SemaphoreHandle_t gMutex = nullptr;
CaptureLog* gLog = nullptr;
ws_state_t gState;
bool gLoaded = false;
bool gReady = false;

// 索引只占一个 storage 值：它本来就是"一条记录一个项目"的纯文本。
constexpr const char* kIndexName = "wsp";
constexpr const char* kBlobPrefix = "wsb";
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

bool loadIndexLocked() {
  if (gLoaded) return true;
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
      logLine("index unreadable (%s): %s - starting empty", ws_status_name(parsed), why);
      ok = false;
    }
  } else if (st != STORAGE_ERR_NOT_FOUND) {
    logLine("index read failed (%d) - starting empty", static_cast<int>(st));
    ok = false;
  }
  free(buf);
  if (!ok) ws_init(&gState);
  gLoaded = true;
  return ok;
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

// 正文有没有别的文件也在用：删项目/删文件时要问一句，否则会删掉别人还在用的内容。
bool hashStillUsedLocked(uint32_t hash, const ws_project_t* skip, int skipFile) {
  for (int p = 0; p < WS_MAX_PROJECTS; ++p) {
    const ws_project_t* proj = &gState.items[p];
    if (!proj->used) continue;
    for (int f = 0; f < WS_MAX_FILES; ++f) {
      if (!proj->files[f].used) continue;
      if (proj == skip && f == skipFile) continue;
      if (proj->files[f].hash == hash) return true;
    }
  }
  return false;
}

void dropBlobIfUnusedLocked(uint32_t hash, const ws_project_t* skip, int skipFile) {
  if (hashStillUsedLocked(hash, skip, skipFile)) return;
  char name[kNameMax];
  blobName(hash, name, sizeof(name));
  StorageService::instance().erase(name);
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
  loadIndexLocked();
  const int index = ws_create(&gState, name.c_str(), name.length(), title.c_str(), title.length(),
                              nowEpoch(), why, whyCap);
  if (index >= 0) {
    if (root.length() > 0) ws_set_root(&gState.items[index], root.c_str(), root.length());
    saveIndexLocked();
  }
  return index;
}

bool remove(int index, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
  ws_project_t* proj = (index >= 0 && index < WS_MAX_PROJECTS) ? &gState.items[index] : nullptr;
  if (proj == nullptr || !proj->used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  // 先把正文都记下来（ws_remove 会把结构清空），再从表里删。
  uint32_t hashes[WS_MAX_FILES];
  memset(hashes, 0, sizeof(hashes));
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (proj->files[f].used) hashes[f] = proj->files[f].hash;
  }
  const ws_status_t st = ws_remove(&gState, proj->name, strlen(proj->name));
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  for (int f = 0; f < WS_MAX_FILES; ++f) {
    if (hashes[f] != 0) dropBlobIfUnusedLocked(hashes[f], nullptr, -1);
  }
  saveIndexLocked();
  return true;
}

bool setTitle(int index, const String& title, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  const ws_status_t st = ws_set_title(&gState.items[index], title.c_str(), title.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  saveIndexLocked();
  return true;
}

bool setRoot(int index, const String& root, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  const ws_status_t st = ws_set_root(&gState.items[index], root.c_str(), root.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  saveIndexLocked();
  return true;
}

int findProject(const String& name) {
  Lock lock;
  if (!lock.held) return -1;
  loadIndexLocked();
  return ws_find(&gState, name.c_str(), name.length());
}

bool listFiles(int index, String* outJson, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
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
  loadIndexLocked();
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

bool writeFile(int index, const String& path, const char* data, size_t len, bool* changed,
               char* why, size_t whyCap) {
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
  loadIndexLocked();
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  ws_project_t* proj = &gState.items[index];
  const uint32_t hash = ws_hash(data, len);
  const int fi = ws_file_find(proj, path.c_str(), path.length());
  // 内容一模一样就不写：正文已经在 flash 上，索引也不该动（mtime 一刷新，
  // 版本时间线就变成"每次保存都变"的噪音）。
  if (fi >= 0 && proj->files[fi].hash == hash && proj->files[fi].bytes == len) return true;

  char name[kNameMax];
  blobName(hash, name, sizeof(name));
  bool stored = StorageService::instance().put(name, data, len) == STORAGE_OK;
  if (!stored) {
    // 已经有一模一样的正文（另一个文件先写的）也算成功。TOO_LARGE 同样是
    // "存在"的证据——probe 缓冲区只有 4 字节，任何真实文件都会超。
    size_t probe = 0;
    char scratch[4];
    const storage_status_t got =
        StorageService::instance().get(name, scratch, sizeof(scratch), &probe);
    stored = got == STORAGE_OK || got == STORAGE_ERR_TOO_LARGE;
  }
  if (!stored) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "写 flash 失败");
    logLine("blob write failed: %s (%u bytes)", path.c_str(), static_cast<unsigned>(len));
    return false;
  }

  const uint32_t oldHash = fi >= 0 ? proj->files[fi].hash : 0;
  bool didChange = false;
  const ws_status_t st = ws_file_put(proj, path.c_str(), path.length(), len, hash,
                                     nowEpoch(), &didChange);
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    dropBlobIfUnusedLocked(hash, nullptr, -1);
    return false;
  }
  if (didChange && oldHash != 0 && oldHash != hash) {
    const int nowAt = ws_file_find(proj, path.c_str(), path.length());
    dropBlobIfUnusedLocked(oldHash, proj, nowAt);
  }
  if (changed != nullptr) *changed = didChange;
  saveIndexLocked();
  return true;
}

bool removeFile(int index, const String& path, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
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
  const ws_status_t st = ws_file_remove(proj, path.c_str(), path.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  dropBlobIfUnusedLocked(hash, proj, fi);
  saveIndexLocked();
  return true;
}

bool renameFile(int index, const String& from, const String& to, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  const ws_status_t st = ws_file_rename(&gState.items[index], from.c_str(), from.length(),
                                       to.c_str(), to.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  saveIndexLocked();
  return true;
}

bool patchFile(int index, const String& path, const String& oldText, const String& newText,
               unsigned* hits, bool* changed, char* why, size_t whyCap) {
  if (hits != nullptr) *hits = 0;
  if (changed != nullptr) *changed = false;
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

bool snapshot(int index, const String& label, String* outId, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  // WS_VERSION_MAX is the ID's LENGTH, not its buffer: ws_version_add refuses a
  // buffer that has no room for the terminator, and that read as "参数不合法".
  // WS_VERSION_MAX is the ID's LENGTH, not its buffer: ws_version_add refuses a
  // buffer that has no room for the terminator, and that read as "参数不合法".
  const uint32_t now = nowEpoch();
  char base[12];
  base36(static_cast<unsigned long>(now), base, sizeof(base));
  ws_status_t st = WS_ERR_EXISTS;
  char id[WS_VERSION_MAX + 1] = {0};
  // Two snapshots inside one second would collide on the timestamp alone, and the
  // second one is the one the user just asked for. A one-letter suffix is enough
  // for 26 of them and still fits the 12-character budget.
  for (char suffix = 'a'; suffix <= 'z'; ++suffix) {
    snprintf(id, sizeof(id), "%s%c", base, suffix);
    st = ws_version_add(&gState.items[index], label.c_str(), label.length(), id, strlen(id), now);
    if (st == WS_OK) break;
  }
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  if (outId != nullptr) *outId = id;
  saveIndexLocked();
  return true;
}

bool publish(int index, const String& versionId, char* why, size_t whyCap) {
  Lock lock;
  if (!lock.held) return false;
  loadIndexLocked();
  if (index < 0 || index >= WS_MAX_PROJECTS || !gState.items[index].used) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个项目");
    return false;
  }
  const ws_status_t st = ws_publish(&gState.items[index], versionId.c_str(), versionId.length());
  if (st != WS_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", ws_status_text(st));
    return false;
  }
  saveIndexLocked();
  return true;
}

String projectJson(int index) {
  Lock lock;
  if (!lock.held) return String("{}");
  loadIndexLocked();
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
  out += quoted(proj->published, strlen(proj->published));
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
  loadIndexLocked();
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

const ws_state_t* core() {
  return &gState;
}

void persist(const char* why) {
  Lock lock;
  if (!lock.held) return;
  loadIndexLocked();
  saveIndexLocked();
  if (why != nullptr) logLine("persisted (%s)", why);
}

}  // namespace WorkspaceStore
