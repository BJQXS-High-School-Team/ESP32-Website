#include "StorageService.h"

#include <stdarg.h>
#include <cstring>

#include "CaptureLog.h"
#include "Config.h"
#include "EventBus.h"

#if STORAGE_FLASH_ENABLED

#include <FS.h>
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>

#endif  // STORAGE_FLASH_ENABLED

namespace {

bool gListComplete = false;  // Set by the transport under the storage mutex.

#if STORAGE_FLASH_ENABLED

// The single definition of where the filesystem is mounted. It has to be a
// prefix rather than "/" so the ESP-IDF VFS entry does not collide with the
// rest of the system, and it has to appear in two places: LittleFS.begin(),
// and fs_list_names() below, which is the one transport call that does not go
// through Arduino's File layer and therefore does not inherit the prefix.
constexpr const char* kMountPoint = "/littlefs";
constexpr const char* kPartitionLabel = "littlefs";

bool partitionIsErased() {
  const esp_partition_t* partition =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, kPartitionLabel);
  if (partition == nullptr) return false;

  uint8_t block[1024];
  for (size_t offset = 0; offset < partition->size; offset += sizeof(block)) {
    const size_t remaining = partition->size - offset;
    const size_t count = remaining < sizeof(block) ? remaining : sizeof(block);
    if (esp_partition_read_raw(partition, offset, block, count) != ESP_OK) return false;
    for (size_t i = 0; i < count; ++i) {
      if (block[i] != 0xff) return false;
    }
    if ((offset & 0xffff) == 0) vTaskDelay(1);
  }
  return true;
}

// The vtable implementations. Every one of them returns bytes or a negative
// value and none of them is reentrant -- StorageService holds the mutex.
//
// fs::File is heap-allocated per handle because storage_core keeps the handle
// alive across several reads and a File in a fixed array would be a resource
// leak waiting to happen if a close were ever missed. The array plus the
// per-entry in_use flag is what keeps that from happening.

constexpr int kMaxHandles = 4;

struct FsHandle {
  File file;
  bool in_use = false;
};

FsHandle g_handles[kMaxHandles];

int fs_open_read(void*, const char* path) {
  for (int i = 0; i < kMaxHandles; ++i) {
    if (g_handles[i].in_use) continue;
    g_handles[i].file = LittleFS.open(path, FILE_READ);
    if (!g_handles[i].file) return -1;
    g_handles[i].in_use = true;
    return i;
  }
  return -1;
}

int fs_read(void*, int handle, void* buf, size_t len) {
  if (handle < 0 || handle >= kMaxHandles || !g_handles[handle].in_use) return -1;
  const int got = g_handles[handle].file.read((uint8_t*)buf, len);
  if (got < 0) return -1;
  return got;
}

void fs_close(void*, int handle) {
  if (handle < 0 || handle >= kMaxHandles || !g_handles[handle].in_use) return;
  g_handles[handle].file.close();
  g_handles[handle].in_use = false;
}

int fs_write_all(void*, const char* path, const void* data, size_t len) {
  File f = LittleFS.open(path, FILE_WRITE);
  if (!f) return -1;
  size_t written = 0;
  if (len > 0 && data != nullptr) {
    written = f.write((const uint8_t*)data, len);
    if (written != len) {
      f.close();
      LittleFS.remove(path);
      return -1;
    }
  }
  f.close();
  return (int)written;
}

int fs_append(void*, const char* path, const void* data, size_t len) {
  File f = LittleFS.open(path, FILE_APPEND);
  if (!f) return -1;
  const size_t written = f.write((const uint8_t*)data, len);
  f.close();
  if (written != len) return -1;
  return (int)written;
}

int fs_remove(void*, const char* path) { return LittleFS.remove(path) ? 0 : -1; }

int fs_rename(void*, const char* src, const char* dst) {
  return LittleFS.rename(src, dst) ? 0 : -1;
}

size_t fs_free_bytes(void*) {
  // StorageService::freeBytes() is the cached one. Going to LittleFS here meant
  // every put paid a full metadata walk (~1.2 s) just to decide whether there
  // was room -- and a write that does not fit still fails inside storage_core
  // with ERR_NO_SPACE, so the check never had to be exact.
  return StorageService::instance().freeBytes();
}

// Size of an already open handle. storage_get() only asks for a separate stat
// when this is missing -- and on LittleFS that stat is a second open/close. With
// ~100 ms per open on this board (94 objects -> 18 s for one /api/sync/export)
// the difference is half of the whole request.
int fs_size_of(void*, int handle, size_t* out) {
  if (handle < 0 || handle >= kMaxHandles || !g_handles[handle].in_use) return -1;
  if (out == nullptr) return -1;
  *out = static_cast<size_t>(g_handles[handle].file.size());
  return 0;
}

int fs_size(void*, const char* path, size_t* out) {
  if (!LittleFS.exists(path)) return -1;
  File f = LittleFS.open(path, FILE_READ);
  if (!f) return -1;
  *out = f.size();
  f.close();
  return 0;
}

int fs_list_names(void*, const char* dir, char* out, size_t cap, size_t* out_len) {
  // opendir() goes straight to the VFS mount, so the base path LittleFS.begin()
  // registered has to be prepended by hand. Every other transport call uses
  // LittleFS.open/exists/remove/rename, which apply it themselves. Missing this
  // is what made every listing answer STORAGE_ERR_IO on a mounted, healthy
  // filesystem -- and the page store read it as "no pages" for good.
  String full = String(kMountPoint);
  if (dir == nullptr || dir[0] != '/') full += '/';
  if (dir != nullptr) full += dir;
  DIR* d = opendir(full.c_str());
  if (d == nullptr) return -1;
  size_t written = 0;
  int count = 0;
  struct dirent* entry = nullptr;
  errno = 0;
  while ((entry = readdir(d)) != nullptr) {
    if (entry->d_name[0] == '.') continue;  // . and .. and dotfiles
    const size_t name_len = strlen(entry->d_name);
    if (written + name_len + 1 >= cap) break;
    memcpy(out + written, entry->d_name, name_len);
    written += name_len;
    out[written++] = '\n';
    ++count;
  }
  const bool complete = entry == nullptr;
  const int readError = errno;
  closedir(d);
  if (complete && readError != 0) return -1;
  gListComplete = complete;
  out[written] = '\0';
  if (out_len != nullptr) *out_len = written;
  return count;
}

storage_transport_t make_transport() {
  storage_transport_t t;
  memset(&t, 0, sizeof(t));
  t.open_read = fs_open_read;
  t.read = fs_read;
  t.close = fs_close;
  t.write_all = fs_write_all;
  t.append = fs_append;
  t.remove = fs_remove;
  t.rename = fs_rename;
  t.free_bytes = fs_free_bytes;
  t.size = fs_size;
  t.size_of = fs_size_of;
  t.list_names = fs_list_names;
  t.ctx = NULL;
  return t;
}

#endif  // STORAGE_FLASH_ENABLED

}  // namespace

StorageService& StorageService::instance() {
  static StorageService svc;
  return svc;
}

void StorageService::logLine(const char* fmt, ...) {
  if (log_ == nullptr) return;
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  log_->add(CAP_HTTP, String("storage"), String("littlefs"), 0, String(buf), 0);
}

void StorageService::sweepTemps() {
  constexpr size_t kListingCap = 6 * 1024;
  char* listing = static_cast<char*>(malloc(kListingCap));
  if (listing == nullptr) {
    logLine("no room to sweep temp files");
    return;
  }
  size_t listed = 0;
  size_t swept = 0;
  if (storage_list(core_, listing, kListingCap, &listed) == STORAGE_OK) {
    size_t pos = 0;
    while (pos < listed) {
      const char* line = listing + pos;
      const char* nl = static_cast<const char*>(memchr(line, '\n', listed - pos));
      if (nl == nullptr) break;
      const size_t len = static_cast<size_t>(nl - line);
      pos += len + 1;
      if (len == 0 || len >= STORAGE_NAME_MAX) continue;
      char name[STORAGE_NAME_MAX];
      memcpy(name, line, len);
      name[len] = '\0';
      if (!storage_temp_name(name, len)) continue;
      if (storage_erase(core_, name) == STORAGE_OK) ++swept;
    }
  }
  free(listing);
  // Silent when there is nothing to clean: this runs at every boot.
  if (swept > 0) logLine("swept %u temp file(s) left by an interrupted write", (unsigned)swept);
}

void StorageService::publishState(bool mounted) {
  char payload[96];
  snprintf(payload, sizeof(payload), "{\"mounted\":%s,\"total\":%lu,\"free\":%lu}",
           mounted ? "true" : "false", static_cast<unsigned long>(total_),
           static_cast<unsigned long>(freeBytes()));
  EventBus::publish(EVENT_TOPIC_STORAGE, payload, strlen(payload));
}

bool StorageService::ensureDirs() {
#if !STORAGE_FLASH_ENABLED
  return false;
#else
  if (!LittleFS.exists("/cfg") && !LittleFS.mkdir("/cfg")) return false;
  if (!LittleFS.exists("/log") && !LittleFS.mkdir("/log")) return false;
  return true;
#endif
}

bool StorageService::begin(CaptureLog* log) {
  if (log != nullptr) log_ = log;
#if !STORAGE_FLASH_ENABLED
  // No LittleFS in this build (see the STORAGE_FLASH_ENABLED comment in the
  // header). Stay unmounted so every forwarder returns NOT_MOUNTED, which is
  // the truth: nothing here can persist.
  logLine("no filesystem in this build; storage unavailable");
  return false;
#else
  if (core_ != nullptr) return mounted_;
  if (mutex_ == nullptr) mutex_ = (void*)xSemaphoreCreateRecursiveMutex();
  if (mutex_ == nullptr) {
    logLine("no mutex; storage disabled");
    return false;
  }
  // Provision a factory-erased partition only. An existing volume can fail
  // to mount after a read fault, and formatting it would destroy recovery data.
  if (!LittleFS.begin(false, kMountPoint, 10, kPartitionLabel) &&
      !(partitionIsErased() && LittleFS.begin(true, kMountPoint, 10, kPartitionLabel))) {
    logLine("mount failed; existing flash left intact");
    return false;
  }
  if (!ensureDirs()) {
    logLine("cannot create /cfg or /log");
    return false;
  }
  const storage_transport_t transport = make_transport();
  core_ = storage_core_new(&transport);
  if (core_ == nullptr) {
    logLine("out of memory for the store");
    return false;
  }
  total_ = LittleFS.totalBytes();
  mounted_ = true;
  invalidateUsage();
  storage_core_set_mounted(core_, true);
  sweepTemps();
  logLine("mounted %u KB total, %u KB free", (unsigned)(total_ / 1024),
          (unsigned)(freeBytes() / 1024));
  // Read every setting file once in the background: the first backup export
  // after a boot then costs milliseconds instead of ten seconds.
  if (xTaskCreate(cacheTaskEntry, "fs_cache", 7168, this, 1, nullptr) != pdPASS) {
    logLine("cache: warm task did not start");
  }
  // The setup page shows free space. Without this it learned the number only when
  // its five-second timer came round, which is up to five seconds of a page
  // claiming a filesystem that is not there yet.
  publishState(true);
  return true;
#endif
}

void StorageService::end() {
  if (core_ != nullptr) {
    storage_core_set_mounted(core_, false);
    storage_core_free(core_);
    core_ = nullptr;
  }
#if STORAGE_FLASH_ENABLED
  for (int i = 0; i < kMaxHandles; ++i) {
    if (g_handles[i].in_use) {
      g_handles[i].file.close();
      g_handles[i].in_use = false;
    }
  }
  if (mounted_) {
    LittleFS.end();
    mounted_ = false;
  }
#else
  mounted_ = false;
#endif
}

// Long enough that a status page, a write and a monitor sample share one walk;
// short enough that a page which just wrote a file and re-reads the number is
// not visibly wrong.
static constexpr uint32_t kUsageTtlMs = 30000;

void StorageService::refreshUsage() const {
#if !STORAGE_FLASH_ENABLED
  usage_free_ = 0;
  usage_used_ = 0;
#else
  if (!mounted_) {
    usage_free_ = 0;
    usage_used_ = 0;
  } else {
    const size_t total = LittleFS.totalBytes();
    const size_t used = LittleFS.usedBytes();
    usage_used_ = used;
    usage_free_ = total > used ? total - used : 0;
  }
#endif
  usage_at_ = millis();
  usage_valid_ = true;
}

size_t StorageService::freeBytes() const {
  if (!usage_valid_ || (uint32_t)(millis() - usage_at_) >= kUsageTtlMs) {
    refreshUsage();
  }
  return usage_free_;
}

size_t StorageService::totalBytes() const { return mounted_ ? total_ : 0; }

size_t StorageService::usedBytes() const {
  if (!usage_valid_ || (uint32_t)(millis() - usage_at_) >= kUsageTtlMs) {
    refreshUsage();
  }
  return usage_used_;
}

// One macro per forwarder rather than eight copies of lock/unlock: the locking
// discipline is the thing that has to stay identical, so it lives in one place.
#define STORAGE_LOCKED(call)                                                  \
  do {                                                                        \
    if (mutex_ == nullptr || !mounted_) return STORAGE_ERR_NOT_MOUNTED;       \
    xSemaphoreTakeRecursive((SemaphoreHandle_t)mutex_, portMAX_DELAY);        \
    const storage_status_t result = (call);                                   \
    xSemaphoreGiveRecursive((SemaphoreHandle_t)mutex_);                       \
    return result;                                                            \
  } while (0)

storage_status_t StorageService::put(const char* name, const void* data, size_t len) {
  if (mutex_ == nullptr || !mounted_) return STORAGE_ERR_NOT_MOUNTED;
  xSemaphoreTakeRecursive(static_cast<SemaphoreHandle_t>(mutex_), portMAX_DELAY);
  const storage_status_t result = storage_put(core_, name, data, len);
  if (result == STORAGE_OK) {
    cacheStore(name, data, len);
    list_len_ = 0;  // a new name may have appeared
  }
  xSemaphoreGiveRecursive(static_cast<SemaphoreHandle_t>(mutex_));
  return result;
}

// --- the RAM mirror -------------------------------------------------------

StorageService::CacheSlot* StorageService::cacheFind(const char* name) {
  if (cache_ == nullptr || name == nullptr) return nullptr;
  for (size_t i = 0; i < kCacheSlots; ++i) {
    if (cache_[i].name[0] != '\0' && std::strcmp(cache_[i].name, name) == 0) {
      cache_[i].used_at = millis();
      return &cache_[i];
    }
  }
  return nullptr;
}

// Free one entry's body (the cell itself stays, empty, ready to be reused).
void StorageService::cacheDropSlot(CacheSlot* slot) {
  if (slot == nullptr) return;
  if (slot->data != nullptr) {
    cache_bytes_ -= slot->cap;
    heap_caps_free(slot->data);
  }
  slot->data = nullptr;
  slot->cap = 0;
  slot->len = 0;
  slot->used_at = 0;
  slot->name[0] = '\0';
}

// The least recently used entry, skipping `skip` so reserving a cell never
// chooses the cell it is about to fill. millis() wraps every 49 days, so the
// comparison is signed.
StorageService::CacheSlot* StorageService::cacheOldest(StorageService::CacheSlot* skip) {
  CacheSlot* victim = nullptr;
  if (cache_ == nullptr) return nullptr;
  for (size_t i = 0; i < kCacheSlots; ++i) {
    CacheSlot* s = &cache_[i];
    if (s == skip || s->name[0] == '\0') continue;
    if (victim == nullptr ||
        static_cast<int32_t>(s->used_at - victim->used_at) < 0) {
      victim = s;
    }
  }
  return victim;
}

StorageService::CacheSlot* StorageService::cacheReserve(const char* name, size_t len) {
  if (name == nullptr || len == 0 || len > 0xFFFF || std::strlen(name) >= kCacheNameLen) {
    return nullptr;
  }
  if (cache_ == nullptr) {
    void* raw = heap_caps_calloc(kCacheSlots, sizeof(CacheSlot),
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (raw == nullptr) raw = calloc(kCacheSlots, sizeof(CacheSlot));
    if (raw == nullptr) return nullptr;
    cache_ = static_cast<CacheSlot*>(raw);
  }
  CacheSlot* slot = cacheFind(name);
  if (slot == nullptr) {
    // A new file: take the first free cell. When there is none, take the one
    // nobody has looked at for the longest -- before this, a full table meant
    // "this file is never cached", and the knowledge-base chunks were the ones
    // that paid for it.
    for (size_t i = 0; i < kCacheSlots; ++i) {
      if (cache_[i].name[0] == '\0') {
        slot = &cache_[i];
        break;
      }
    }
    if (slot == nullptr) {
      slot = cacheOldest(nullptr);
      if (slot == nullptr) return nullptr;
      // One line every so often: an eviction is normal once the table is warm,
      // but a steady stream of them would mean the table is too small.
      static uint32_t evicted = 0;
      if ((++evicted & 0x3F) == 1) {
        logLine("cache: evicted %s after %u drop(s)", slot->name,
                static_cast<unsigned>(evicted));
      }
      cacheDropSlot(slot);
    }
  } else if (slot->cap >= len) {
    slot->used_at = millis();
    return slot;
  }
  // The byte budget is a second wall: evict until this one fits.
  const size_t extra = len > (slot->cap) ? len - slot->cap : 0;
  while (cache_bytes_ + extra > kCacheTotalMax) {
    CacheSlot* victim = cacheOldest(slot);
    if (victim == nullptr) return nullptr;
    cacheDropSlot(victim);
  }
  uint8_t* fresh = static_cast<uint8_t*>(
      heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (fresh == nullptr) fresh = static_cast<uint8_t*>(malloc(len));
  if (fresh == nullptr) return nullptr;
  if (slot->data != nullptr) {
    cache_bytes_ -= slot->cap;
    heap_caps_free(slot->data);
  }
  slot->data = fresh;
  slot->cap = static_cast<uint16_t>(len);
  slot->len = 0;
  slot->used_at = millis();
  std::snprintf(slot->name, sizeof(slot->name), "%s", name);
  cache_bytes_ += len;
  return slot;
}

void StorageService::cacheStore(const char* name, const void* data, size_t len) {
  CacheSlot* slot = cacheReserve(name, len);
  if (slot == nullptr) return;
  if (len > 0 && data != nullptr) std::memcpy(slot->data, data, len);
  slot->len = static_cast<uint16_t>(len);
}

void StorageService::cacheDrop(const char* name) {
  cacheDropSlot(cacheFind(name));
}

// Read every setting file once, so the first export after a boot does not pay
// 60 ms per open. Runs in its own task: it is 120 flash reads and the portal
// must keep answering while it happens.
void StorageService::cacheWarm() {
  // Both buffers live in PSRAM: an 8 KB listing on a 6 KB task stack is what
  // overflowed it the first time (`A stack overflow in task fs_cache`).
  char* listing = static_cast<char*>(
      heap_caps_malloc(8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (listing == nullptr) listing = static_cast<char*>(malloc(8192));
  uint8_t* buf = static_cast<uint8_t*>(
      heap_caps_malloc(8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (buf == nullptr) buf = static_cast<uint8_t*>(malloc(8192));
  if (listing == nullptr || buf == nullptr) {
    free(listing);
    free(buf);
    return;
  }
  size_t listed = 0;
  if (list(listing, 8192, &listed) != STORAGE_OK) {
    free(listing);
    free(buf);
    return;
  }
  size_t pos = 0;
  size_t warmed = 0;
  char name[64];
  while (pos < listed) {
    size_t n = 0;
    while (pos + n < listed && listing[pos + n] != '\n') ++n;
    const size_t take = n < sizeof(name) - 1 ? n : sizeof(name) - 1;
    std::memcpy(name, listing + pos, take);
    name[take] = '\0';
    pos += n + 1;
    if (name[0] == '\0') continue;
    size_t got = 0;
    if (get(name, buf, 8192, &got) == STORAGE_OK) ++warmed;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  free(listing);
  free(buf);
  logLine("cache: warmed %u file(s), %u B in ram",
          static_cast<unsigned>(warmed), static_cast<unsigned>(cache_bytes_));
}

void StorageService::cacheTaskEntry(void* arg) {
  static_cast<StorageService*>(arg)->cacheWarm();
  vTaskDelete(nullptr);
}

storage_status_t StorageService::get(const char* name, void* out, size_t cap,
                                     size_t* out_len) {
  if (mutex_ == nullptr || !mounted_) return STORAGE_ERR_NOT_MOUNTED;
  xSemaphoreTakeRecursive(static_cast<SemaphoreHandle_t>(mutex_), portMAX_DELAY);
  storage_status_t result = STORAGE_OK;
  CacheSlot* slot = out != nullptr ? cacheFind(name) : nullptr;
  if (slot != nullptr) {
    if (slot->len > cap) {
      result = STORAGE_ERR_TOO_LARGE;
    } else {
      if (slot->len > 0) std::memcpy(out, slot->data, slot->len);
      if (out_len != nullptr) *out_len = slot->len;
    }
  } else {
    result = storage_get(core_, name, out, cap, out_len);
    if (result == STORAGE_OK && out != nullptr) {
      cacheStore(name, out, out_len != nullptr ? *out_len : 0);
    }
  }
  xSemaphoreGiveRecursive(static_cast<SemaphoreHandle_t>(mutex_));
  return result;
}

storage_status_t StorageService::erase(const char* name) {
  if (mutex_ == nullptr || !mounted_) return STORAGE_ERR_NOT_MOUNTED;
  xSemaphoreTakeRecursive(static_cast<SemaphoreHandle_t>(mutex_), portMAX_DELAY);
  const storage_status_t result = storage_erase(core_, name);
  if (result == STORAGE_OK) {
    cacheDrop(name);
    list_len_ = 0;
  }
  xSemaphoreGiveRecursive(static_cast<SemaphoreHandle_t>(mutex_));
  return result;
}

storage_status_t StorageService::list(char* out, size_t cap, size_t* out_len) {
  if (out_len != nullptr) *out_len = 0;
  if (mutex_ == nullptr || !mounted_) return STORAGE_ERR_NOT_MOUNTED;
  if (out == nullptr || cap == 0) return STORAGE_ERR_INVALID_NAME;
  // The root listing is 120 names and re-reading it from LittleFS costs 400 ms,
  // which was the last slow part of a backup export. Read it once, keep it in
  // PSRAM, drop the copy whenever a file appears or disappears.
  xSemaphoreTakeRecursive(static_cast<SemaphoreHandle_t>(mutex_), portMAX_DELAY);
  storage_status_t rc = STORAGE_OK;
  size_t len = 0;
  if (list_len_ != 0) {
    len = list_len_ < cap - 1 ? list_len_ : cap - 1;
    while (len > 0 && list_cache_[len - 1] != '\n') --len;
    memcpy(out, list_cache_, len);
    out[len] = '\0';
  } else {
    gListComplete = false;
    rc = storage_list(core_, out, cap, &len);
    if (rc == STORAGE_OK && gListComplete && len > 0 && len < kListCacheMax) {
      if (list_cache_ == nullptr) {
        list_cache_ = static_cast<char*>(
            heap_caps_malloc(kListCacheMax, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      }
      if (list_cache_ != nullptr) {
        memcpy(list_cache_, out, len);
        list_cache_[len] = '\0';
        list_len_ = len;
      }
    }
  }
  xSemaphoreGiveRecursive(static_cast<SemaphoreHandle_t>(mutex_));
  if (out_len != nullptr) *out_len = len;
  return rc;
}

storage_status_t StorageService::logAppend(const char* stream, const void* data,
                                           size_t len) {
  STORAGE_LOCKED(storage_log_append(core_, stream, data, len));
}

storage_status_t StorageService::logRead(const char* stream, size_t from, void* out,
                                         size_t max_bytes, size_t* out_len,
                                         size_t* next_from) {
  STORAGE_LOCKED(storage_log_read(core_, stream, from, out, max_bytes, out_len,
                                  next_from));
}

storage_status_t StorageService::logTruncate(const char* stream) {
  STORAGE_LOCKED(storage_log_truncate(core_, stream));
}

storage_status_t StorageService::logStats(const char* stream, size_t* records,
                                          size_t* bytes) {
  STORAGE_LOCKED(storage_log_stats(core_, stream, records, bytes));
}

storage_status_t StorageService::compact(const char* stream) {
  STORAGE_LOCKED(storage_compact(core_, stream));
}

#undef STORAGE_LOCKED
