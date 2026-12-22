#pragma once
#include <cstdlib>
constexpr unsigned MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
inline bool failAlloc = false;
inline bool failExternal = false;
inline unsigned externalAllocs = 0;
inline unsigned fallbackAllocs = 0;
inline void* heap_caps_malloc(size_t n, unsigned caps) {
    if (failAlloc) return nullptr;
    if (caps & MALLOC_CAP_SPIRAM) {
        if (failExternal) return nullptr;
        ++externalAllocs;
    } else ++fallbackAllocs;
    return std::malloc(n);
}
inline size_t heap_caps_get_free_size(unsigned) { return 8u << 20; }
inline size_t heap_caps_get_total_size(unsigned) { return 8u << 20; }
