#include "TlsMem.h"

#include <Arduino.h>

#include "esp_heap_caps.h"
#include "mbedtls/platform.h"

namespace {

bool gInstalled = false;
unsigned gLive = 0;
unsigned gBytes = 0;
unsigned gPeakBytes = 0;
unsigned gFailures = 0;

// 512 B 以下留在内部堆：硬件 AES/SHA 的 DMA 描述符与状态机缓冲必须能被 DMA
// 直接访问，放 PSRAM 会在握手成功之后死在加解密上（比失败更难查）。
constexpr size_t kSmallLimit = 512;

void* tlsCalloc(size_t n, size_t size) {
  if (n == 0 || size == 0) return nullptr;
  const size_t total = n * size;
  void* p = nullptr;
  if (total > kSmallLimit) {
    p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  if (p == nullptr) {
    p = heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  if (p == nullptr) {
    ++gFailures;
    Serial.printf("[tlsmem] %u B refused (int free=%u largest=%u psram=%u)\n",
                  static_cast<unsigned>(total),
                  static_cast<unsigned>(ESP.getFreeHeap()),
                  static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    return nullptr;
  }
  ++gLive;
  gBytes += static_cast<unsigned>(total);
  if (gBytes > gPeakBytes) gPeakBytes = gBytes;
  return p;
}

void tlsFree(void* p) {
  if (p == nullptr) return;
  const size_t total = heap_caps_get_allocated_size(p);
  if (gLive > 0) --gLive;
  gBytes = (gBytes > total) ? gBytes - static_cast<unsigned>(total) : 0;
  heap_caps_free(p);
}

}  // namespace

namespace TlsMem {

void install() {
  if (gInstalled) return;
  gInstalled = true;
  mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
}

Stats stats() {
  Stats s{};
  s.live = gLive;
  s.bytes = gBytes;
  s.peakBytes = gPeakBytes;
  s.failures = gFailures;
  return s;
}

}  // namespace TlsMem
