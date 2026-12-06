#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Device-wide event fan-out with a replay window, in plain C so the policy can be
// tested on a PC. No Arduino, no FreeRTOS, no allocation.
//
// WHY THIS EXISTS
// Every page currently polls on its own timer: /api/chat every 1.2 s, /api/agent
// every 2 s, /api/status every 5 s. On a phone that is three TCP connections and
// three JSON documents per few seconds to learn "nothing changed". With a board
// that has one TLS-capable heap and a single-radio AP, that is not free.
//
// The bus replaces the polling with one Server-Sent-Events stream per browser:
// publishers call eventbus_publish() from whatever task they happen to be on,
// and each subscriber's SSE writer wakes up, reads the events it missed, and
// writes them out.
//
// TWO DESIGN DECISIONS WORTH THE WORDS
//
//  1. The replay window is a ring of ENCODED events, not per-subscriber queues.
//     Per-subscriber queues would mean allocating (and bounding) memory per
//     browser; a shared ring means one copy of each event regardless of how many
//     tabs are open, and a slow subscriber simply falls behind and gets told so.
//     A browser that reconnects sends its last sequence number and gets the
//     events since then, or a "restart" marker if they have already been evicted.
//
//  2. A subscriber's callback may NOT publish. Publishes do not nest here: the
//     dispatch loop holds the ring stable while it walks the table, so a callback
//     that published would either deadlock on the adapter's mutex or corrupt the
//     write cursor. The adapter documents this; the core enforces it by only
//     copying out what was already committed.
//
// Publishing from an ISR is forbidden for the same reason the rest of this
// project forbids it: the adapter takes a mutex.
#ifdef __cplusplus
extern "C" {
#endif

// Topics are a bitmask so a subscriber can watch several with one comparison.
// Keep in sync with eventbus_topic_name(); a topic with no publisher is not an
// error, it just never fires.
typedef enum {
  EVENT_TOPIC_LINK = 1u << 0,      // C5 link state, SDIO counters
  EVENT_TOPIC_NET = 1u << 1,       // station/AP state, IP changes
  EVENT_TOPIC_AI = 1u << 2,        // run admitted, finished, failed, queued
  EVENT_TOPIC_CHAT = 1u << 3,      // a chat room message
  EVENT_TOPIC_AGENT = 1u << 4,     // agent run state, tool calls
  EVENT_TOPIC_STORAGE = 1u << 5,   // mount, pressure, eviction
  EVENT_TOPIC_OTA = 1u << 6,       // firmware update progress
  EVENT_TOPIC_LOG = 1u << 7,       // notable log lines (not every Serial print)
  EVENT_TOPIC_ALL = 0xFFu,
} eventbus_topic_t;

#define EVENTBUS_MAX_EVENTS 24     // ring depth, shared by every subscriber
#define EVENTBUS_MAX_PAYLOAD 160   // JSON body kept per event
#define EVENTBUS_MAX_SUBS 6        // one per open SSE stream

typedef struct {
  uint32_t seq;                    // 1-based, monotonic, never reused per boot
  uint8_t topic;                   // a single eventbus_topic_t bit
  uint8_t len;                     // payload bytes actually stored
  uint32_t at_ms;                  // publish time, for the client's own ordering
  char payload[EVENTBUS_MAX_PAYLOAD];
} eventbus_event_t;

// Called once per event while replaying, and once per live event. `sub_ctx` is
// whatever the adapter stored with the subscription, so one C callback can serve
// every SSE stream.
typedef bool (*eventbus_sink_fn)(void* sub_ctx, const eventbus_event_t* ev);

typedef struct {
  bool used;
  uint8_t topics;                  // mask of topics this subscriber wants
  uint32_t next_seq;               // the next event it has not consumed yet
  eventbus_sink_fn sink;
  void* sink_ctx;
  uint32_t delivered;              // events handed to this subscriber
  uint8_t dropped;                 // events it never saw (ring lapped it)
} eventbus_sub_t;

typedef struct {
  eventbus_event_t ring[EVENTBUS_MAX_EVENTS];
  uint8_t head;                    // index of the next slot to write
  uint32_t next_seq;               // sequence for the next publish
  uint32_t oldest_seq;             // lowest seq still in the ring (0 = empty)
  eventbus_sub_t subs[EVENTBUS_MAX_SUBS];
  uint32_t published;
  uint32_t dropped_no_sub;         // topic fired with nobody listening
  uint32_t dropped_ring;           // publisher lapped an unread event
  uint32_t evicted;                // events that left the ring unread
  uint32_t sub_overflow;           // subscribe() with the table full
} eventbus_t;

void eventbus_init(eventbus_t* b);

// Copies `payload` into the ring and returns the sequence number, or 0 when the
// payload does not fit. `topic` is a single EVENT_TOPIC_* bit.
uint32_t eventbus_publish(eventbus_t* b, eventbus_topic_t topic, const char* payload, size_t len,
                          uint32_t now_ms);

// Reserves a slot. `from_seq` is the last sequence the subscriber has already
// seen (0 for "start from now"). Returns a subscription id, or 0 when the table
// is full. The new subscriber is NOT replayed here: call eventbus_pump() to
// deliver, which keeps the delivery path identical for the first event and the
// thousandth.
uint8_t eventbus_subscribe(eventbus_t* b, uint8_t topics, uint32_t from_seq, eventbus_sink_fn sink,
                           void* sink_ctx);
void eventbus_unsubscribe(eventbus_t* b, uint8_t sub_id);

// Hands every subscriber the events it has not seen yet. Returns the number of
// events delivered. A sink that returns false stops that subscriber's delivery
// for this call without losing its position, so a temporarily full socket is a
// pause rather than a gap.
size_t eventbus_pump(eventbus_t* b, uint32_t now_ms);

// How many events this subscriber is behind, and how many it can still catch.
// Used to decide between "resume" and "send a restart marker".
uint32_t eventbus_backlog(const eventbus_t* b, uint8_t sub_id);
bool eventbus_can_resume(const eventbus_t* b, uint32_t from_seq);

const char* eventbus_topic_name(eventbus_topic_t topic);
uint32_t eventbus_oldest_seq(const eventbus_t* b);
uint32_t eventbus_last_seq(const eventbus_t* b);

#ifdef __cplusplus
}  // extern "C"
#endif
