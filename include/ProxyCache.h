#pragma once

#include <Arduino.h>

// A small LRU in PSRAM for the web proxy: the page's images, stylesheets and
// scripts are fetched once on our uplink and then handed back to the browser
// without a second round trip. Keys are the upstream identity of a resource
// (mode + host + path), values are the exact bytes we would have served, still
// gzip-compressed when the origin sent them that way, so a hit costs one copy.
//
// Only the proxy calls in here, and only from the HTTP portal task, the TLS
// portal task and the prefetch task. Every entry is tracked by pointer for as
// long as `pin()` holds it, which is how the portal can safely write a cached
// buffer out after the cache has already moved on.
namespace ProxyCache {

struct Hit {
  const char* data = nullptr;
  size_t len = 0;
  const char* type = nullptr;
  const char* etag = nullptr;
  bool gzip = false;
};

// Takes ownership of `data` (allocated with PSRAM caps or malloc). The entry is
// dropped when `len` is 0 or the cache is full and nothing can be evicted.
bool store(const String& key, char* data, size_t len, const String& type, const String& etag,
           bool gzip);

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
