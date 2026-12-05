#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Without this block a C++ caller (src/AiClient.cpp) gets name-mangled
// references to functions the C compiler emitted with plain C names, and the
// link fails with "undefined reference to sched_init(sched_t*, bool (*)(void*,
// unsigned int), void*, unsigned int)". Keep it wrapped around the whole file.
#ifdef __cplusplus
extern "C" {
#endif

// Task admission for AI/agent runs, with no dependency on Arduino or FreeRTOS so
// the policy can be tested on a PC with a fake clock.
//
// THE PROBLEM THIS SOLVES
// The old model was a single counter (`AI_MAX_RUNS`) plus a spin loop that
// re-checked it every 250 ms. Three things were wrong with that:
//
//   1. There was no queue, only a wait loop. A visitor could stand in line for
//      three minutes and never learn their position, and two waiters woke up
//      together and raced for the same free slot.
//   2. Admission ignored memory. `ESP.getMaxAllocHeap()` was checked, but every
//      waiter held a 12 KB task stack at the same time, so the waiters
//      themselves kept the door shut (see the note on AI_RUN_MIN_HEAP).
//   3. Nothing bounded a run once admitted: no wall-clock cap, no retry backoff.
//
// The scheduler here is a fixed-size table (no allocation, no task creation):
// callers take a TICKET by id, and the ticket moves WAITING -> RUNNING only when
// both a free slot AND a memory floor exist. Fairness is FIFO by ticket age, so
// a long queue cannot starve its head.
//
// Every task that might run calls sched_task_tick() once per loop; that is where
// waiting tickets are promoted, timed-out runs are reclaimed, and retry delays
// expire. There is no scheduler thread on purpose: on this board a dedicated
// task would cost 4 KB of stack to do work that costs a few microseconds.

#define SCHED_MAX_TASKS 6      // concurrent slots (each one owns a TLS client)
#define SCHED_MAX_TICKETS 8    // waiting + running; one per connected browser
#define SCHED_ID_MAX 40        // session id copied into the ticket
#define SCHED_DEFAULT_BUDGET_MS 90000u   // hard cap for one admitted run
#define SCHED_RETRY_BASE_MS 2000u
#define SCHED_RETRY_MAX_MS 60000u

typedef enum {
  SCHED_UNUSED = 0,
  SCHED_WAITING,   // in line, holds no memory beyond its own struct
  SCHED_RUNNING,   // admitted, owns a slot
  SCHED_DONE,      // finished; left for one tick so the caller can read the verdict
} sched_state_t;

typedef enum {
  SCHED_TAKE_OK = 0,       // admitted immediately
  SCHED_TAKE_WAITING,      // parked in line; poll
  SCHED_TAKE_FULL,         // no free ticket at all (too many browsers)
  SCHED_TAKE_BACKOFF,      // this id is still serving its retry delay
  SCHED_TAKE_INVALID,      // bad arguments
} sched_take_t;

typedef enum {
  SCHED_REASON_NONE = 0,
  SCHED_REASON_DONE,       // released by the owner
  SCHED_REASON_TIMEOUT,    // exceeded its budget
  SCHED_REASON_CANCELLED,  // released with the cancel flag
} sched_reason_t;

// Asked before a waiter may be promoted. Returning false means "not now, keep
// waiting" — the real board answers with its largest free block, because a TLS
// handshake needs one contiguous allocation, not free bytes in aggregate.
typedef bool (*sched_admit_fn)(void* ctx, size_t want_bytes);

typedef struct {
  uint8_t state;           // sched_state_t
  uint8_t reason;          // sched_reason_t, valid once state is DONE
  uint16_t ticket;         // monotonic handle, 0 is never issued
  char id[SCHED_ID_MAX];   // caller's session id (may be empty)
  uint32_t queued_ms;      // when it started waiting
  uint32_t started_ms;     // when it was admitted
  uint32_t budget_ms;      // wall-clock cap for this ticket
} sched_ticket_t;

// Retry delay is keyed by id and must outlive the ticket, because the ticket is
// recycled as soon as its owner reads the verdict — the browser that timed out
// is the one that comes back, minutes later, wanting the same id.
typedef struct {
  bool used;
  char id[SCHED_ID_MAX];
  uint32_t retry_at_ms;
  uint32_t retries;
} sched_backoff_t;

#define SCHED_MAX_BACKOFF 8

typedef struct {
  sched_ticket_t tickets[SCHED_MAX_TICKETS];
  sched_backoff_t backoff[SCHED_MAX_BACKOFF];
  sched_admit_fn admit;
  void* admit_ctx;
  size_t admit_bytes;      // what a waiter asks the admit hook for
  uint32_t next_ticket;
  uint32_t rejected_full;
  uint32_t rejected_timeout;
  uint32_t admitted_total;
  uint32_t completed_total;
  uint32_t timed_out_total;
  uint32_t peak_running;
} sched_t;

void sched_init(sched_t* s, sched_admit_fn admit, void* admit_ctx, size_t admit_bytes);

// Queues a run. `id` may be empty (an anonymous /ai call) or a session id; an
// id already waiting or running is NOT duplicated — the existing ticket is
// returned, so a browser that retries a request cannot jump its own queue.
// `queued_ok` tells the caller whether it was admitted on the spot.
sched_take_t sched_take(sched_t* s, const char* id, uint32_t now_ms, uint16_t* out_ticket);

// Promotes waiters that can now be admitted, expires runs past their budget, and
// drops DONE tickets. Call once per loop from any task that owns tickets; it is
// cheap and idempotent.
void sched_tick(sched_t* s, uint32_t now_ms);

// Releases a ticket. Safe to call twice. `reason` is reported to whoever polls
// the ticket, and a timeout/failure arms the retry delay for that id.
void sched_release(sched_t* s, uint16_t ticket, sched_reason_t reason, uint32_t now_ms);

sched_state_t sched_state(const sched_t* s, uint16_t ticket);
sched_reason_t sched_reason(const sched_t* s, uint16_t ticket);
bool sched_running(const sched_t* s, uint16_t ticket);

// Position in line, 1-based; 0 when running or unknown. Used for the queue frame.
uint8_t sched_position(const sched_t* s, uint16_t ticket);
uint8_t sched_waiting(const sched_t* s);
uint8_t sched_running_count(const sched_t* s);

// True when this id must wait out its retry delay before queuing again.
bool sched_in_backoff(const sched_t* s, const char* id, uint32_t now_ms);

#ifdef __cplusplus
}  // extern "C"
#endif
