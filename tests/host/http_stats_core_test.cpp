// Host test for protocol/http_stats_core.c
//
// Build: g++ -std=c++17 -O2 -I protocol tests/host/http_stats_core_test.cpp
//            protocol/http_stats_core.c -o tests/host/http_stats_core_test.exe

#include <cstdio>
#include <cstring>
#include <vector>

#include "http_stats_core.h"

namespace {

int gChecks = 0;
int gFails = 0;

void checkEq(unsigned got, unsigned want, const char* what) {
  ++gChecks;
  if (got == want) return;
  ++gFails;
  std::printf("  FAIL %s (got %u, want %u)\n", what, got, want);
}

http_stats_t fresh() {
  http_stats_t st;
  http_stats_reset(&st);
  return st;
}

// Everything recorded at once, so the window holds exactly these values.
void fill(http_stats_t& st, const std::vector<uint32_t>& values) {
  http_stats_reset_window(&st);
  for (size_t i = 0; i < values.size(); ++i) http_stats_record(&st, values[i], false, false);
}

void test_empty() {
  http_stats_t st = fresh();
  checkEq(http_stats_percentile(&st, 95), 0, "empty p95 is 0");
  checkEq(http_stats_mean(&st), 0, "empty mean is 0");
  checkEq(st.count, 0, "empty count");
}

void test_single() {
  http_stats_t st = fresh();
  http_stats_record(&st, 42, false, false);
  checkEq(http_stats_percentile(&st, 50), 42, "one sample p50");
  checkEq(http_stats_percentile(&st, 99), 42, "one sample p99");
  checkEq(http_stats_mean(&st), 42, "one sample mean");
  checkEq(st.requests, 1, "requests counted");
  checkEq(st.max_ms, 42, "max tracked");
}

void test_percentile_rank() {
  // 1..20 ms. Nearest-rank p95 of 20 samples is the 19th value = 19.
  std::vector<uint32_t> v;
  for (uint32_t i = 1; i <= 20; ++i) v.push_back(i);
  http_stats_t st = fresh();
  fill(st, v);
  checkEq(http_stats_percentile(&st, 95), 19, "p95 of 1..20 is 19");
  checkEq(http_stats_percentile(&st, 50), 10, "p50 of 1..20 is 10");
  checkEq(http_stats_percentile(&st, 100), 20, "p100 is the max");
  checkEq(http_stats_percentile(&st, 0), 1, "p0 clamps to the smallest");
  checkEq(http_stats_mean(&st), 10, "mean of 1..20");
}

void test_tail_visible() {
  // The point of a percentile: a slow request must not vanish into the mean.
  std::vector<uint32_t> v;
  for (int i = 0; i < 19; ++i) v.push_back(5);
  v.push_back(900);
  http_stats_t st = fresh();
  fill(st, v);
  checkEq(http_stats_mean(&st), 49, "mean hides the tail (950/20 -> 49)");
  checkEq(http_stats_percentile(&st, 95), 5, "p95 of 20 with one outlier is still 5");
  checkEq(http_stats_percentile(&st, 100), 900, "p100 sees it");
}

void test_saturation() {
  http_stats_t st = fresh();
  http_stats_record(&st, 5 * 60 * 1000u, false, false);
  checkEq(http_stats_percentile(&st, 100), HTTP_STATS_MS_CAP, "long request clamps");
  checkEq(st.max_ms, HTTP_STATS_MS_CAP, "max clamps too");
}

void test_window_wraps() {
  http_stats_t st = fresh();
  // 70 records into a 64-slot ring: the first 6 must be gone.
  for (uint32_t i = 1; i <= 70; ++i) http_stats_record(&st, i, false, false);
  checkEq(st.count, HTTP_STATS_SAMPLES, "window full");
  checkEq(http_stats_percentile(&st, 100), 70, "newest kept");
  checkEq(http_stats_percentile(&st, 0), 7, "oldest evicted (7..70)");
  checkEq(st.requests, 70, "lifetime requests not windowed");
}

void test_counters() {
  http_stats_t st = fresh();
  http_stats_record(&st, 10, false, true);
  http_stats_record(&st, 20, true, false);
  http_stats_record(&st, 30, true, true);
  checkEq(st.requests, 3, "requests");
  checkEq(st.errors, 2, "errors");
  checkEq(st.reused, 2, "reused");
  checkEq(st.conns, 0, "conns untouched by record()");
}

void test_reset_window_keeps_totals() {
  http_stats_t st = fresh();
  st.conns = 7;
  http_stats_record(&st, 100, false, true);
  http_stats_record(&st, 200, false, false);
  http_stats_reset_window(&st);
  checkEq(st.count, 0, "window cleared");
  checkEq(st.requests, 2, "lifetime kept");
  checkEq(st.reused, 1, "reused kept");
  checkEq(st.conns, 7, "conns kept");
  checkEq(http_stats_percentile(&st, 95), 0, "empty window after reset");
}

void test_null_safe() {
  http_stats_reset(nullptr);
  http_stats_reset_window(nullptr);
  http_stats_record(nullptr, 10, false, false);
  checkEq(http_stats_percentile(nullptr, 95), 0, "null percentile");
  checkEq(http_stats_mean(nullptr), 0, "null mean");
}

void test_pct_above_100() {
  std::vector<uint32_t> v;
  v.push_back(3);
  v.push_back(9);
  http_stats_t st = fresh();
  fill(st, v);
  checkEq(http_stats_percentile(&st, 200), 9, "pct clamps to 100");
}

}  // namespace

int main() {
  test_empty();
  test_single();
  test_percentile_rank();
  test_tail_visible();
  test_saturation();
  test_window_wraps();
  test_counters();
  test_reset_window_keeps_totals();
  test_null_safe();
  test_pct_above_100();

  if (gFails == 0) {
    std::printf("PASS http_stats_core (%d checks)\n", gChecks);
    return 0;
  }
  std::printf("FAIL http_stats_core (%d/%d checks failed)\n", gFails, gChecks);
  return 1;
}
