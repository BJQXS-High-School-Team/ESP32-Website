#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
static size_t nativeImageBytes(){static size_t bytes=[](){auto* p=esp_ota_get_running_partition();esp_image_metadata_t meta{};esp_partition_pos_t pos{p->address,p->size};return esp_image_get_metadata(&pos,&meta)==ESP_OK?meta.image_len:0u;}();return bytes;}
#include "native_io.h"
#include "SystemMonitor.h"
#include <mutex>

#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "AgentSession.h"
#include "AiClient.h"
#include "C5Link.h"
#include "Config.h"
#include "StorageService.h"
#include "UserService.h"

// The loop task handle lives in the Arduino core (cores/esp32/main.cpp). Declared
// at file scope, not inside the anonymous namespace: an extern inside it would
// mean (anonymous namespace)::loopTaskHandle and never link.


namespace {

// ARCHITECTURE.md 4 puts the monitor on core 1 with 4 KiB: it reads counters and
// writes a ring, and a bigger stack would be a bigger thing to keep in .bss.
constexpr uint32_t kTaskStack = 4096;
constexpr UBaseType_t kTaskPrio = 1;
constexpr BaseType_t kTaskCore = 1;

monitor_t gRing;
std::mutex gSampleLock;
portMUX_TYPE gRingLock = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t gTask = nullptr;
bool gStarted = false;

// The radio and the TLS portal are plain objects owned by main.cpp rather than
// singletons, so they are handed in once instead of being reached globally. A
// null pointer simply leaves those fields unknown.
NetManager* s_net = nullptr;


// AI counters, accumulated between samples. Written by whichever task finished a
// run, read by the sampler, so both sides take gAiLock.
struct AiAgg {
  uint32_t runs;
  uint32_t failed;
  uint32_t run_ms_sum;
  uint32_t ttft_ms_sum;
  uint32_t tok_out;  // the provider's count, or an estimate from characters
  uint32_t tok_in;   // prompt tokens: only when the provider reports them
  uint32_t cached;   // prompt tokens that were a cache hit: same condition
  uint32_t last_ms;
  uint32_t last_ttft_ms;
};
portMUX_TYPE gAiLock = portMUX_INITIALIZER_UNLOCKED;
AiAgg gAi;

// Characters per token. Latin text runs near 4, CJK nearer 1.5; 3 is the midpoint
// of what this device actually sends, and the page labels the number as an
// estimate so nobody bills against it.
constexpr uint32_t kCharsPerToken = 3;

// Minimum stack headroom ever seen, in bytes. Reported instead of an average
// because the interesting number is the closest a task came to dying.
uint32_t gStackLowWater = 0xFFFFFFFFu;

// SDIO throughput needs two samples to become a rate; a counter is not a speed.
uint32_t gPrevLinkBytes = 0;
uint32_t gPrevLinkMs = 0;

int32_t clamp16(size_t value) { return value > 32767u ? 32767 : (int32_t)value; }

int32_t toKb(size_t bytes) { return clamp16(bytes / 1024u); }

int32_t perMille(size_t used, size_t total) {
  if (total == 0) {
    return MONITOR_UNKNOWN;
  }
  if (used > total) {
    used = total;
  }
  return (int32_t)((used * 1000u) / total);
}

void fillCommon(monitor_sample_t* s) {
  monitor_sample_reset(s);

  // --- memory ---------------------------------------------------------------
  monitor_field_set(s, MON_SRAM_KB, toKb(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)));
  monitor_field_set(s, MON_MAX_BLOCK_KB, toKb(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)));
  monitor_field_set(s, MON_PSRAM_KB, toKb(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));

  // --- flash ----------------------------------------------------------------
  // A factory image has no next update slot. Measure its actual partition.
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running && running->size) {
    monitor_field_set(s, MON_FLASH_PM, perMille(nativeImageBytes(), running->size));
  }

  StorageService& store = StorageService::instance();
  if (store.available() && store.mounted()) {
    monitor_field_set(s, MON_LFS_PM, perMille(store.usedBytes(), store.totalBytes()));
  }

  // --- SDIO link ------------------------------------------------------------
  // Older C5 firmware omits the optional heap sample.
#if C5LINK_ENABLED
  {std::unique_lock guard(linkMutex,std::try_to_lock); if(guard){
  C5Link& link = C5Link::instance();
  uint32_t remoteFree;
  if (link.remoteHeap(&remoteFree)) monitor_field_set(s, MON_C5_SRAM_KB, toKb(remoteFree));
  if (link.started()) {
    proto_link_stats_t local{};
    link.localStats(&local);
    // The clock the card actually latched, not what the ladder aimed at: the
    // field used to say a flat 40 MHz whatever the link was doing, and the link
    // in practice sits at 20 MHz. Zero means no card has latched yet.
    monitor_field_set(s, MON_SDIO_MHZ, link.sdioKhz() / 1000);
    monitor_field_set(s, MON_SDIO_RTT_US, (int32_t)link.rttUs());
    monitor_field_set(s, MON_SDIO_ERR, (int32_t)(local.link_errors & 0x7FFF));
    const uint32_t nowMs = millis();
    const uint32_t bytes = local.tx_bytes + local.rx_bytes;
    if (gPrevLinkMs != 0 && bytes >= gPrevLinkBytes) {
      const uint32_t dtMs = nowMs - gPrevLinkMs;
      if (dtMs >= 500) {
        const uint64_t rate = ((uint64_t)(bytes - gPrevLinkBytes) * 1000ull) / (uint64_t)dtMs;
        monitor_field_set(s, MON_SDIO_KBPS, clamp16((size_t)(rate / 1024ull)));
        gPrevLinkBytes = bytes;
        gPrevLinkMs = nowMs;
      }
    } else {
      gPrevLinkBytes = bytes;
      gPrevLinkMs = nowMs;
    }
  }
  }}
#endif

  // --- Wi-Fi ----------------------------------------------------------------
  if (s_net) {
    const auto u = s_net->uplink(false);
    if (u.hasSignal()) monitor_field_set(s, MON_RSSI, u.rssi);
    if (u.channel) monitor_field_set(s, MON_BAND, u.channel >= 32 ? 1 : 0);
  }

  // --- HTTP / TLS -----------------------------------------------------------
  monitor_field_set(s,MON_HTTP_CONNS,httpLive.load());
  monitor_field_set(s,MON_TLS_CONNS,tlsLive.load());
  // --- agent / model --------------------------------------------------------
  monitor_field_set(s, MON_AGENT_ACTIVE, AgentSession::runningCount());
  monitor_field_set(s, MON_QUEUE_LEN, AiClient::runQueueDepth());

  AiAgg ai{};
  portENTER_CRITICAL(&gAiLock);
  ai = gAi;
  portEXIT_CRITICAL(&gAiLock);

  if (ai.runs > 0) {
    monitor_field_set(s, MON_MODEL_MS, clamp16(ai.last_ms));
    monitor_field_set(s, MON_TTFT_MS, clamp16(ai.last_ttft_ms));
    if (ai.last_ms > 0) {
      // Tenths, so 12.3 tok/s is 123 and the field stays an integer.
      const uint32_t tok10 = (uint32_t)(((uint64_t)ai.tok_out * 10000ull) / ai.last_ms);
      monitor_field_set(s, MON_TOK_S10, clamp16(tok10));
    }
    monitor_field_set(s, MON_TOK_IN, clamp16(ai.tok_in));
    monitor_field_set(s, MON_TOK_OUT, clamp16(ai.tok_out));
    if (ai.tok_in > 0) {
      monitor_field_set(s, MON_CACHE_PM, perMille(ai.cached, ai.tok_in));
    }
  }

  // --- system ---------------------------------------------------------------
  monitor_field_set(s, MON_UPTIME_S, (int32_t)(millis() / 1000u));

  // Stack headroom over the two tasks this firmware can always name.
  // Enumerating every task needs uxTaskGetSystemState, which the prebuilt
  // Arduino FreeRTOS does not export (verified in libfreertos.a), so this is a
  // floor over the loop task and the sampler, not over the whole system.
  const uint32_t loopMarks =
      (uint32_t)uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t);
  const uint32_t selfMarks =
      (uint32_t)uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t);
  const uint32_t low = loopMarks < selfMarks ? loopMarks : selfMarks;
  if (low < gStackLowWater) {
    gStackLowWater = low;
  }
  monitor_field_set(s, MON_STACK_MIN_B, clamp16(gStackLowWater));

  // CPU load is not measurable on this build: it needs
  // configGENERATE_RUN_TIME_STATS (unset) plus uxTaskGetSystemState (absent from
  // the prebuilt libfreertos.a). Those fields stay unknown on purpose; see the
  // comment on MON_CORE0_PM in monitor_core.h.
}

void sampleOnce() {
  std::unique_lock lock(gSampleLock, std::try_to_lock);
  if (!lock.owns_lock()) return;
  monitor_sample_t s;
  fillCommon(&s);
  portENTER_CRITICAL(&gRingLock);
  monitor_push(&gRing, &s, millis());
  portEXIT_CRITICAL(&gRingLock);
}

void monitorTask(void*) {
  for (;;) {
    portENTER_CRITICAL(&gRingLock);
    const bool due = monitor_due(&gRing, millis());
    portEXIT_CRITICAL(&gRingLock);
    if (due) {
      sampleOnce();
      // Session expiry and the daily quota rollover both live in UserService,
      // and both are clock work with no natural owner. Hanging them off the
      // sampler costs one cheap call per second instead of a task of their own.
      UserService::tick();
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

}  // namespace

namespace SystemMonitor {

bool begin(NetManager* net) {
  if (gStarted) {
    return true;
  }
  s_net = net;

  monitor_init(&gRing, millis(), MONITOR_PERIOD_MS);
  sampleOnce();
  if (xTaskCreatePinnedToCore(monitorTask, "monitor", kTaskStack, nullptr, kTaskPrio, &gTask,
                              kTaskCore) != pdPASS) {
    gTask = nullptr;
    return false;
  }
  gStarted = true;
  return true;
}

void end() {
  if (gTask != nullptr) {
    vTaskDelete(gTask);
    gTask = nullptr;
  }
  gStarted = false;
}

void latest(monitor_sample_t* out) {
  if (out == nullptr) {
    return;
  }
  bool ok = false;
  portENTER_CRITICAL(&gRingLock);
  ok = monitor_at(&gRing, 0, out);
  portEXIT_CRITICAL(&gRingLock);
  if (!ok) {
    monitor_sample_reset(out);
  }
}

void snapshot(monitor_t* out) {
  if (out == nullptr) return;
  portENTER_CRITICAL(&gRingLock);
  *out = gRing;
  portEXIT_CRITICAL(&gRingLock);
}

void noteAiRun(uint32_t total_ms, uint32_t ttft_ms, uint32_t out_chars, bool failed,
               bool tokens_reported) {
  portENTER_CRITICAL(&gAiLock);
  ++gAi.runs;
  if (failed) {
    ++gAi.failed;
  }
  gAi.run_ms_sum += total_ms;
  gAi.ttft_ms_sum += ttft_ms;
  if (!tokens_reported) {
    gAi.tok_out += out_chars / kCharsPerToken;
  }
  gAi.last_ms = total_ms;
  gAi.last_ttft_ms = ttft_ms;
  portEXIT_CRITICAL(&gAiLock);
}

void noteAiUsage(uint32_t prompt_tokens, uint32_t completion_tokens, uint32_t cached_tokens) {
  portENTER_CRITICAL(&gAiLock);
  gAi.tok_in += prompt_tokens;
  gAi.tok_out += completion_tokens;
  gAi.cached += cached_tokens;
  portEXIT_CRITICAL(&gAiLock);
}

void sampleNow() {
  if (gStarted) {
    sampleOnce();
  }
}

}  // namespace SystemMonitor
