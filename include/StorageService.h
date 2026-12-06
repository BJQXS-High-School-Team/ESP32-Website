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

#include <Arduino.h>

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
  size_t freeBytes() const;
  size_t totalBytes() const;
  // Bytes the filesystem has used, i.e. total - free.
  size_t usedBytes() const;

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

  storage_core_t* core_ = nullptr;
  bool mounted_ = false;
  void* mutex_ = nullptr;  // SemaphoreHandle_t
  CaptureLog* log_ = nullptr;
  size_t total_ = 0;
};
