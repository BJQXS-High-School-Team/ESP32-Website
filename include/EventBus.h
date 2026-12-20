#pragma once

#include "NativeText.h"

#include "eventbus_core.h"

// Arduino/FreeRTOS wrapper around protocol/eventbus_core.h.
//
// The core is a plain data structure with no locking, because a PC test does not
// need any. On the board several tasks publish (the HTTP server, the AI run task,
// the link poller on taskNet) and each SSE stream is drained by whichever task
// owns that socket, so the bus needs exactly one mutex and nothing else.
//
// Two rules the core documents and this adapter enforces:
//
//   - publish() may not be called from an ISR. Every publish takes a mutex.
//   - a sink callback runs with the mutex HELD, so it must not publish and must
//     not block. The SSE writer's sink copies bytes into a small stack buffer and
//     returns; the actual socket write happens outside.
//
// Wake-up, not polling: a publisher calls notify() (implicitly, on publish) which
// gives the SSE task a semaphore. An SSE stream therefore blocks in
// waitForWork() and writes the moment something happens, instead of waking on a
// timer to discover that nothing did.
namespace EventBus {

// Creates the mutex. Safe to call twice. Called from setup().
bool begin();

// Copies `payload` into the replay ring. `payload` is a JSON object body (the
// caller writes the braces); it is truncated rather than rejected when it does
// not fit, because losing an event's detail is better than losing the event.
// Returns the sequence number, or 0 when the bus is not up.
uint32_t publish(eventbus_topic_t topic, const char* payload, size_t len);

// Convenience for the common case of a temporary String.
uint32_t publish(eventbus_topic_t topic, const String& payload);

// Subscribes the CALLING TASK. `from_seq` is the Last-Event-ID the browser sent,
// or 0 for a fresh stream. Returns a subscription id, or 0 when the table is
// full (six streams is the cap; the seventh browser is told to retry).
uint8_t subscribe(uint8_t topics, uint32_t from_seq, eventbus_sink_fn sink, void* ctx);

// Unsubscribes AND releases the task slot. Must be called when the stream ends,
// on every path, or the table fills up with dead streams.
void unsubscribe(uint8_t sub_id);

// Drains every subscriber. Called by the SSE task after waitForWork(), and also
// from the status path so counters stay current without another task.
size_t pump();

// Blocks until something is published or `timeout_ms` elapses. Returns false on
// timeout, which the SSE writer uses to emit a keep-alive comment so a proxy or
// a phone that slept does not decide the connection is dead.
bool waitForWork(uint32_t timeout_ms);

// Events still owed to one subscriber. A stream that pumped nothing but still
// has a backlog means its sink refused, and it must retry rather than sleep.
uint32_t backlogFor(uint8_t sub_id);

// A "restart" is needed when the browser's Last-Event-ID has already been
// evicted: the page must refetch its state instead of assuming it missed nothing.
bool canResume(uint32_t from_seq);

uint32_t oldestSeq();
uint32_t lastSeq();

// Counters for /api/status and the monitor page.
struct Stats {
  uint32_t published;
  uint32_t dropped_no_sub;
  uint32_t dropped_ring;
  uint32_t evicted;
  uint32_t sub_overflow;
  uint8_t subscribers;
  uint32_t delivered;
  uint8_t dropped_by_subscriber;
};
void stats(Stats* out);

}  // namespace EventBus
