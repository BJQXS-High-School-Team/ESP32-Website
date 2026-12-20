// Bounded history for the system monitor page (GOAL.md 20).
//
// One sample per second into a fixed ring, and nothing else: the monitor is the
// one feature that must not cost what it measures. The ring is sized so the
// whole history is under 4 KiB, which is the budget ROADMAP 2.5 asks for over a
// 24 hour run — with a ring that never grows, the "growth" is zero by
// construction rather than by measurement.
//
// The layout is a small array of int16 plus three wide counters, and every field
// is addressed through monitor_field(). The page and the host test both walk the
// same enumeration, so a field added here shows up in both without either
// knowing what it means. That is deliberate: a monitor that silently drops a
// metric nobody wired up is worse than one that renders "unavailable".
#ifndef PROTOCOL_MONITOR_CORE_H
#define PROTOCOL_MONITOR_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 60 samples at 1 Hz is a one minute window, which is what a phone screen shows.
// A longer window was considered and rejected: the page would have to downsample
// anyway, and downsampling on a board with no FPU is the expensive part.
#define MONITOR_SAMPLES 60
#define MONITOR_PERIOD_MS 1000u

// A value that could not be measured. -1 rather than 0 because 0 is a legitimate
// reading for every field here (0% CPU, 0 errors, 0 tokens), and a monitor page
// that renders a fabricated 0 is worse than one that renders "unavailable".
#define MONITOR_UNKNOWN (-1)

typedef enum {
  // Ordered as GOAL.md 20 lists them, so a reader can diff the two lists.
  MON_CORE0_PM = 0,   // per mille, MONITOR_UNKNOWN when the build cannot measure
  MON_CORE1_PM,
  MON_C5_PM,
  MON_SRAM_KB,
  MON_C5_SRAM_KB,
  MON_PSRAM_KB,
  MON_MAX_BLOCK_KB,
  MON_FLASH_PM,
  MON_LFS_PM,
  MON_SDIO_MHZ,
  MON_SDIO_KBPS,
  MON_SDIO_RTT_US,
  MON_SDIO_ERR,
  MON_RSSI,       // dBm, negative
  MON_BAND,       // 0 = 2.4 GHz, 1 = 5 GHz, MONITOR_UNKNOWN when no station
  MON_HTTP_CONNS,
  MON_TLS_CONNS,
  MON_AGENT_ACTIVE,
  MON_QUEUE_LEN,
  MON_MODEL_MS,
  MON_TTFT_MS,
  MON_TOK_S10,    // tokens/s times ten, so 12.3 tok/s is 123
  MON_CACHE_PM,
  MON_STACK_MIN_B,
  // Wide fields live outside the int16 array; keep them last.
  MON_TOK_IN = 24,
  MON_TOK_OUT,
  MON_UPTIME_S,
  MON_FIELD_COUNT
} monitor_field_t;

#define MONITOR_WIDE_COUNT 3
#define MONITOR_NARROW_COUNT (MON_FIELD_COUNT - MONITOR_WIDE_COUNT)

typedef struct {
  int16_t v[MONITOR_NARROW_COUNT];
  uint32_t tok_in;
  uint32_t tok_out;
  uint32_t uptime_s;
} monitor_sample_t;

typedef struct {
  monitor_sample_t samples[MONITOR_SAMPLES];
  uint16_t head;   // index of the next write
  uint16_t count;  // number of valid samples, saturating at MONITOR_SAMPLES
  uint32_t sampled;
  uint32_t period_ms;
  uint32_t next_at_ms;
} monitor_t;

// The budget in ROADMAP 2.5, enforced at compile time rather than trusted.
#define MONITOR_BYTES ((size_t)sizeof(monitor_t))
typedef char monitor_budget_check[(MONITOR_BYTES <= 4096u) ? 1 : -1];

void monitor_init(monitor_t* mon, uint32_t now_ms, uint32_t period_ms);
void monitor_sample_reset(monitor_sample_t* out);
void monitor_push(monitor_t* mon, const monitor_sample_t* sample, uint32_t now_ms);
// True when a sample is due, and advances the deadline. Never returns true twice
// for the same millisecond, so a stalled loop cannot backfill the ring with
// duplicates of the present.
bool monitor_due(monitor_t* mon, uint32_t now_ms);
uint16_t monitor_count(const monitor_t* mon);
// 0 is the newest sample, count-1 the oldest. Returns false past the end.
bool monitor_at(const monitor_t* mon, uint16_t back, monitor_sample_t* out);
uint16_t monitor_backlog(const monitor_t* mon);

// Signed result preserves negative readings and the full uint32 counter range.
int64_t monitor_field(const monitor_sample_t* s, monitor_field_t field);
void monitor_field_set(monitor_sample_t* s, monitor_field_t field, int32_t value);
const char* monitor_field_name(monitor_field_t field);
const char* monitor_field_unit(monitor_field_t field);

// Series for one field, oldest first, clamped to `cap` values; returns the
// number written. Values are int32 so MONITOR_UNKNOWN survives the trip.
size_t monitor_series(const monitor_t* mon, monitor_field_t field, int32_t* out,
                      size_t cap);
// Min/max/mean over the samples whose value is not MONITOR_UNKNOWN. Returns the
// number of samples considered; 0 leaves the outputs untouched.
size_t monitor_range(const monitor_t* mon, monitor_field_t field, int32_t* out_min,
                     int32_t* out_max, int32_t* out_avg);

#ifdef __cplusplus
}
#endif

#endif  // PROTOCOL_MONITOR_CORE_H
