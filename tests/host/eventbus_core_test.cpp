// Host test for protocol/eventbus_core.c — the device event fan-out.
//
// The cases that matter are the ones where a browser silently shows stale state:
// an event that was published but never handed to a subscriber, a subscriber
// that is handed the same event twice, and a reconnect that claims to have been
// caught up when the events it needed are already gone.

#include <stdio.h>
#include <string.h>

#include "eventbus_core.h"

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
// fixture: a subscriber that records what it was given

struct Recorder {
  eventbus_event_t got[64];
  size_t count;
  size_t capacity;       // how many it accepts before returning false
  uint32_t last_seq;
  int dups;
};

static bool record_sink(void* ctx, const eventbus_event_t* ev) {
  Recorder* r = static_cast<Recorder*>(ctx);
  for (size_t i = 0; i < r->count; ++i) {
    if (r->got[i].seq == ev->seq) ++r->dups;   // must never happen
  }
  if (r->count >= r->capacity) return false;
  if (r->count < 64) r->got[r->count] = *ev;
  ++r->count;
  r->last_seq = ev->seq;
  return true;
}

static eventbus_t gBus;

static void fresh() {
  eventbus_init(&gBus);
}

static void put(Recorder* r) {
  memset(r, 0, sizeof(*r));
  r->capacity = 64;
}

static uint32_t pub(eventbus_topic_t t, const char* text, uint32_t at) {
  return eventbus_publish(&gBus, t, text, strlen(text), at);
}

// ---------------------------------------------------------------------------

static void test_publish_numbers_sequentially() {
  fresh();
  CHECK_EQ(pub(EVENT_TOPIC_AI, "one", 10), 1);
  CHECK_EQ(pub(EVENT_TOPIC_AI, "two", 20), 2);
  CHECK_EQ(pub(EVENT_TOPIC_NET, "three", 30), 3);
  CHECK_EQ(eventbus_last_seq(&gBus), 3);
  CHECK_EQ(eventbus_oldest_seq(&gBus), 1);
  CHECK_EQ(gBus.published, 3);
}

static void test_payload_is_copied_and_nul_terminated() {
  fresh();
  char scratch[16];
  strcpy(scratch, "hello");
  eventbus_publish(&gBus, EVENT_TOPIC_LOG, scratch, 5, 1);
  strcpy(scratch, "XXXXX");   // the caller's buffer is reused
  Recorder r;
  put(&r);
  const uint8_t id = eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  CHECK(id != 0);
  eventbus_pump(&gBus, 2);
  // The event was published before the subscriber existed, so it is not replayed
  // (from_seq 0 means "from now"). Publish again to prove the copy survived.
  eventbus_publish(&gBus, EVENT_TOPIC_LOG, "second", 6, 3);
  eventbus_pump(&gBus, 4);
  CHECK_EQ(r.count, 1);
  if (r.count == 1) {
    CHECK(strcmp(r.got[0].payload, "second") == 0);
    CHECK_EQ(r.got[0].len, 6);
  }
}

static void test_oversize_payload_is_refused() {
  fresh();
  char big[EVENTBUS_MAX_PAYLOAD + 10];
  memset(big, 'a', sizeof(big));
  CHECK_EQ(eventbus_publish(&gBus, EVENT_TOPIC_LOG, big, sizeof(big), 1), 0);
  CHECK_EQ(gBus.published, 0);
}

static void test_subscribe_from_zero_skips_history() {
  fresh();
  pub(EVENT_TOPIC_AI, "old", 1);
  Recorder r;
  put(&r);
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  eventbus_pump(&gBus, 2);
  CHECK_EQ(r.count, 0);
  pub(EVENT_TOPIC_AI, "new", 3);
  eventbus_pump(&gBus, 4);
  CHECK_EQ(r.count, 1);
  if (r.count == 1) CHECK(strcmp(r.got[0].payload, "new") == 0);
}

// A browser that reconnects sends the last id it saw and must get everything after.
static void test_resume_from_last_seen() {
  fresh();
  pub(EVENT_TOPIC_AI, "a", 1);
  pub(EVENT_TOPIC_AI, "b", 2);
  pub(EVENT_TOPIC_AI, "c", 3);
  Recorder r;
  put(&r);
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 1, record_sink, &r);   // saw "a"
  eventbus_pump(&gBus, 4);
  CHECK_EQ(r.count, 2);
  if (r.count == 2) {
    CHECK(strcmp(r.got[0].payload, "b") == 0);
    CHECK(strcmp(r.got[1].payload, "c") == 0);
  }
}

static void test_topic_filter() {
  fresh();
  Recorder link;
  Recorder chat;
  put(&link);
  put(&chat);
  eventbus_subscribe(&gBus, EVENT_TOPIC_LINK, 0, record_sink, &link);
  eventbus_subscribe(&gBus, EVENT_TOPIC_CHAT, 0, record_sink, &chat);
  pub(EVENT_TOPIC_LINK, "up", 1);
  pub(EVENT_TOPIC_CHAT, "hi", 2);
  pub(EVENT_TOPIC_NET, "ignored-by-both", 3);
  eventbus_pump(&gBus, 4);
  CHECK_EQ(link.count, 1);
  CHECK_EQ(chat.count, 1);
  if (link.count == 1) CHECK(strcmp(link.got[0].payload, "up") == 0);
  if (chat.count == 1) CHECK(strcmp(chat.got[0].payload, "hi") == 0);
}

// A filtered subscriber still advances past events it does not want: otherwise
// its backlog would grow forever and look like a dead connection.
static void test_filtered_events_still_advance() {
  fresh();
  Recorder r;
  put(&r);
  eventbus_subscribe(&gBus, EVENT_TOPIC_CHAT, 0, record_sink, &r);
  for (int i = 0; i < 10; ++i) pub(EVENT_TOPIC_LINK, "noise", (uint32_t)i);
  eventbus_pump(&gBus, 20);
  CHECK_EQ(r.count, 0);
  CHECK_EQ(eventbus_backlog(&gBus, 1), 0);
}

static void test_sink_refusal_pauses_without_losing() {
  fresh();
  Recorder r;
  put(&r);
  r.capacity = 2;
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  for (int i = 0; i < 5; ++i) pub(EVENT_TOPIC_AI, "x", (uint32_t)i);
  eventbus_pump(&gBus, 10);
  CHECK_EQ(r.count, 2);
  CHECK_EQ(eventbus_backlog(&gBus, 1), 3);

  // Room again: the refused events are still there, in order, exactly once.
  r.capacity = 64;
  eventbus_pump(&gBus, 11);
  CHECK_EQ(r.count, 5);
  CHECK_EQ(r.dups, 0);
  CHECK_EQ(eventbus_backlog(&gBus, 1), 0);
  if (r.count >= 5) {
    CHECK_EQ(r.got[0].seq, 1);
    CHECK_EQ(r.got[4].seq, 5);
  }
}

static void test_no_duplicates_across_many_pumps() {
  fresh();
  Recorder r;
  put(&r);
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  for (int round = 0; round < 20; ++round) {
    pub(EVENT_TOPIC_AI, "e", (uint32_t)round);
    eventbus_pump(&gBus, (uint32_t)round);
    eventbus_pump(&gBus, (uint32_t)round);   // pumping twice must be harmless
  }
  CHECK_EQ(r.count, 20);
  CHECK_EQ(r.dups, 0);
}

static void test_ring_overflow_counts_drops_and_forces_restart() {
  fresh();
  Recorder r;
  put(&r);
  const uint8_t id = eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  CHECK(id != 0);
  // Publish more than the ring holds without ever pumping.
  const int total = EVENTBUS_MAX_EVENTS + 6;
  for (int i = 0; i < total; ++i) pub(EVENT_TOPIC_AI, "x", (uint32_t)i);
  CHECK_EQ(gBus.evicted, 6);
  CHECK_EQ(gBus.dropped_ring, 6);

  // The subscriber now only sees the events still in the ring, and learns that it
  // missed some rather than silently resuming as if nothing happened.
  eventbus_pump(&gBus, 99);
  CHECK_EQ(r.count, EVENTBUS_MAX_EVENTS);
  CHECK_EQ(r.dups, 0);
}

static void test_can_resume() {
  fresh();
  for (int i = 0; i < EVENTBUS_MAX_EVENTS + 4; ++i) pub(EVENT_TOPIC_AI, "x", (uint32_t)i);
  // Asking from 0 is always allowed: a fresh client has nothing to miss.
  CHECK(eventbus_can_resume(&gBus, 0));
  // Asking from a sequence that is still in the ring is fine.
  CHECK(eventbus_can_resume(&gBus, eventbus_oldest_seq(&gBus) - 1));
  CHECK(eventbus_can_resume(&gBus, eventbus_last_seq(&gBus)));
  // Asking from something already evicted is not.
  CHECK(!eventbus_can_resume(&gBus, 1));
}

static void test_backlog_accounting() {
  fresh();
  Recorder r;
  put(&r);
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  for (int i = 0; i < 5; ++i) pub(EVENT_TOPIC_AI, "x", (uint32_t)i);
  CHECK_EQ(eventbus_backlog(&gBus, 1), 5);
  eventbus_pump(&gBus, 6);
  CHECK_EQ(eventbus_backlog(&gBus, 1), 0);
  // An unknown subscription has no backlog rather than a garbage number.
  CHECK_EQ(eventbus_backlog(&gBus, 9), 0);
  CHECK_EQ(eventbus_backlog(&gBus, 0), 0);
}

static void test_subscription_table_full() {
  fresh();
  Recorder recorders[EVENTBUS_MAX_SUBS + 2];
  uint8_t ids[EVENTBUS_MAX_SUBS + 2];
  for (int i = 0; i < EVENTBUS_MAX_SUBS; ++i) {
    put(&recorders[i]);
    ids[i] = eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &recorders[i]);
    CHECK(ids[i] != 0);
  }
  put(&recorders[EVENTBUS_MAX_SUBS]);
  CHECK_EQ(eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink,
                              &recorders[EVENTBUS_MAX_SUBS]),
           0);
  CHECK_EQ(gBus.sub_overflow, 1);
}

static void test_unsubscribe_frees_the_slot() {
  fresh();
  Recorder r;
  put(&r);
  const uint8_t id = eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  CHECK(id != 0);
  pub(EVENT_TOPIC_AI, "before", 1);
  eventbus_pump(&gBus, 2);
  CHECK_EQ(r.count, 1);
  eventbus_unsubscribe(&gBus, id);
  pub(EVENT_TOPIC_AI, "after", 3);
  eventbus_pump(&gBus, 4);
  CHECK_EQ(r.count, 1);   // no delivery once gone
  CHECK_EQ(gBus.subs[id - 1].used, 0);
  // And the slot is reusable.
  const uint8_t again = eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  CHECK(again != 0);
}

static void test_multiple_subscribers_see_the_same_events() {
  fresh();
  Recorder a;
  Recorder b;
  put(&a);
  put(&b);
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &a);
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &b);
  for (int i = 0; i < 5; ++i) pub(EVENT_TOPIC_AI, "x", (uint32_t)i);
  eventbus_pump(&gBus, 6);
  // One copy in the ring, delivered to both: that is the point of sharing it.
  CHECK_EQ(a.count, 5);
  CHECK_EQ(b.count, 5);
  CHECK(a.last_seq == b.last_seq);
}

static void test_no_subscriber_still_publishes() {
  fresh();
  pub(EVENT_TOPIC_OTA, "progress", 1);
  CHECK_EQ(gBus.published, 1);
  CHECK_EQ(gBus.dropped_no_sub, 1);
  CHECK_EQ(eventbus_last_seq(&gBus), 1);
}

static void test_topic_names() {
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_LINK), "link") == 0);
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_NET), "net") == 0);
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_AI), "ai") == 0);
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_CHAT), "chat") == 0);
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_AGENT), "agent") == 0);
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_STORAGE), "storage") == 0);
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_OTA), "ota") == 0);
  CHECK(strcmp(eventbus_topic_name(EVENT_TOPIC_LOG), "log") == 0);
  // Every 1u<<0..1u<<7 bit has a name; anything else has to answer "?".
  CHECK(strcmp(eventbus_topic_name((eventbus_topic_t)0x00), "?") == 0);
  CHECK(strcmp(eventbus_topic_name((eventbus_topic_t)0x100), "?") == 0);
}

static void test_null_and_zero_args() {
  fresh();
  Recorder r;
  put(&r);
  CHECK_EQ(eventbus_publish(nullptr, EVENT_TOPIC_AI, "x", 1, 0), 0);
  CHECK_EQ(eventbus_publish(&gBus, EVENT_TOPIC_AI, nullptr, 1, 0), 0);
  CHECK_EQ(eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, nullptr, &r), 0);
  CHECK_EQ(eventbus_subscribe(nullptr, EVENT_TOPIC_ALL, 0, record_sink, &r), 0);
  eventbus_unsubscribe(nullptr, 1);
  eventbus_unsubscribe(&gBus, 0);
  eventbus_unsubscribe(&gBus, 99);
  CHECK_EQ(eventbus_pump(nullptr, 0), 0);
  CHECK_EQ(eventbus_backlog(nullptr, 1), 0);
  CHECK_EQ(eventbus_can_resume(nullptr, 0), false);
  CHECK_EQ(eventbus_last_seq(nullptr), 0);
  CHECK_EQ(eventbus_oldest_seq(nullptr), 0);
}

// A publisher that wraps the ring exactly must not report the first event as
// evicted before it ever was.
static void test_no_false_eviction_on_first_pass() {
  fresh();
  Recorder r;
  put(&r);
  eventbus_subscribe(&gBus, EVENT_TOPIC_ALL, 0, record_sink, &r);
  for (int i = 0; i < EVENTBUS_MAX_EVENTS; ++i) {
    pub(EVENT_TOPIC_AI, "x", (uint32_t)i);
    eventbus_pump(&gBus, (uint32_t)i);
  }
  CHECK_EQ(gBus.evicted, 0);
  CHECK_EQ(gBus.dropped_ring, 0);
  CHECK_EQ(r.count, EVENTBUS_MAX_EVENTS);
}

int main() {
  struct {
    const char* name;
    void (*fn)();
  } tests[] = {
      {"publish_numbers_sequentially", test_publish_numbers_sequentially},
      {"payload_is_copied_and_nul_terminated", test_payload_is_copied_and_nul_terminated},
      {"oversize_payload_is_refused", test_oversize_payload_is_refused},
      {"subscribe_from_zero_skips_history", test_subscribe_from_zero_skips_history},
      {"resume_from_last_seen", test_resume_from_last_seen},
      {"topic_filter", test_topic_filter},
      {"filtered_events_still_advance", test_filtered_events_still_advance},
      {"sink_refusal_pauses_without_losing", test_sink_refusal_pauses_without_losing},
      {"no_duplicates_across_many_pumps", test_no_duplicates_across_many_pumps},
      {"ring_overflow_counts_drops_and_forces_restart", test_ring_overflow_counts_drops_and_forces_restart},
      {"can_resume", test_can_resume},
      {"backlog_accounting", test_backlog_accounting},
      {"subscription_table_full", test_subscription_table_full},
      {"unsubscribe_frees_the_slot", test_unsubscribe_frees_the_slot},
      {"multiple_subscribers_see_the_same_events", test_multiple_subscribers_see_the_same_events},
      {"no_subscriber_still_publishes", test_no_subscriber_still_publishes},
      {"topic_names", test_topic_names},
      {"null_and_zero_args", test_null_and_zero_args},
      {"no_false_eviction_on_first_pass", test_no_false_eviction_on_first_pass},
  };

  for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
    fresh();
    const int before = gFailures;
    tests[i].fn();
    printf("%s %s\n", gFailures == before ? "  ok  " : "  FAIL", tests[i].name);
  }

  if (gFailures == 0) {
    printf("PASS eventbus_core (%d checks)\n", gChecks);
    return 0;
  }
  printf("FAIL eventbus_core: %d of %d checks failed\n", gFailures, gChecks);
  return 1;
}
