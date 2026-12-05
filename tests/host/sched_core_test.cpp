// Host test for protocol/sched_core.c — the AI run admission policy.
//
// The cases worth having are the ones where a bug is invisible in the field: a
// slot that is never returned (queue turns into a dead end), a waiter that is
// promoted twice (two runs share one TLS client), and a position that counts
// down wrong (the browser shows a queue that never reaches zero).

#include <stdio.h>
#include <string.h>

#include "sched_core.h"

static int gFailures = 0;
static int gChecks = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    ++gChecks;                                                             \
    if (!(cond)) {                                                         \
      ++gFailures;                                                         \
      printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);             \
    }                                                                      \
  } while (0)

#define CHECK_EQ(a, b)                                                     \
  do {                                                                     \
    ++gChecks;                                                             \
    const long _a = (long)(a);                                             \
    const long _b = (long)(b);                                             \
    if (_a != _b) {                                                        \
      ++gFailures;                                                         \
      printf("  FAIL %s:%d  %s == %s  (%ld != %ld)\n", __FILE__, __LINE__, \
             #a, #b, _a, _b);                                              \
    }                                                                      \
  } while (0)

// ---------------------------------------------------------------------------
// fixtures

// Heap hook driven by the test: `free_blocks` is how many more runs the fake
// board can treat as admissible. Setting it to 0 models "the largest free block
// is too small for a TLS handshake" without modelling actual memory.
struct Heap {
  int free_blocks;
  size_t last_want;
  int calls;
};

static bool heap_admit(void* ctx, size_t want_bytes) {
  Heap* h = static_cast<Heap*>(ctx);
  ++h->calls;
  h->last_want = want_bytes;
  if (h->free_blocks <= 0) return false;
  --h->free_blocks;
  return true;
}

static void give_back(Heap* h, int n) { h->free_blocks += n; }

static sched_t gSched;
static Heap gHeap;

static void fresh(int blocks) {
  gHeap.free_blocks = blocks;
  gHeap.last_want = 0;
  gHeap.calls = 0;
  sched_init(&gSched, heap_admit, &gHeap, 40000);
}

// ---------------------------------------------------------------------------

static void test_immediate_admission() {
  fresh(2);
  uint16_t t = 0;
  CHECK_EQ(sched_take(&gSched, "a", 1000, &t), SCHED_TAKE_OK);
  CHECK(t != 0);
  CHECK(sched_running(&gSched, t));
  CHECK_EQ(sched_running_count(&gSched), 1);
  CHECK_EQ(sched_waiting(&gSched), 0);
  CHECK_EQ(gHeap.last_want, 40000u);
}

static void test_queue_when_heap_is_tight() {
  fresh(0);
  uint16_t a = 0;
  uint16_t b = 0;
  CHECK_EQ(sched_take(&gSched, "a", 1000, &a), SCHED_TAKE_WAITING);
  CHECK_EQ(sched_take(&gSched, "b", 1001, &b), SCHED_TAKE_WAITING);
  CHECK_EQ(sched_waiting(&gSched), 2);
  CHECK_EQ(sched_running_count(&gSched), 0);
  CHECK_EQ(sched_position(&gSched, a), 1);
  CHECK_EQ(sched_position(&gSched, b), 2);

  // Memory comes back: the older ticket goes first, and only one fits.
  gHeap.free_blocks = 1;
  sched_tick(&gSched, 2000);
  CHECK(sched_running(&gSched, a));
  CHECK_EQ(sched_state(&gSched, b), SCHED_WAITING);
  CHECK_EQ(sched_position(&gSched, b), 1);  // no longer second
}

static void test_fifo_order() {
  fresh(0);
  uint16_t t[4] = {0, 0, 0, 0};
  const char* ids[4] = {"a", "b", "c", "d"};
  // Same millis for all four on purpose: FIFO must then fall back to ticket order.
  for (int i = 0; i < 4; ++i) CHECK_EQ(sched_take(&gSched, ids[i], 5000, &t[i]), SCHED_TAKE_WAITING);

  gHeap.free_blocks = 4;
  sched_tick(&gSched, 6000);
  CHECK_EQ(sched_running_count(&gSched), 4);
  for (int i = 0; i < 4; ++i) CHECK(sched_running(&gSched, t[i]));
}

static void test_slot_ceiling() {
  fresh(SCHED_MAX_TASKS + 4);
  uint16_t t = 0;
  for (int i = 0; i < SCHED_MAX_TASKS; ++i) {
    char id[8];
    snprintf(id, sizeof(id), "s%d", i);
    CHECK_EQ(sched_take(&gSched, id, 1000, &t), SCHED_TAKE_OK);
  }
  char next[8] = "extra";
  uint16_t extra = 0;
  CHECK_EQ(sched_take(&gSched, next, 1001, &extra), SCHED_TAKE_WAITING);
  CHECK_EQ(sched_running_count(&gSched), SCHED_MAX_TASKS);
  CHECK_EQ(sched_waiting(&gSched), 1);
}

static void test_ticket_table_full() {
  fresh(0);
  uint16_t t = 0;
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    char id[8];
    snprintf(id, sizeof(id), "w%d", i);
    CHECK_EQ(sched_take(&gSched, id, 1000, &t), SCHED_TAKE_WAITING);
  }
  const uint32_t before = gSched.rejected_full;
  uint16_t over = 0;
  CHECK_EQ(sched_take(&gSched, "one-more", 1001, &over), SCHED_TAKE_FULL);
  CHECK_EQ(over, 0);
  CHECK_EQ(gSched.rejected_full, before + 1);
}

// A browser that hits "send" twice must not get two places in line.
static void test_same_id_is_idempotent() {
  fresh(0);
  uint16_t first = 0;
  uint16_t again = 0;
  CHECK_EQ(sched_take(&gSched, "session-1", 1000, &first), SCHED_TAKE_WAITING);
  CHECK_EQ(sched_take(&gSched, "session-1", 1001, &again), SCHED_TAKE_WAITING);
  CHECK_EQ(first, again);
  CHECK_EQ(sched_waiting(&gSched), 1);
}

static void test_anonymous_ids_do_not_merge() {
  fresh(0);
  uint16_t a = 0;
  uint16_t b = 0;
  CHECK_EQ(sched_take(&gSched, "", 1000, &a), SCHED_TAKE_WAITING);
  CHECK_EQ(sched_take(&gSched, "", 1001, &b), SCHED_TAKE_WAITING);
  CHECK(a != b);
  CHECK_EQ(sched_waiting(&gSched), 2);
}

static void test_budget_timeout_frees_the_slot() {
  fresh(1);
  uint16_t t = 0;
  CHECK_EQ(sched_take(&gSched, "slow", 1000, &t), SCHED_TAKE_OK);

  // Just before the cap: still running.
  sched_tick(&gSched, 1000 + SCHED_DEFAULT_BUDGET_MS - 1);
  CHECK(sched_running(&gSched, t));

  // At the cap: reclaimed without the owner's help, and the ticket stays DONE
  // for exactly this tick so the owner can learn why it lost the slot.
  sched_tick(&gSched, 1000 + SCHED_DEFAULT_BUDGET_MS);
  CHECK_EQ(sched_state(&gSched, t), SCHED_DONE);
  CHECK_EQ(sched_reason(&gSched, t), SCHED_REASON_TIMEOUT);
  CHECK_EQ(gSched.timed_out_total, 1);
  CHECK_EQ(sched_running_count(&gSched), 0);

  // The next tick reaps it, so the table does not fill up with corpses.
  sched_tick(&gSched, 1000 + SCHED_DEFAULT_BUDGET_MS + 1);
  CHECK_EQ(sched_state(&gSched, t), SCHED_UNUSED);
}

static void test_timeout_arms_backoff() {
  fresh(2);
  uint16_t t = 0;
  CHECK_EQ(sched_take(&gSched, "flaky", 1000, &t), SCHED_TAKE_OK);
  sched_tick(&gSched, 1000 + SCHED_DEFAULT_BUDGET_MS);
  CHECK_EQ(sched_state(&gSched, t), SCHED_DONE);

  // Right after the timeout the same session may not queue again.
  CHECK(sched_in_backoff(&gSched, "flaky", 1000 + SCHED_DEFAULT_BUDGET_MS));
  // After the first delay it may.
  CHECK(!sched_in_backoff(&gSched, "flaky",
                          1000 + SCHED_DEFAULT_BUDGET_MS + SCHED_RETRY_BASE_MS));
  // A different session is unaffected.
  CHECK(!sched_in_backoff(&gSched, "other", 1000 + SCHED_DEFAULT_BUDGET_MS));
  // An anonymous run carries no id, so nothing is recorded for it.
  CHECK(!sched_in_backoff(&gSched, "", 1000 + SCHED_DEFAULT_BUDGET_MS));
}

static void test_backoff_doubles_then_caps() {
  fresh(1);
  uint32_t now = 1000;
  uint32_t last_delay = 0;
  for (int round = 0; round < 8; ++round) {
    // Wait out whatever delay the previous round armed, then queue again.
    while (sched_in_backoff(&gSched, "repeat", now)) now += 500;

    // Each round is an independent run: hand the fake board its admission budget
    // back, otherwise every round after the first is simply queued (which is
    // correct behaviour but tests nothing about retry delays).
    gHeap.free_blocks = 1;
    uint16_t t = 0;
    CHECK_EQ(sched_take(&gSched, "repeat", now, &t), SCHED_TAKE_OK);
    now += SCHED_DEFAULT_BUDGET_MS;
    sched_tick(&gSched, now);   // times it out
    CHECK_EQ(sched_reason(&gSched, t), SCHED_REASON_TIMEOUT);

    uint32_t delay = 0;
    for (uint32_t step = 500; step <= SCHED_RETRY_MAX_MS * 4; step += 500) {
      if (!sched_in_backoff(&gSched, "repeat", now + step)) {
        delay = step;
        break;
      }
    }
    CHECK(delay > 0);
    CHECK(delay <= SCHED_RETRY_MAX_MS + 500);
    // Monotonic growth until the cap, then flat.
    if (last_delay != 0) CHECK(delay >= last_delay || last_delay >= SCHED_RETRY_MAX_MS);
    last_delay = delay;
    sched_tick(&gSched, now + 1);   // reap the DONE ticket
    now += 2;
  }
  CHECK_EQ(gSched.timed_out_total, 8);
}

static void test_release_by_owner() {
  fresh(1);
  uint16_t t = 0;
  CHECK_EQ(sched_take(&gSched, "a", 1000, &t), SCHED_TAKE_OK);
  sched_release(&gSched, t, SCHED_REASON_DONE, 1500);
  CHECK_EQ(sched_state(&gSched, t), SCHED_DONE);
  CHECK_EQ(sched_reason(&gSched, t), SCHED_REASON_DONE);
  CHECK_EQ(sched_running_count(&gSched), 0);
  CHECK_EQ(gSched.completed_total, 1);

  // Releasing twice must not double-count or claw back somebody else's slot.
  sched_release(&gSched, t, SCHED_REASON_DONE, 1600);
  CHECK_EQ(gSched.completed_total, 1);
}

// The important one: finishing a run must let the next waiter start immediately,
// not on the next tick — otherwise every hand-off costs a poll interval.
static void test_release_admits_next_waiter() {
  fresh(1);
  uint16_t a = 0;
  uint16_t b = 0;
  CHECK_EQ(sched_take(&gSched, "a", 1000, &a), SCHED_TAKE_OK);
  CHECK_EQ(sched_take(&gSched, "b", 1001, &b), SCHED_TAKE_WAITING);

  give_back(&gHeap, 1);
  sched_release(&gSched, a, SCHED_REASON_DONE, 2000);
  CHECK(sched_running(&gSched, b));
  CHECK_EQ(sched_waiting(&gSched), 0);
}

static void test_leave_line_does_not_arm_backoff() {
  fresh(0);
  uint16_t t = 0;
  CHECK_EQ(sched_take(&gSched, "quitter", 1000, &t), SCHED_TAKE_WAITING);
  sched_release(&gSched, t, SCHED_REASON_CANCELLED, 1100);
  CHECK_EQ(sched_state(&gSched, t), SCHED_DONE);
  CHECK(!sched_in_backoff(&gSched, "quitter", 1200));
}

// The expired run must not be re-admitted ahead of the people already in line:
// it is DONE and gone from the queue the moment its budget expires.
static void test_expired_run_does_not_rejoin_queue() {
  fresh(1);
  uint16_t slow = 0;
  CHECK_EQ(sched_take(&gSched, "slow", 1000, &slow), SCHED_TAKE_OK);
  uint16_t a = 0;
  CHECK_EQ(sched_take(&gSched, "a", 1001, &a), SCHED_TAKE_WAITING);
  CHECK_EQ(sched_waiting(&gSched), 1);

  sched_tick(&gSched, 1000 + SCHED_DEFAULT_BUDGET_MS);  // "slow" times out
  CHECK_EQ(gSched.timed_out_total, 1);

  give_back(&gHeap, 1);
  sched_tick(&gSched, 1000 + SCHED_DEFAULT_BUDGET_MS + 1);
  // The slot went to "a", not back to "slow".
  CHECK(sched_running(&gSched, a));
  CHECK_EQ(sched_state(&gSched, slow), SCHED_UNUSED);
  CHECK_EQ(sched_running_count(&gSched), 1);
  // And "slow" has to serve its delay before it can queue again.
  CHECK_EQ(sched_take(&gSched, "slow", 1000 + SCHED_DEFAULT_BUDGET_MS + 2, &slow),
           SCHED_TAKE_BACKOFF);
}

static void test_peak_and_counters() {
  fresh(3);
  uint16_t t1 = 0;
  uint16_t t2 = 0;
  CHECK_EQ(sched_take(&gSched, "a", 1000, &t1), SCHED_TAKE_OK);
  CHECK_EQ(sched_take(&gSched, "b", 1001, &t2), SCHED_TAKE_OK);
  CHECK_EQ(gSched.peak_running, 2);
  CHECK_EQ(gSched.admitted_total, 2);
  sched_release(&gSched, t1, SCHED_REASON_DONE, 2000);
  sched_release(&gSched, t2, SCHED_REASON_DONE, 2001);
  CHECK_EQ(gSched.completed_total, 2);
  CHECK_EQ(gSched.peak_running, 2);
}

static void test_null_and_unknown_tickets() {
  fresh(1);
  uint16_t t = 0;
  CHECK_EQ(sched_take(nullptr, "a", 0, &t), SCHED_TAKE_INVALID);
  sched_tick(nullptr, 0);
  sched_release(nullptr, 1, SCHED_REASON_DONE, 0);

  CHECK_EQ(sched_state(&gSched, 0), SCHED_UNUSED);
  CHECK_EQ(sched_state(&gSched, 12345), SCHED_UNUSED);
  CHECK_EQ(sched_reason(&gSched, 12345), SCHED_REASON_NONE);
  CHECK(!sched_running(&gSched, 12345));
  CHECK_EQ(sched_position(&gSched, 12345), 0);
}

// millis() wraps after 49 days; a board that has been up that long must still
// time runs out rather than leaving every slot occupied forever.
static void test_millis_wrap() {
  fresh(1);
  const uint32_t start = 0xFFFFF000u;
  uint16_t t = 0;
  CHECK_EQ(sched_take(&gSched, "wrap", start, &t), SCHED_TAKE_OK);
  const uint32_t deadline = start + SCHED_DEFAULT_BUDGET_MS;
  CHECK(deadline < start);  // the fixture really does wrap

  sched_tick(&gSched, start + 1000);  // wrapped, still inside the budget
  CHECK(sched_running(&gSched, t));
  sched_tick(&gSched, deadline);
  CHECK_EQ(sched_state(&gSched, t), SCHED_DONE);
  CHECK_EQ(sched_reason(&gSched, t), SCHED_REASON_TIMEOUT);
  // One tick later it is reaped, i.e. the wrap did not park it forever.
  sched_tick(&gSched, deadline + 1);
  CHECK_EQ(sched_state(&gSched, t), SCHED_UNUSED);
}

static void test_no_admit_hook_means_unlimited() {
  sched_t s;
  sched_init(&s, nullptr, nullptr, 0);
  uint16_t t = 0;
  CHECK_EQ(sched_take(&s, "a", 0, &t), SCHED_TAKE_OK);
  CHECK(sched_running(&s, t));
}

// The retry table is small; a flood of distinct failing ids must not corrupt it
// or lose the entry for an id that is still waiting out its delay.
static void test_backoff_table_overflow() {
  fresh(1);
  uint32_t now = 1000;
  const int rounds = SCHED_MAX_BACKOFF + 4;
  for (int i = 0; i < rounds; ++i) {
    char id[16];
    snprintf(id, sizeof(id), "id%d", i);
    uint16_t t = 0;
    gHeap.free_blocks = 1;   // each round is a fresh admission opportunity
    CHECK_EQ(sched_take(&gSched, id, now, &t), SCHED_TAKE_OK);
    now += SCHED_DEFAULT_BUDGET_MS;
    sched_tick(&gSched, now);        // times it out, arming backoff
    sched_tick(&gSched, now + 1);    // reaps the DONE ticket
  }
  // More failures than the table can hold: the newest ids are still recorded and
  // the oldest were evicted, but every query stays safe.
  char last[16];
  snprintf(last, sizeof(last), "id%d", rounds - 1);
  CHECK(sched_in_backoff(&gSched, last, now));
  CHECK(!sched_in_backoff(&gSched, "id0", now));
}

int main() {
  struct {
    const char* name;
    void (*fn)();
  } tests[] = {
      {"immediate_admission", test_immediate_admission},
      {"queue_when_heap_is_tight", test_queue_when_heap_is_tight},
      {"fifo_order", test_fifo_order},
      {"slot_ceiling", test_slot_ceiling},
      {"ticket_table_full", test_ticket_table_full},
      {"same_id_is_idempotent", test_same_id_is_idempotent},
      {"anonymous_ids_do_not_merge", test_anonymous_ids_do_not_merge},
      {"budget_timeout_frees_the_slot", test_budget_timeout_frees_the_slot},
      {"timeout_arms_backoff", test_timeout_arms_backoff},
      {"backoff_doubles_then_caps", test_backoff_doubles_then_caps},
      {"release_by_owner", test_release_by_owner},
      {"release_admits_next_waiter", test_release_admits_next_waiter},
      {"leave_line_does_not_arm_backoff", test_leave_line_does_not_arm_backoff},
      {"expired_run_does_not_rejoin_queue", test_expired_run_does_not_rejoin_queue},
      {"peak_and_counters", test_peak_and_counters},
      {"null_and_unknown_tickets", test_null_and_unknown_tickets},
      {"millis_wrap", test_millis_wrap},
      {"no_admit_hook_means_unlimited", test_no_admit_hook_means_unlimited},
      {"backoff_table_overflow", test_backoff_table_overflow},
  };

  for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
    fresh(1);
    const int before = gFailures;
    tests[i].fn();
    printf("%s %s\n", gFailures == before ? "  ok  " : "  FAIL", tests[i].name);
  }

  if (gFailures == 0) {
    printf("PASS sched_core (%d checks)\n", gChecks);
    return 0;
  }
  printf("FAIL sched_core: %d of %d checks failed\n", gFailures, gChecks);
  return 1;
}
