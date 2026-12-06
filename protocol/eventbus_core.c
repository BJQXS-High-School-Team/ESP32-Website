#include "eventbus_core.h"

#include <string.h>

// Pure C: compiled by the xtensa C compiler, the riscv C compiler and the host
// g++ for the unit test. NULL, not nullptr.

void eventbus_init(eventbus_t* b) {
  if (b == NULL) return;
  memset(b, 0, sizeof(*b));
  b->next_seq = 1;  // sequence 0 means "nothing yet"
}

// Index of the ring slot holding `seq`, or -1 when it is not there. Used by the
// replay path: a subscriber that reconnects asks for "since N" and every event
// after N must still be reachable, or it is told to restart instead.
static int slot_of(const eventbus_t* b, uint32_t seq) {
  for (int i = 0; i < EVENTBUS_MAX_EVENTS; ++i) {
    if (b->ring[i].seq == seq) return i;
  }
  return -1;
}

uint32_t eventbus_publish(eventbus_t* b, eventbus_topic_t topic, const char* payload, size_t len,
                          uint32_t now_ms) {
  if (b == NULL || payload == NULL) return 0;
  if (len > EVENTBUS_MAX_PAYLOAD) return 0;

  // A publisher writing over a slot some subscriber has not read yet is a real
  // loss, so it is counted: the browser will be told to restart, and the monitor
  // page can show that events were dropped rather than silently missing them.
  //
  // The slot about to be overwritten holds `doomed` — the oldest event still in
  // the ring. A subscriber that has not consumed `doomed` yet is the one that
  // loses it; comparing against the slot's own seq (which is the same number)
  // keeps this correct even after a wrap of `head`.
  const uint32_t doomed = b->ring[b->head].seq;
  const uint8_t slot = b->head;
  if (doomed != 0) {
    for (int i = 0; i < EVENTBUS_MAX_SUBS; ++i) {
      const eventbus_sub_t* sub = &b->subs[i];
      if (!sub->used) continue;
      if ((sub->topics & (uint8_t)topic) == 0) continue;
      if (sub->next_seq <= doomed) ++b->dropped_ring;
    }
    ++b->evicted;
    // The doomed event was the OLDEST one still present (the ring is written in
    // order), so the new oldest is its successor. Leaving this at its initial
    // value is what made eventbus_can_resume() claim a client could be caught up
    // after the events it needed had already been overwritten.
    if (b->oldest_seq <= doomed) b->oldest_seq = doomed + 1;
  }

  const uint32_t seq = b->next_seq;

  eventbus_event_t* ev = &b->ring[slot];
  ev->seq = seq;
  ev->topic = (uint8_t)topic;
  ev->len = (uint8_t)len;
  ev->at_ms = now_ms;
  if (len > 0) memcpy(ev->payload, payload, len);
  ev->payload[ev->len] = '\0';

  b->head = (uint8_t)((slot + 1) % EVENTBUS_MAX_EVENTS);
  b->next_seq = seq + 1;
  if (b->oldest_seq == 0) b->oldest_seq = seq;
  ++b->published;

  bool anyone = false;
  for (int i = 0; i < EVENTBUS_MAX_SUBS; ++i) {
    if (b->subs[i].used && (b->subs[i].topics & (uint8_t)topic) != 0) {
      anyone = true;
      break;
    }
  }
  if (!anyone) ++b->dropped_no_sub;

  return seq;
}

uint8_t eventbus_subscribe(eventbus_t* b, uint8_t topics, uint32_t from_seq, eventbus_sink_fn sink,
                           void* sink_ctx) {
  if (b == NULL || sink == NULL) return 0;

  uint8_t id = 0;
  for (uint8_t i = 0; i < EVENTBUS_MAX_SUBS; ++i) {
    if (!b->subs[i].used) {
      id = (uint8_t)(i + 1);  // 1-based: 0 is the failure value
      break;
    }
  }
  if (id == 0) {
    ++b->sub_overflow;
    return 0;
  }

  eventbus_sub_t* sub = &b->subs[id - 1];
  sub->used = true;
  sub->topics = topics;
  sub->sink = sink;
  sub->sink_ctx = sink_ctx;
  sub->delivered = 0;
  sub->dropped = 0;

  // from_seq is the last sequence the caller has already seen. Clamp it into the
  // window: asking for something already evicted would make pump() start at a
  // sequence no slot holds and silently skip forward. The caller learns about the
  // gap through eventbus_can_resume() / backlog() before it gets here.
  if (from_seq == 0) {
    sub->next_seq = b->next_seq;  // "start from now"
  } else {
    sub->next_seq = from_seq + 1;
    if (sub->next_seq < b->oldest_seq && b->oldest_seq != 0) sub->next_seq = b->oldest_seq;
    if (sub->next_seq > b->next_seq) sub->next_seq = b->next_seq;
  }
  return id;
}

void eventbus_unsubscribe(eventbus_t* b, uint8_t sub_id) {
  if (b == NULL || sub_id == 0 || sub_id > EVENTBUS_MAX_SUBS) return;
  memset(&b->subs[sub_id - 1], 0, sizeof(b->subs[sub_id - 1]));
}

size_t eventbus_pump(eventbus_t* b, uint32_t now_ms) {
  if (b == NULL) return 0;
  size_t delivered = 0;

  for (int i = 0; i < EVENTBUS_MAX_SUBS; ++i) {
    eventbus_sub_t* sub = &b->subs[i];
    if (!sub->used) continue;

    while (sub->next_seq < b->next_seq) {
      const int slot = slot_of(b, sub->next_seq);
      if (slot < 0) {
        // The event was evicted while this subscriber was asleep. Skip to the
        // oldest one still present and count it as dropped: the SSE writer turns
        // that count into a `restart` marker so the page refetches state instead
        // of assuming it missed nothing.
        ++sub->dropped;
        ++sub->next_seq;
        continue;
      }
      const eventbus_event_t* ev = &b->ring[slot];
      const uint32_t next = sub->next_seq + 1;
      if ((sub->topics & ev->topic) != 0) {
        // Advance BEFORE calling the sink. A sink that writes to a half-closed
        // socket returns false and this subscriber pauses here; advancing first
        // means it can never be handed the same event twice on the retry.
        sub->next_seq = next;
        if (!sub->sink(sub->sink_ctx, ev)) {
          --sub->next_seq;  // ...but a refused event stays unread.
          break;
        }
        ++sub->delivered;
        ++delivered;
      } else {
        sub->next_seq = next;  // not interested, but it has been seen
      }
    }
  }
  (void)now_ms;
  return delivered;
}

uint32_t eventbus_backlog(const eventbus_t* b, uint8_t sub_id) {
  if (b == NULL || sub_id == 0 || sub_id > EVENTBUS_MAX_SUBS) return 0;
  const eventbus_sub_t* sub = &b->subs[sub_id - 1];
  if (!sub->used) return 0;
  if (sub->next_seq >= b->next_seq) return 0;
  return b->next_seq - sub->next_seq;
}

// True when every event after `from_seq` is still in the ring, i.e. a client that
// reconnects with that Last-Event-ID can be caught up without a restart marker.
bool eventbus_can_resume(const eventbus_t* b, uint32_t from_seq) {
  if (b == NULL) return false;
  if (from_seq == 0) return true;               // fresh client, nothing to miss
  if (b->oldest_seq == 0) return true;          // nothing published yet
  if (from_seq + 1 >= b->next_seq) return true; // already up to date
  return from_seq + 1 >= b->oldest_seq;
}

const char* eventbus_topic_name(eventbus_topic_t topic) {
  switch (topic) {
    case EVENT_TOPIC_LINK: return "link";
    case EVENT_TOPIC_NET: return "net";
    case EVENT_TOPIC_AI: return "ai";
    case EVENT_TOPIC_CHAT: return "chat";
    case EVENT_TOPIC_AGENT: return "agent";
    case EVENT_TOPIC_STORAGE: return "storage";
    case EVENT_TOPIC_OTA: return "ota";
    case EVENT_TOPIC_LOG: return "log";
    default: return "?";
  }
}

uint32_t eventbus_oldest_seq(const eventbus_t* b) { return b == NULL ? 0 : b->oldest_seq; }

uint32_t eventbus_last_seq(const eventbus_t* b) { return b == NULL ? 0 : (b->next_seq - 1); }
