#include <esp_attr.h>
#include "EventBus.h"

#include <freertos/semphr.h>

#include "Config.h"

// See include/EventBus.h for the locking contract.

namespace EventBus {

namespace {

EXT_RAM_BSS_ATTR eventbus_t gBus;
SemaphoreHandle_t gMutex = nullptr;
SemaphoreHandle_t gWork = nullptr;   // counting: one give per publish
bool gReady = false;

// The task that owns the bus mutex must not be woken by its own publish in a way
// that makes waitForWork() return immediately forever. A counting semaphore with
// a small ceiling is enough: the SSE writer drains until empty anyway.
constexpr UBaseType_t kWorkMax = 8;

struct Lock {
  explicit Lock(uint32_t ticks) : held(xSemaphoreTakeRecursive(gMutex, ticks) == pdTRUE) {}
  ~Lock() {
    if (held) xSemaphoreGiveRecursive(gMutex);
  }
  bool held;
};

}  // namespace

bool begin() {
  if (gReady) return true;
  gMutex = xSemaphoreCreateRecursiveMutex();
  if (gMutex == nullptr) return false;
  gWork = xSemaphoreCreateCounting(kWorkMax, 0);
  if (gWork == nullptr) return false;
  eventbus_init(&gBus);
  gReady = true;
  return true;
}

uint32_t publish(eventbus_topic_t topic, const char* payload, size_t len) {
  if (!gReady) return 0;

  // Truncate rather than reject: a subscriber that gets a shortened payload can
  // still tell the page "something happened on this topic", which is what the
  // page needs to refetch. Returning 0 here would look like a bus failure.
  if (len > EVENTBUS_MAX_PAYLOAD) len = EVENTBUS_MAX_PAYLOAD;

  uint32_t seq = 0;
  {
    Lock lock(portMAX_DELAY);
    if (!lock.held) return 0;
    seq = eventbus_publish(&gBus, topic, payload, len, (uint32_t)millis());
  }

  if (seq != 0 && gWork != nullptr) {
    // A full counting semaphore means several wakes are already pending, which
    // is the same thing as one wake: the writer drains everything.
    xSemaphoreGive(gWork);
  }
  return seq;
}

uint32_t publish(eventbus_topic_t topic, const String& payload) {
  return publish(topic, payload.c_str(), payload.length());
}

uint8_t subscribe(uint8_t topics, uint32_t from_seq, eventbus_sink_fn sink, void* ctx) {
  if (!gReady) return 0;
  Lock lock(portMAX_DELAY);
  if (!lock.held) return 0;
  return eventbus_subscribe(&gBus, topics, from_seq, sink, ctx);
}

void unsubscribe(uint8_t sub_id) {
  if (!gReady || sub_id == 0) return;
  Lock lock(portMAX_DELAY);
  if (!lock.held) return;
  eventbus_unsubscribe(&gBus, sub_id);
}

size_t pump() {
  if (!gReady) return 0;
  Lock lock(portMAX_DELAY);
  if (!lock.held) return 0;
  return eventbus_pump(&gBus, (uint32_t)millis());
}

bool waitForWork(uint32_t timeout_ms) {
  if (!gReady || gWork == nullptr) {
    vTaskDelay(pdMS_TO_TICKS(timeout_ms));
    return false;
  }
  return xSemaphoreTake(gWork, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

uint32_t backlogFor(uint8_t sub_id) {
  if (!gReady || sub_id == 0) return 0;
  Lock lock(portMAX_DELAY);
  if (!lock.held) return 0;
  return eventbus_backlog(&gBus, sub_id);
}

bool canResume(uint32_t from_seq) {
  if (!gReady) return true;   // nothing published, nothing to miss
  Lock lock(portMAX_DELAY);
  if (!lock.held) return false;
  return eventbus_can_resume(&gBus, from_seq);
}

uint32_t oldestSeq() {
  if (!gReady) return 0;
  Lock lock(portMAX_DELAY);
  if (!lock.held) return 0;
  return eventbus_oldest_seq(&gBus);
}

uint32_t lastSeq() {
  if (!gReady) return 0;
  Lock lock(portMAX_DELAY);
  if (!lock.held) return 0;
  return eventbus_last_seq(&gBus);
}

void stats(Stats* out) {
  if (out == nullptr) return;
  memset(out, 0, sizeof(*out));
  if (!gReady) return;
  Lock lock(portMAX_DELAY);
  if (!lock.held) return;
  out->published = gBus.published;
  out->dropped_no_sub = gBus.dropped_no_sub;
  out->dropped_ring = gBus.dropped_ring;
  out->evicted = gBus.evicted;
  out->sub_overflow = gBus.sub_overflow;
  for (int i = 0; i < EVENTBUS_MAX_SUBS; ++i) {
    if (!gBus.subs[i].used) continue;
    ++out->subscribers;
    out->delivered += gBus.subs[i].delivered;
    if (gBus.subs[i].dropped > out->dropped_by_subscriber) {
      out->dropped_by_subscriber = gBus.subs[i].dropped;
    }
  }
}

}  // namespace EventBus
