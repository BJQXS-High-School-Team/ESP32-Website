#include "http_stats_core.h"

#include <string.h>

// Built by three toolchains (xtensa C, riscv C, host C++), so no nullptr, no
// //-only declarations above the includes, and no C99-only designated inits in
// a form the oldest of them rejects.

void http_stats_reset(http_stats_t* st) {
  if (st == NULL) return;
  memset(st, 0, sizeof(*st));
}

void http_stats_reset_window(http_stats_t* st) {
  if (st == NULL) return;
  memset(st->ms, 0, sizeof(st->ms));
  st->count = 0;
  st->head = 0;
}

void http_stats_record(http_stats_t* st, uint32_t ms, bool error, bool reused) {
  if (st == NULL) return;
  uint32_t clamped = ms;
  if (clamped > HTTP_STATS_MS_CAP) clamped = HTTP_STATS_MS_CAP;

  st->ms[st->head] = (uint16_t)clamped;
  st->head = (uint16_t)((st->head + 1u) % HTTP_STATS_SAMPLES);
  if (st->count < HTTP_STATS_SAMPLES) ++st->count;

  ++st->requests;
  if (error) ++st->errors;
  if (reused) ++st->reused;
  if (clamped > st->max_ms) st->max_ms = clamped;
}

uint32_t http_stats_percentile(const http_stats_t* st, uint8_t pct) {
  if (st == NULL || st->count == 0) return 0;
  if (pct > 100) pct = 100;

  // 64 samples: an insertion sort into a local copy beats pulling in qsort and
  // is branch-predictable on a window that is almost always nearly sorted.
  uint16_t sorted[HTTP_STATS_SAMPLES];
  const uint16_t n = st->count;
  for (uint16_t i = 0; i < n; ++i) {
    const uint16_t v = st->ms[i];
    uint16_t j = i;
    while (j > 0 && sorted[j - 1] > v) {
      sorted[j] = sorted[j - 1];
      --j;
    }
    sorted[j] = v;
  }

  // Nearest rank: ceil(pct/100 * n) - 1, computed in integers so 95 of 20 is
  // index 18 (the 19th value) rather than something that drifts with rounding.
  uint32_t rank = ((uint32_t)pct * n + 99u) / 100u;
  if (rank == 0) rank = 1;
  if (rank > n) rank = n;
  return sorted[rank - 1];
}

uint32_t http_stats_mean(const http_stats_t* st) {
  if (st == NULL || st->count == 0) return 0;
  uint32_t sum = 0;
  for (uint16_t i = 0; i < st->count; ++i) sum += st->ms[i];
  return sum / st->count;
}
