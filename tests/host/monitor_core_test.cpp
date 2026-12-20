#include "monitor_core.h"

#include <cstdio>
#include <cstring>

static int g_failures = 0;
static int g_checks = 0;

static void checkEq(long long got, long long want, const char* what) {
  ++g_checks;
  if (got != want) {
    std::printf("FAIL %s: got %lld want %lld\n", what, got, want);
    ++g_failures;
  }
}

static void checkStr(const char* got, const char* want, const char* what) {
  ++g_checks;
  if (std::strcmp(got, want) != 0) {
    std::printf("FAIL %s: got \"%s\" want \"%s\"\n", what, got, want);
    ++g_failures;
  }
}

static monitor_sample_t sample_with(int16_t base) {
  monitor_sample_t s;
  monitor_sample_reset(&s);
  for (size_t i = 0; i < MONITOR_NARROW_COUNT; ++i) {
    s.v[i] = (int16_t)(base + (int16_t)i);
  }
  s.tok_in = 100u;
  s.tok_out = 200u;
  s.uptime_s = 300u;
  return s;
}

static void test_budget() {
  // ROADMAP 2.5: the history must not grow over a 24 hour run. A ring satisfies
  // that by construction; this check keeps the construction from growing.
  checkEq((long)sizeof(monitor_sample_t), 60, "sample bytes");
  checkEq((long)MONITOR_BYTES <= 4096 ? 1 : 0, 1, "monitor fits 4 KiB");
  checkEq((long)MONITOR_NARROW_COUNT, 24, "narrow fields");
  checkEq((long)MON_FIELD_COUNT, 27, "field count matches GOAL 20");
}

static void test_empty() {
  monitor_t mon;
  monitor_init(&mon, 0, MONITOR_PERIOD_MS);
  checkEq(monitor_count(&mon), 0, "empty count");
  monitor_sample_t out;
  checkEq(monitor_at(&mon, 0, &out) ? 1 : 0, 0, "at on empty");
  int32_t buf[8];
  checkEq((long)monitor_series(&mon, MON_RSSI, buf, 8), 0, "series on empty");
  int32_t lo = 0, hi = 0, avg = 0;
  checkEq((long)monitor_range(&mon, MON_RSSI, &lo, &hi, &avg), 0, "range on empty");
}

static void test_due() {
  monitor_t mon;
  monitor_init(&mon, 1000, 1000);
  checkEq(monitor_due(&mon, 1999) ? 1 : 0, 0, "not yet due");
  checkEq(monitor_due(&mon, 2000) ? 1 : 0, 1, "due at deadline");
  checkEq(monitor_due(&mon, 2000) ? 1 : 0, 0, "not due twice");
  checkEq(monitor_due(&mon, 2999) ? 1 : 0, 0, "waits a full period");
  checkEq(monitor_due(&mon, 3000) ? 1 : 0, 1, "due again");

  // A seven second stall must produce ONE sample, at the present time, not
  // seven backfilled ones: the ring stores when it looked, not when it meant to.
  monitor_init(&mon, 0, 1000);
  checkEq(monitor_due(&mon, 7000) ? 1 : 0, 1, "due after stall");
  checkEq(monitor_due(&mon, 7001) ? 1 : 0, 0, "no catch-up burst");
  checkEq(monitor_due(&mon, 8000) ? 1 : 0, 1, "realigned after stall");
}

static void test_ring() {
  monitor_t mon;
  monitor_init(&mon, 0, 1000);
  for (int i = 0; i < 5; ++i) {
    monitor_sample_t s = sample_with((int16_t)i);
    monitor_push(&mon, &s, (uint32_t)i * 1000u);
  }
  checkEq(monitor_count(&mon), 5, "count after 5");
  monitor_sample_t out;
  checkEq(monitor_at(&mon, 0, &out) ? out.v[MON_CORE0_PM] : -99, 4, "newest first");
  checkEq(monitor_at(&mon, 4, &out) ? out.v[MON_CORE0_PM] : -99, 0, "oldest last");
  checkEq(monitor_at(&mon, 5, &out) ? 1 : 0, 0, "past the end");

  // Wrap: 70 pushes leave the newest 60, oldest is push #10.
  for (int i = 5; i < 70; ++i) {
    monitor_sample_t s = sample_with((int16_t)i);
    monitor_push(&mon, &s, (uint32_t)i * 1000u);
  }
  checkEq(monitor_count(&mon), MONITOR_SAMPLES, "count saturates");
  checkEq(monitor_at(&mon, 0, &out) ? out.v[MON_CORE0_PM] : -99, 69, "wrap newest");
  checkEq(monitor_at(&mon, MONITOR_SAMPLES - 1, &out) ? out.v[MON_CORE0_PM] : -99, 10,
          "wrap oldest");
  checkEq((long)mon.sampled, 70, "sampled counter");
  // The backlog accessor is the raw write index, which is what a page uses to
  // know whether it has been served a full window yet.
  checkEq(monitor_backlog(&mon), 70 % MONITOR_SAMPLES, "backlog index");
}

static void test_fields() {
  monitor_sample_t s;
  monitor_sample_reset(&s);
  checkEq((long)monitor_field(&s, MON_CORE0_PM), (long)MONITOR_UNKNOWN,
          "reset leaves unknown");

  monitor_field_set(&s, MON_RSSI, -57);
  checkEq((long)(int32_t)monitor_field(&s, MON_RSSI), -57, "negative survives");

  monitor_field_set(&s, MON_TOK_IN, 40000);
  checkEq((long)monitor_field(&s, MON_TOK_IN), 40000, "wide field unclamped");
  monitor_field_set(&s, MON_TOK_OUT, -5);
  checkEq((long)monitor_field(&s, MON_TOK_OUT), 0, "wide field floors at zero");
  monitor_field_set(&s, MON_UPTIME_S, 86400);
  checkEq((long)monitor_field(&s, MON_UPTIME_S), 86400, "uptime unclamped");

  // Saturation, not wrap: a 400 KB reading must not come back negative.
  monitor_field_set(&s, MON_SRAM_KB, 400);
  monitor_field_set(&s, MON_PSRAM_KB, 40000);
  checkEq((long)monitor_field(&s, MON_PSRAM_KB), 32767, "high saturation");
  monitor_field_set(&s, MON_MAX_BLOCK_KB, -40000);
  checkEq((long)monitor_field(&s, MON_MAX_BLOCK_KB), -32768, "low saturation");

  checkEq((long)monitor_field(NULL, MON_RSSI), (long)MONITOR_UNKNOWN, "null sample");

  s.tok_in = UINT32_MAX;
  checkEq(monitor_field(&s, MON_TOK_IN), 4294967295LL, "full unsigned counter survives");
  monitor_t wide;
  monitor_init(&wide, 0, 1000);
  monitor_push(&wide, &s, 0);
  int32_t value = 0, lo = 0, hi = 0, avg = 0;
  checkEq(monitor_series(&wide, MON_TOK_IN, &value, 1), 1, "wide series length");
  checkEq(value, INT32_MAX, "wide series saturates");
  checkEq(monitor_range(&wide, MON_TOK_IN, &lo, &hi, &avg), 1, "wide range length");
  checkEq(lo, INT32_MAX, "wide range minimum saturates");
  checkEq(hi, INT32_MAX, "wide range maximum saturates");
  checkEq(avg, INT32_MAX, "wide average saturates");

  // Every field needs a name and a unit slot, and no two may collide: the page
  // keys its DOM on the name.
  int collisions = 0;
  for (int i = 0; i < MON_FIELD_COUNT; ++i) {
    const char* name = monitor_field_name((monitor_field_t)i);
    if (name == NULL || name[0] == '\0') {
      ++collisions;
    }
    for (int j = i + 1; j < MON_FIELD_COUNT; ++j) {
      if (std::strcmp(name, monitor_field_name((monitor_field_t)j)) == 0) {
        ++collisions;
      }
    }
    if (monitor_field_unit((monitor_field_t)i) == NULL) {
      ++collisions;
    }
  }
  checkEq(collisions, 0, "names unique and present");
  checkStr(monitor_field_name(MON_RSSI), "rssi", "rssi name");
  checkStr(monitor_field_name(MON_TOK_IN), "tok_in", "wide name");
  checkStr(monitor_field_name((monitor_field_t)99), "?", "bad field name");
  checkStr(monitor_field_unit(MON_SDIO_KBPS), "KB/s", "kbps unit");
}

static void test_series() {
  monitor_t mon;
  monitor_init(&mon, 0, 1000);
  for (int i = 0; i < 4; ++i) {
    monitor_sample_t s = sample_with(0);
    monitor_field_set(&s, MON_RSSI, -50 - i);
    monitor_push(&mon, &s, (uint32_t)i * 1000u);
  }
  int32_t buf[8];
  checkEq((long)monitor_series(&mon, MON_RSSI, buf, 8), 4, "series length");
  // Oldest first so a sparkline can be drawn left to right in time order.
  checkEq(buf[0], -50, "series oldest first");
  checkEq(buf[3], -53, "series newest last");

  int32_t two[2];
  checkEq((long)monitor_series(&mon, MON_RSSI, two, 2), 2, "series capped");
  checkEq(two[0], -52, "cap keeps the newest window");
  checkEq(two[1], -53, "cap keeps order");

  // The unknown sentinel must survive into the series, or the page cannot tell
  // "not measured" from "measured zero".
  monitor_sample_t fresh = sample_with(0);
  monitor_sample_reset(&fresh);
  monitor_push(&mon, &fresh, 9000);
  checkEq((long)monitor_series(&mon, MON_CORE0_PM, buf, 8), 5, "series with unknown");
  checkEq(buf[4], MONITOR_UNKNOWN, "unknown preserved");
}

static void test_range() {
  monitor_t mon;
  monitor_init(&mon, 0, 1000);
  // Only MODEL_MS and RSSI are set, so every other field stays unknown and the
  // "all unknown" case below is genuinely all unknown.
  monitor_sample_t s;
  monitor_sample_reset(&s);
  monitor_field_set(&s, MON_RSSI, -60);
  monitor_field_set(&s, MON_MODEL_MS, 100);
  monitor_push(&mon, &s, 0);
  monitor_field_set(&s, MON_MODEL_MS, 300);
  monitor_push(&mon, &s, 1000);
  monitor_field_set(&s, MON_MODEL_MS, MONITOR_UNKNOWN);
  monitor_push(&mon, &s, 2000);
  monitor_field_set(&s, MON_MODEL_MS, 200);
  monitor_push(&mon, &s, 3000);

  int32_t lo = 0, hi = 0, avg = 0;
  // The unknown sample is skipped, not counted as zero: as zero it would drag
  // the average down and make a stalled model look fast.
  checkEq((long)monitor_range(&mon, MON_MODEL_MS, &lo, &hi, &avg), 3, "range samples");
  checkEq(lo, 100, "range min");
  checkEq(hi, 300, "range max");
  checkEq(avg, 200, "range avg");

  checkEq((long)monitor_range(&mon, MON_C5_PM, &lo, &hi, &avg), 0, "all unknown");
  checkEq((long)monitor_range(&mon, MON_MODEL_MS, NULL, NULL, NULL), 3,
          "null outputs allowed");
}

static void test_null_safety() {
  monitor_init(NULL, 0, 1000);
  monitor_push(NULL, NULL, 0);
  monitor_sample_reset(NULL);
  checkEq(monitor_due(NULL, 100000) ? 1 : 0, 0, "due null");
  checkEq(monitor_count(NULL), 0, "count null");
  checkEq(monitor_backlog(NULL), 0, "backlog null");
  monitor_field_set(NULL, MON_RSSI, 1);
  monitor_sample_t out;
  checkEq(monitor_at(NULL, 0, &out) ? 1 : 0, 0, "at null");
  int32_t buf[2];
  checkEq((long)monitor_series(NULL, MON_RSSI, buf, 2), 0, "series null");
  checkEq((long)monitor_range(NULL, MON_RSSI, NULL, NULL, NULL), 0, "range null");
}

// A window of realistic values, to prove the min/max path over a full ring.
static void test_full_window() {
  monitor_t mon;
  monitor_init(&mon, 0, 1000);
  for (int i = 0; i < MONITOR_SAMPLES + 10; ++i) {
    monitor_sample_t s = sample_with(0);
    monitor_field_set(&s, MON_SDIO_RTT_US, 4000 + (i % 7) * 100);
    monitor_push(&mon, &s, (uint32_t)i * 1000u);
  }
  checkEq(monitor_count(&mon), MONITOR_SAMPLES, "full window");
  int32_t lo = 0, hi = 0, avg = 0;
  checkEq((long)monitor_range(&mon, MON_SDIO_RTT_US, &lo, &hi, &avg),
          MONITOR_SAMPLES, "full window range");
  checkEq(lo, 4000, "window min");
  checkEq(hi, 4600, "window max");
}

int main() {
  test_budget();
  test_empty();
  test_due();
  test_ring();
  test_fields();
  test_series();
  test_range();
  test_full_window();
  test_null_safety();

  if (g_failures == 0) {
    std::printf("PASS monitor_core (%d checks)\n", g_checks);
    return 0;
  }
  std::printf("FAIL monitor_core (%d of %d checks failed)\n", g_failures, g_checks);
  return 1;
}
