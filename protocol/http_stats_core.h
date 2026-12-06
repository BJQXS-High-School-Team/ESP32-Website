// Request timing for the HTTP portal.
//
// The ROADMAP asks for a P95 on /api/status latency, and the monitor wants the
// same numbers over time. Both need a fixed-size window rather than an average:
// an average hides exactly the tail that makes a page feel slow on a board that
// is also running an AI call and an SDIO link.
//
// Pure C so the window arithmetic is testable on a PC — a percentile computed
// off by one is the kind of bug that looks plausible in a dashboard forever.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 64 samples: at a few requests per second this is the last ~half minute, which
// is the span a human comparing "before and after a change" actually looks at.
// Ring rather than reservoir so no random numbers are needed on a device with
// no meaningful entropy at boot.
#define HTTP_STATS_SAMPLES 64

// A request that takes longer than this was not measured, it failed. Clamping
// keeps one timeout out of a minute-long OTA from owning the whole window.
#define HTTP_STATS_MS_CAP 60000u

typedef struct {
  uint16_t ms[HTTP_STATS_SAMPLES];
  uint16_t count;   // samples held, <= HTTP_STATS_SAMPLES
  uint16_t head;    // next slot to write
  uint32_t requests;  // requests seen since reset (not windowed)
  uint32_t errors;    // of those, how many answered 5xx
  uint32_t conns;     // TCP connections accepted
  uint32_t reused;    // requests that arrived on an already-open connection
  uint32_t max_ms;    // worst request since reset
  // Live gauge, not a counter: how many sockets the portal is inside right now.
  // GOAL.md 20 asks for HTTP concurrency, and a lifetime total cannot answer it.
  uint16_t live;
} http_stats_t;

void http_stats_reset(http_stats_t* st);

// `error` is true when the response was a 5xx; `reused` is true when the
// request arrived on a connection that had already served one.
void http_stats_record(http_stats_t* st, uint32_t ms, bool error, bool reused);

// Nearest-rank percentile of the current window, 0..100. Returns 0 when the
// window is empty. pct 95 with 20 samples answers the 19th smallest, which is
// the definition that agrees with what monitoring tools report.
uint32_t http_stats_percentile(const http_stats_t* st, uint8_t pct);

uint32_t http_stats_mean(const http_stats_t* st);

// Drops the samples but keeps the lifetime counters, so a "reset the window"
// action in the UI does not erase how many requests the board has served.
void http_stats_reset_window(http_stats_t* st);

#ifdef __cplusplus
}
#endif
