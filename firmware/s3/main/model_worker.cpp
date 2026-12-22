#include "model_worker.h"
#include "AiMemory.h"
#ifdef MODEL_WORKER_HOST_TEST
#include "model_worker_stubs.h"
#else
#include "esp_partition.h"
#include "esp_cpu.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#endif

namespace {
// One producer per request. The caller retains ownership of its buffers and
// waits for the result before unwinding, including on disconnect/cancellation.
// Only the partition operation crosses tasks. Filesystem/NVS locks, the user
// identity and scheduler ticket stay in the model task.
struct Call {
    esp_err_t (*invoke)(void*);
    void* context;
    esp_err_t result;
};
struct Channel {
    QueueHandle_t requests;
    SemaphoreHandle_t done;
    void (*process)(void*);
    void* job;
    ModelWorker::Stats* stats;
};
thread_local Channel* current = nullptr;

void modelTask(void* arg) {
    auto& channel = *static_cast<Channel*>(arg);
    current = &channel;
    channel.process(channel.job);
    channel.stats->modelStackFree = uxTaskGetStackHighWaterMark(nullptr);
    current = nullptr;
    Call* finish = nullptr;
    xQueueSend(channel.requests, &finish, portMAX_DELAY);
    // Same core as the owner. It deletes this task with the matching Caps
    // API, so teardown doesn't allocate a temporary deletion task at low heap.
    vTaskSuspend(nullptr);
}

template<class Fn>
esp_err_t dispatch(Fn operation) {
    // In particular, early boot and the flash worker never access task TLS.
    if (esp_ptr_in_dram(esp_cpu_get_sp()) || !current) return operation();
    Call request{[](void* arg) { return (*static_cast<Fn*>(arg))(); }, &operation, ESP_FAIL};
    Call* item = &request;
    if (xQueueSend(current->requests, &item, portMAX_DELAY) != pdPASS) return ESP_FAIL;
    while (xSemaphoreTake(current->done, portMAX_DELAY) != pdTRUE) {}
    return request.result;
}
}

bool ModelWorker::run(void (*process)(void*), void* job, Stats& stats) {
    StaticQueue_t queue;
    StaticSemaphore_t semaphore;
    uint8_t storage[sizeof(Call*)];
    Channel channel{xQueueCreateStatic(1, sizeof(Call*), storage, &queue),
                    xSemaphoreCreateBinaryStatic(&semaphore), process, job, &stats};
    TaskHandle_t model = nullptr;
    const bool started = xTaskCreatePinnedToCoreWithCaps(
        modelTask, "inference", AiMemory::modelStack, &channel, 3, &model, 1,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
    if (started) {
        for (;;) {
            Call* request;
            if (xQueueReceive(channel.requests, &request, portMAX_DELAY) != pdTRUE) continue;
            if (!request) break;
            request->result = request->invoke(request->context);
            ++stats.flashCalls;
            xSemaphoreGive(channel.done);
        }
        vTaskDeleteWithCaps(model);
        stats.flashStackFree = uxTaskGetStackHighWaterMark(nullptr);
    }
    vSemaphoreDelete(channel.done);
    vQueueDelete(channel.requests);
    return started;
}

// IDF 5.5 LittleFS uses the three regular operations. NVS also calls the raw
// variants. Reads may disable cache too. IDF stages external data buffers in
// DRAM inside esp_flash_read/write. Never perform filesystem work here.
extern "C" {
esp_err_t __real_esp_partition_read(const esp_partition_t*, size_t, void*, size_t);
esp_err_t __real_esp_partition_write(const esp_partition_t*, size_t, const void*, size_t);
esp_err_t __real_esp_partition_read_raw(const esp_partition_t*, size_t, void*, size_t);
esp_err_t __real_esp_partition_write_raw(const esp_partition_t*, size_t, const void*, size_t);
esp_err_t __real_esp_partition_erase_range(const esp_partition_t*, size_t, size_t);

esp_err_t __wrap_esp_partition_read(const esp_partition_t* p, size_t off, void* dst, size_t n) {
    return dispatch([=] { return __real_esp_partition_read(p, off, dst, n); });
}
esp_err_t __wrap_esp_partition_write(const esp_partition_t* p, size_t off, const void* src, size_t n) {
    return dispatch([=] { return __real_esp_partition_write(p, off, src, n); });
}
esp_err_t __wrap_esp_partition_read_raw(const esp_partition_t* p, size_t off, void* dst, size_t n) {
    return dispatch([=] { return __real_esp_partition_read_raw(p, off, dst, n); });
}
esp_err_t __wrap_esp_partition_write_raw(const esp_partition_t* p, size_t off, const void* src, size_t n) {
    return dispatch([=] { return __real_esp_partition_write_raw(p, off, src, n); });
}
esp_err_t __wrap_esp_partition_erase_range(const esp_partition_t* p, size_t off, size_t n) {
    return dispatch([=] { return __real_esp_partition_erase_range(p, off, n); });
}
}
