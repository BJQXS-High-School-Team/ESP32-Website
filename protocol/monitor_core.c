// Built by three toolchains: xtensa C (both S3 envs), riscv C (the C5, if it
// ever wants the same view) and host g++ for the tests. Only the last accepts
// nullptr, so this file uses NULL throughout.
#include "monitor_core.h"

#include <string.h>

static const char* const kNames[MON_FIELD_COUNT] = {
    "core0_pm",   "core1_pm",      "c5_pm",        "sram_kb",
    "c5_sram_kb", "psram_kb",      "max_block_kb", "flash_pm",
    "lfs_pm",     "sdio_mhz",      "sdio_kbps",    "sdio_rtt_us",
    "sdio_err",   "rssi",          "band",         "http_conns",
    "tls_conns",  "agent_active",  "queue_len",    "model_ms",
    "ttft_ms",    "tok_s10",       "cache_pm",     "stack_min_b",
    "tok_in",     "tok_out",       "uptime_s"};

static const char* const kUnits[MON_FIELD_COUNT] = {
    "‰", "‰", "‰", "KB", "KB", "KB", "KB", "‰", "‰", "MHz",
    "KB/s", "us", "", "dBm", "", "", "", "", "", "ms", "ms", "tok/s", "‰", "B",
    "", "", "s"};

void monitor_init(monitor_t* mon, uint32_t now_ms, uint32_t period_ms) {
  if (mon == NULL) {
    return;
  }
  memset(mon, 0, sizeof(*mon));
  mon->period_ms = period_ms == 0u ? MONITOR_PERIOD_MS : period_ms;
  mon->next_at_ms = now_ms + mon->period_ms;
}

void monitor_sample_reset(monitor_sample_t* out) {
  if (out == NULL) {
    return;
  }
  memset(out, 0, sizeof(*out));
  for (size_t i = 0; i < MONITOR_NARROW_COUNT; ++i) {
    out->v[i] = (int16_t)MONITOR_UNKNOWN;
  }
}

void monitor_push(monitor_t* mon, const monitor_sample_t* sample, uint32_t now_ms) {
  if (mon == NULL || sample == NULL) {
    return;
  }
  mon->samples[mon->head] = *sample;
  mon->head = (uint16_t)((mon->head + 1u) % MONITOR_SAMPLES);
  if (mon->count < MONITOR_SAMPLES) {
    ++mon->count;
  }
  ++mon->sampled;
  (void)now_ms;
}

bool monitor_due(monitor_t* mon, uint32_t now_ms) {
  if (mon == NULL) {
    return false;
  }
  // Wrapping comparison: a 32 bit millisecond counter rolls over after 49 days,
  // and (int32_t)(now - deadline) stays correct across the wrap.
  if ((int32_t)(now_ms - mon->next_at_ms) < 0) {
    return false;
  }
  // Advance by whole periods but never more than one at a time: after a long
  // stall (an OTA, a blocked flash write) the ring must not be filled with
  // backdated copies of the present, which is what a catch-up loop would do.
  mon->next_at_ms = now_ms + mon->period_ms;
  return true;
}

uint16_t monitor_count(const monitor_t* mon) {
  return mon == NULL ? 0u : mon->count;
}

bool monitor_at(const monitor_t* mon, uint16_t back, monitor_sample_t* out) {
  if (mon == NULL || out == NULL || back >= mon->count) {
    return false;
  }
  const uint16_t idx =
      (uint16_t)((mon->head + MONITOR_SAMPLES - 1u - back) % MONITOR_SAMPLES);
  *out = mon->samples[idx];
  return true;
}

uint16_t monitor_backlog(const monitor_t* mon) {
  if (mon == NULL) {
    return 0;
  }
  return mon->head;
}

int64_t monitor_field(const monitor_sample_t* s, monitor_field_t field) {
  if (s == NULL || field < 0 || field >= MON_FIELD_COUNT) {
    return MONITOR_UNKNOWN;
  }
  if (field >= MON_TOK_IN) {
    switch (field) {
      case MON_TOK_IN:
        return s->tok_in;
      case MON_TOK_OUT:
        return s->tok_out;
      case MON_UPTIME_S:
        return s->uptime_s;
      default:
        return MONITOR_UNKNOWN;
    }
  }
  return s->v[field];
}

void monitor_field_set(monitor_sample_t* s, monitor_field_t field, int32_t value) {
  if (s == NULL || field < 0 || field >= MON_FIELD_COUNT) {
    return;
  }
  if (field >= MON_TOK_IN) {
    const uint32_t clamped = value < 0 ? 0u : (uint32_t)value;
    switch (field) {
      case MON_TOK_IN:
        s->tok_in = clamped;
        return;
      case MON_TOK_OUT:
        s->tok_out = clamped;
        return;
      case MON_UPTIME_S:
        s->uptime_s = clamped;
        return;
      default:
        return;
    }
  }
  // Saturating, not wrapping: a 400 KB value stored into an int16 would come
  // back as a negative number and read as a measurement.
  if (value > 32767) {
    value = 32767;
  }
  if (value < -32768) {
    value = -32768;
  }
  s->v[field] = (int16_t)value;
}

const char* monitor_field_name(monitor_field_t field) {
  if (field < 0 || field >= MON_FIELD_COUNT) {
    return "?";
  }
  return kNames[field];
}

const char* monitor_field_unit(monitor_field_t field) {
  if (field < 0 || field >= MON_FIELD_COUNT) {
    return "";
  }
  return kUnits[field];
}

size_t monitor_series(const monitor_t* mon, monitor_field_t field, int32_t* out,
                      size_t cap) {
  if (mon == NULL || out == NULL || cap == 0u) {
    return 0;
  }
  const size_t total = mon->count < cap ? (size_t)mon->count : cap;
  // The NEWEST `total` samples, still oldest first: a page drawing a sparkline
  // wants the most recent window, and returning the first `cap` samples instead
  // would freeze the left edge of the graph at boot time.
  const size_t skip = (size_t)mon->count - total;
  for (size_t i = 0; i < total; ++i) {
    const uint16_t back = (uint16_t)(mon->count - 1u - (skip + i));
    monitor_sample_t s;
    if (!monitor_at(mon, back, &s)) {
      break;
    }
    const int64_t value = monitor_field(&s, field);
    out[i] = value > INT32_MAX ? INT32_MAX : (int32_t)value;
  }
  return total;
}

size_t monitor_range(const monitor_t* mon, monitor_field_t field, int32_t* out_min,
                     int32_t* out_max, int32_t* out_avg) {
  if (mon == NULL || mon->count == 0u) {
    return 0;
  }
  int64_t sum = 0;
  int32_t lo = 0;
  int32_t hi = 0;
  size_t used = 0;
  for (uint16_t back = 0; back < mon->count; ++back) {
    monitor_sample_t s;
    if (!monitor_at(mon, back, &s)) {
      break;
    }
    // An enumerator that is wider than int32 (the token counters) is clamped
    // here rather than in the caller: the ring only holds 60 of them and the
    // page shows a range, not an exact lifetime total.
    const int64_t raw = monitor_field(&s, field);
    int32_t value = raw > INT32_MAX ? INT32_MAX : (int32_t)raw;
    if (value == MONITOR_UNKNOWN) {
      continue;
    }
    if (used == 0) {
      lo = value;
      hi = value;
    } else {
      if (value < lo) {
        lo = value;
      }
      if (value > hi) {
        hi = value;
      }
    }
    sum += value;
    ++used;
  }
  if (used == 0) {
    return 0;
  }
  if (out_min != NULL) {
    *out_min = lo;
  }
  if (out_max != NULL) {
    *out_max = hi;
  }
  if (out_avg != NULL) {
    *out_avg = (int32_t)(sum / (int64_t)used);
  }
  return used;
}
