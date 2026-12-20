// StorageService -- LittleFS on the "littlefs" partition, fronting storage_core.
//
// The policy lives in protocol/storage_core.c and is tested on a PC. This is
// the part that cannot be: mounting, real files, and the mutex that makes the
// whole thing safe to call from two cores at once.
//
// Mounting is deliberately non-fatal. A board whose littlefs partition is
// damaged still boots, still serves the portal, and reports storage as
// unavailable rather than rebooting in a loop. formatOnFail=true is set
// anyway: a corrupt filesystem with no data worth keeping is worth
// reformatting once, and the alternative is a device that needs a USB cable
// and a serial console to come back.
#pragma once

#include "NativeText.h"

#include "Config.h"
#include "storage_core.h"

class CaptureLog;

// STORAGE_FLASH_ENABLED is 1 in the Arduino env and 0 in the napt env.
//
// The napt env builds Arduino as an IDF component against framework-espidf
// 4.4.7, whose LittleFS.cpp is wrapped in `#ifdef CONFIG_LITTLEFS_PAGE_SIZE`.
// That macro is set by the esp_littlefs IDF component, which 4.4.7 does not
// ship -- so the Arduino LittleFS library compiles to an EMPTY object there
// (same failure shape as essl_sdio.c, see vendor/README.md) and every
// fs::LittleFSFS symbol is missing at link time.
//
// Porting esp_littlefs into that env would mean maintaining a whole
// filesystem component for the one env that exists to prove lwIP NAPT works,
// and the napt env is not a shipping target. What it gets instead is the
// real storage_core with a null transport: every call returns
// STORAGE_ERR_NOT_MOUNTED, which is the exact behaviour the policy layer is
// already tested against. Nothing silently pretends to persist.
#if defined(IFLYTEK_IDF_APP)
#define STORAGE_FLASH_ENABLED 0
#else
#define STORAGE_FLASH_ENABLED 1
#endif

class StorageService {
 public:
  // The one instance every caller shares.
  static StorageService& instance();

  // Mounts LittleFS and allocates the store. Safe to call twice.
  bool begin(CaptureLog* log = nullptr);
  void end();

  bool mounted() const { return mounted_; }
  // True when this build has a filesystem at all. False in the napt env, so
  // the portal can say "not supported here" instead of "broken".
  bool available() const { return STORAGE_FLASH_ENABLED != 0; }
  // Bytes the partition reports free, and its total size. Zero when unmounted.
  //
  // LittleFS answers this by walking its metadata, which measured 1.24 s on
  // this board: /api/status spent almost all of its 1.3 s in these two
  // numbers, and storage_core's pre-write space check paid the same walk on
  // every single put. The figure is cached for kUsageTtlMs instead. It moves
  // by kilobytes over minutes, and a stale free-space readout is worth far
  // more than a template that takes a second to render.
  size_t freeBytes() const;
  size_t totalBytes() const;
  // Bytes the filesystem has used, i.e. total - free.
  size_t usedBytes() const;
  // Forces the next freeBytes()/usedBytes() to ask LittleFS again. Called
  // on mount; available for operations that knowingly move a lot of data.
  void invalidateUsage() { usage_valid_ = false; }

  // Thin forwarders. They acquire the mutex, call storage_core, release it.
  storage_status_t put(const char* name, const void* data, size_t len);
  storage_status_t get(const char* name, void* out, size_t cap, size_t* out_len);
  storage_status_t erase(const char* name);
  storage_status_t list(char* out, size_t cap, size_t* out_len);


  storage_status_t logAppend(const char* stream, const void* data, size_t len);
  storage_status_t logRead(const char* stream, size_t from, void* out,
                           size_t max_bytes, size_t* out_len, size_t* next_from);
  storage_status_t logTruncate(const char* stream);
  storage_status_t logStats(const char* stream, size_t* records, size_t* bytes);
  storage_status_t compact(const char* stream);

  storage_core_t* core() { return core_; }

 private:
  StorageService() = default;
  ~StorageService() = default;
  StorageService(const StorageService&) = delete;
  StorageService& operator=(const StorageService&) = delete;

  // Creates the two directories the store assumes exist. Returns false if
  // either could not be made and does not exist already.
  bool ensureDirs();
  void logLine(const char* fmt, ...);
  // Announces the mount state on the event bus so an open setup page stops
  // showing a stale free-space figure.
  void publishState(bool mounted);

  // Erases "<name>.tmp" leftovers: a write that lost power between writing the
  // bytes and the rename. Nothing in this codebase ends a name in ".tmp", so every
  // match is an interrupted write -- and leaving them means the stray half-file gets
  // listed, backed up and synced as if it were data.
  void sweepTemps();

  // Refresh the cached usage when it is missing or older than the TTL.
  void refreshUsage() const;

  // RAM mirror of the setting files.
  //
  // Every LittleFS open() on this board measured 60 ms and a 120-byte read
  // 24 ms (probe inside exportBundle, 2026-12-12). A backup export walks ~120
  // files, so it spent 10 s in the flash layer -- and while it did, an
  // occasional client saw the socket closed instead of a response. The whole
  // store is a few tens of KB and the board has 7.8 MB of PSRAM, so reads are
  // served from memory: each entry is read from flash once, then kept. Writes
  // update both copies, so the mirror can only be stale for a file written by
  // something that bypasses put()/erase() -- nothing does.
  // 192 个格子满了之后这张表就不再收新文件——知识库的正文块（4 KB 一个）排在
  // 一百八十个小设置文件后面，于是每次检索都回 flash 读一遍（每次 open 约 20 ms，
  // 十四个块 302 ms，96 个块就是 3.8 秒）。现在满了就按最近最少使用淘汰一个。
  static constexpr size_t kCacheSlots = 256;
  static constexpr size_t kCacheNameLen = 48;
  static constexpr size_t kCacheTotalMax = 512 * 1024;

  struct CacheSlot {
    char name[kCacheNameLen];
    uint8_t* data;
    uint16_t len;
    uint16_t cap;
    uint32_t used_at;  // millis() of the last hit or store: the eviction order
  };

  CacheSlot* cacheFind(const char* name);
  CacheSlot* cacheReserve(const char* name, size_t len);
  void cacheStore(const char* name, const void* data, size_t len);
  void cacheDrop(const char* name);
  void cacheDropSlot(CacheSlot* slot);
  CacheSlot* cacheOldest(CacheSlot* skip);
  void cacheWarm();
  static void cacheTaskEntry(void* arg);

  storage_core_t* core_ = nullptr;
  bool mounted_ = false;
  void* mutex_ = nullptr;  // SemaphoreHandle_t
  CaptureLog* log_ = nullptr;
  size_t total_ = 0;
  mutable size_t usage_free_ = 0;
  mutable size_t usage_used_ = 0;
  mutable uint32_t usage_at_ = 0;
  mutable bool usage_valid_ = false;

  static constexpr size_t kListCacheMax = 16384;
  CacheSlot* cache_ = nullptr;   // kCacheSlots entries, allocated on first use
  char* list_cache_ = nullptr;   // the root listing, read once
  size_t list_len_ = 0;          // 0 = stale, re-read on the next list()
  size_t cache_bytes_ = 0;       // payload bytes currently held
};
