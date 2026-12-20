#include "snapshot.hpp"
#include <cstdio>
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

size_t diagnostics::snapshot(char* dst, size_t capacity) {
    if (!dst || !capacity) return 0;
    multi_heap_info_t ram{}, ext{};
    heap_caps_get_info(&ram, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const bool psram = esp_psram_is_initialized();
    if (psram) heap_caps_get_info(&ext, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const int n = snprintf(dst, capacity,
        "{\"uptime_ms\":%lld,\"reset_reason\":%d,\"internal_free\":%zu,"
        "\"internal_largest\":%zu,\"internal_min\":%zu,\"psram_available\":%s,"
        "\"psram_size\":%zu,\"psram_free\":%zu,\"psram_largest\":%zu,"
        "\"caller_stack_min_bytes\":%u}",
        static_cast<long long>(esp_timer_get_time()/1000), int(esp_reset_reason()),
        ram.total_free_bytes, ram.largest_free_block, ram.minimum_free_bytes,
        psram ? "true" : "false", psram ? esp_psram_get_size() : size_t(0),
        ext.total_free_bytes, ext.largest_free_block,
        unsigned(uxTaskGetStackHighWaterMark(nullptr)));
    return n > 0 && size_t(n) < capacity ? size_t(n) : 0;
}
