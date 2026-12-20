#pragma once

#include "NativeText.h"
#include <stdlib.h>
#include <utility>

// A small LRU in PSRAM for the web proxy: the page's images, stylesheets and
// scripts are fetched once on our uplink and then handed back to the browser
// without a second round trip. Keys are the upstream identity of a resource
// (mode + host + path), values are the exact bytes we would have served, still
// gzip-compressed when the origin sent them that way, so a hit costs one copy.
//
// The lookup result owns a snapshot copy, so the HTTP portal, TLS portal and
// prefetch worker can use it concurrently without pinning a shared slot.
namespace ProxyCache {

struct Hit {
  char* data = nullptr;
  size_t len = 0;
  String type;
  bool gzip = false;
  Hit() = default;
  Hit(const Hit&) = delete;
  Hit& operator=(const Hit&) = delete;
  Hit(Hit&& other) noexcept
      : data(other.data), len(other.len), type(std::move(other.type)), gzip(other.gzip) {
    other.data = nullptr;
    other.len = 0;
  }
  ~Hit() { free(data); }
};

// Takes ownership of `data` (allocated with PSRAM caps or malloc). The entry is
// dropped when `len` is 0 or the cache is full and nothing can be evicted.
bool store(const String& key, char* data, size_t len, const String& type, bool gzip);

bool lookup(const String& key, Hit& hit);
void pin(const String& key);
void unpin(const String& key);

// A cache hit still needs the buffer to stay put while it is written out; the
// portal wraps that in this guard.
struct Pin {
  String key;
  explicit Pin(const String& k) : key(k) { pin(key); }
  ~Pin() { unpin(key); }
};

void clear();
size_t usedBytes();
size_t entryCount();

}  // namespace ProxyCache
