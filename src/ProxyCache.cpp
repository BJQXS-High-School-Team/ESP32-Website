#include <esp_attr.h>
#include "ProxyCache.h"

#include <esp_heap_caps.h>

#include "Config.h"
#include <mutex>

namespace {

struct Entry {
  String key;
  char* data = nullptr;
  size_t len = 0;
  String type;
  uint32_t stamp = 0;
  bool gzip = false;
  bool pinned = false;
};

EXT_RAM_BSS_ATTR Entry gEntries[WEB_PROXY_CACHE_MAX_ENTRIES];
size_t gCount = 0;
size_t gBytes = 0;
uint32_t gClock = 0;
std::mutex gCacheMutex;

void release(Entry& e) {
  if (e.data != nullptr) {
    free(e.data);
    e.data = nullptr;
  }
  gBytes -= e.len;
  e.len = 0;
  e.type = "";
  e.key = "";
  e.gzip = false;
  e.pinned = false;
}

// Oldest unpinned entry, or nullptr when everything is in flight.
int oldest() {
  int pick = -1;
  for (size_t i = 0; i < gCount; ++i) {
    if (gEntries[i].pinned) continue;
    if (pick < 0 || gEntries[i].stamp < gEntries[pick].stamp) pick = static_cast<int>(i);
  }
  return pick;
}

int find(const String& key) {
  for (size_t i = 0; i < gCount; ++i) {
    if (gEntries[i].key == key) return static_cast<int>(i);
  }
  return -1;
}

}  // namespace

bool ProxyCache::store(const String& key, char* data, size_t len, const String& type,
                       bool gzip) {
  std::lock_guard<std::mutex> lock(gCacheMutex);
  if (data == nullptr || len == 0 || len > WEB_PROXY_CACHE_ITEM) {
    if (data != nullptr) free(data);
    return false;
  }
  const int existing = find(key);
  if (existing >= 0) {
    // Replacing a pinned entry would free the bytes the portal is writing out.
    if (gEntries[existing].pinned) {
      free(data);
      return false;
    }
    release(gEntries[existing]);
    gCount--;
    gEntries[existing] = gEntries[gCount];
  }
  // Make room: evict by age until the new entry fits.
  while (gBytes + len > WEB_PROXY_CACHE_BYTES) {
    const int victim = oldest();
    if (victim < 0) break;
    release(gEntries[victim]);
    gEntries[victim] = gEntries[--gCount];
  }
  if (gBytes + len > WEB_PROXY_CACHE_BYTES) {
    free(data);
    return false;
  }
  if (gCount >= WEB_PROXY_CACHE_MAX_ENTRIES) {
    const int victim = oldest();
    if (victim < 0) {
      free(data);
      return false;
    }
    release(gEntries[victim]);
    gEntries[victim] = gEntries[--gCount];
  }
  Entry& e = gEntries[gCount++];
  e.key = key;
  e.data = data;
  e.len = len;
  e.type = type;
  e.gzip = gzip;
  e.pinned = false;
  e.stamp = ++gClock;
  gBytes += len;
  return true;
}

bool ProxyCache::lookup(const String& key, Hit& hit) {
  std::lock_guard<std::mutex> lock(gCacheMutex);
  const int i = find(key);
  if (i < 0) return false;
  Entry& e = gEntries[i];
  e.stamp = ++gClock;
  char* copy = nullptr;
  if (e.len != 0) {
    copy = static_cast<char*>(heap_caps_malloc(e.len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (copy == nullptr) copy = static_cast<char*>(malloc(e.len));
  }
  if (e.len != 0 && copy == nullptr) return false;
  if (copy != nullptr) memcpy(copy, e.data, e.len);
  free(hit.data);
  hit.data = copy;
  hit.len = e.len;
  hit.type = e.type;
  hit.gzip = e.gzip;
  return true;
}

void ProxyCache::pin(const String& key) {
  std::lock_guard<std::mutex> lock(gCacheMutex);
  const int i = find(key);
  if (i >= 0) gEntries[i].pinned = true;
}

void ProxyCache::unpin(const String& key) {
  std::lock_guard<std::mutex> lock(gCacheMutex);
  const int i = find(key);
  if (i >= 0) gEntries[i].pinned = false;
}

void ProxyCache::clear() {
  std::lock_guard<std::mutex> lock(gCacheMutex);
  for (size_t i = 0; i < gCount; ++i) release(gEntries[i]);
  gCount = 0;
  gBytes = 0;
}

size_t ProxyCache::usedBytes() {
  std::lock_guard<std::mutex> lock(gCacheMutex);
  return gBytes;
}

size_t ProxyCache::entryCount() {
  std::lock_guard<std::mutex> lock(gCacheMutex);
  return gCount;
}
