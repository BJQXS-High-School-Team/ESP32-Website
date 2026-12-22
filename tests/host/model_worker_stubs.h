#pragma once
#include <cassert>
#include <cstdint>
#include <cstring>
#include <semaphore>
#include <thread>
#include "AiMemory.h"

using esp_err_t = int;
struct esp_partition_t {};
constexpr int ESP_FAIL = -1, pdPASS = 1, pdTRUE = 1, portMAX_DELAY = -1;
constexpr unsigned MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
inline thread_local bool modelThread = false;
inline bool failCreate = false;
inline void* esp_cpu_get_sp() { return nullptr; }
inline bool esp_ptr_in_dram(void*) { return !modelThread; }

struct StaticQueue_t {
    std::binary_semaphore empty{1}, full{0};
    uint8_t* storage;
};
using QueueHandle_t = StaticQueue_t*;
inline QueueHandle_t xQueueCreateStatic(int length, size_t width, uint8_t* data, QueueHandle_t q) {
    assert(length == 1 && width == sizeof(void*));
    q->storage = data;
    return q;
}
inline int xQueueSend(QueueHandle_t q, void* item, int) {
    q->empty.acquire();
    memcpy(q->storage, item, sizeof(void*));
    q->full.release();
    return pdPASS;
}
inline int xQueueReceive(QueueHandle_t q, void* item, int) {
    q->full.acquire();
    memcpy(item, q->storage, sizeof(void*));
    q->empty.release();
    return pdTRUE;
}
inline void vQueueDelete(QueueHandle_t) {}
struct StaticSemaphore_t { std::binary_semaphore ready{0}; };
using SemaphoreHandle_t = StaticSemaphore_t*;
inline SemaphoreHandle_t xSemaphoreCreateBinaryStatic(SemaphoreHandle_t s) { return s; }
inline int xSemaphoreTake(SemaphoreHandle_t s, int) { s->ready.acquire(); return pdTRUE; }
inline void xSemaphoreGive(SemaphoreHandle_t s) { s->ready.release(); }
inline void vSemaphoreDelete(SemaphoreHandle_t) {}

using TaskHandle_t = std::thread*;
inline int xTaskCreatePinnedToCoreWithCaps(void (*task)(void*), const char*, size_t stack,
                                         void* arg, int, TaskHandle_t* handle, int core, unsigned caps) {
    assert(stack == AiMemory::modelStack && core == 1 && (caps & MALLOC_CAP_SPIRAM));
    if (failCreate) return 0;
    *handle = new std::thread([=]{ modelThread = true; task(arg); });
    return pdPASS;
}
inline void vTaskSuspend(TaskHandle_t) {}
inline void vTaskDeleteWithCaps(TaskHandle_t h) { assert(!modelThread); h->join(); delete h; }
inline unsigned uxTaskGetStackHighWaterMark(TaskHandle_t) { return modelThread ? 12000 : 3000; }
