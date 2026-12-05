#include "sched_core.h"

#include <string.h>

// Pure C: this file is compiled by the xtensa C compiler, the riscv C compiler
// and the host g++ for the unit test, so it uses NULL and no C++-only syntax.

// ---------------------------------------------------------------------------
// helpers

static bool id_equal(const char* a, const char* b) {
  if (a == NULL || b == NULL) return false;
  return strncmp(a, b, SCHED_ID_MAX) == 0;
}

static void id_copy(char* dst, const char* src) {
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0;
  for (; i + 1 < SCHED_ID_MAX && src[i] != '\0'; ++i) dst[i] = src[i];
  dst[i] = '\0';
}

// Wrap-safe "has now reached deadline": works across the 49-day millis() wrap.
static bool reached(uint32_t now, uint32_t deadline) {
  return (int32_t)(now - deadline) >= 0;
}

static void set_state(sched_ticket_t* t, sched_state_t state) {
  t->state = (uint8_t)state;
}

// ---------------------------------------------------------------------------
// backoff table

static sched_backoff_t* backoff_find(sched_t* s, const char* id) {
  if (id == NULL || id[0] == '\0') return NULL;
  for (int i = 0; i < SCHED_MAX_BACKOFF; ++i) {
    if (s->backoff[i].used && id_equal(s->backoff[i].id, id)) return &s->backoff[i];
  }
  return NULL;
}

static sched_backoff_t* backoff_slot(sched_t* s, const char* id) {
  sched_backoff_t* found = backoff_find(s, id);
  if (found != NULL) return found;
  // Prefer a free slot; otherwise recycle the one that expires soonest, which is
  // the entry a caller is least likely to still be waiting on.
  sched_backoff_t* oldest = NULL;
  for (int i = 0; i < SCHED_MAX_BACKOFF; ++i) {
    if (!s->backoff[i].used) {
      oldest = &s->backoff[i];
      break;
    }
    if (oldest == NULL || (int32_t)(s->backoff[i].retry_at_ms - oldest->retry_at_ms) < 0) {
      oldest = &s->backoff[i];
    }
  }
  oldest->used = true;
  oldest->retry_at_ms = 0;
  oldest->retries = 0;
  id_copy(oldest->id, id);
  return oldest;
}

bool sched_in_backoff(const sched_t* s, const char* id, uint32_t now_ms) {
  if (id == NULL || id[0] == '\0') return false;
  for (int i = 0; i < SCHED_MAX_BACKOFF; ++i) {
    const sched_backoff_t* b = &s->backoff[i];
    if (!b->used || !id_equal(b->id, id)) continue;
    if (b->retry_at_ms == 0) return false;
    return !reached(now_ms, b->retry_at_ms);
  }
  return false;
}

// ---------------------------------------------------------------------------
// ticket bookkeeping

void sched_init(sched_t* s, sched_admit_fn admit, void* admit_ctx, size_t admit_bytes) {
  if (s == NULL) return;
  memset(s, 0, sizeof(*s));
  s->admit = admit;
  s->admit_ctx = admit_ctx;
  s->admit_bytes = admit_bytes;
  s->next_ticket = 1;  // ticket 0 means "none"
}

static sched_ticket_t* ticket_find(sched_t* s, uint16_t ticket) {
  if (ticket == 0) return NULL;
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    if (s->tickets[i].ticket == ticket && s->tickets[i].state != SCHED_UNUSED) {
      return &s->tickets[i];
    }
  }
  return NULL;
}

// Same id already queued or running? Returns its ticket so a browser that retries
// a request lands back on its own place in line instead of taking a second one.
static uint16_t ticket_find_id(sched_t* s, const char* id) {
  if (id == NULL || id[0] == '\0') return 0;
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    sched_ticket_t* t = &s->tickets[i];
    if (t->state != SCHED_WAITING && t->state != SCHED_RUNNING) continue;
    if (id_equal(t->id, id)) return t->ticket;
  }
  return 0;
}

static uint8_t count_state(const sched_t* s, sched_state_t state) {
  uint8_t n = 0;
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    if (s->tickets[i].state == (uint8_t)state) ++n;
  }
  return n;
}

static bool admit_now(sched_t* s) {
  if (s->admit == NULL) return true;
  return s->admit(s->admit_ctx, s->admit_bytes);
}

// Gives each waiting ticket, oldest first, one chance to be admitted. Oldest first
// matters: a queue whose head can never be admitted (its id is in backoff) must
// not block the ones behind it, so the loop skips rather than stops.
static void promote(sched_t* s, uint32_t now_ms) {
  for (;;) {
    if (count_state(s, SCHED_RUNNING) >= SCHED_MAX_TASKS) return;

    sched_ticket_t* best = NULL;
    for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
      sched_ticket_t* t = &s->tickets[i];
      if (t->state != SCHED_WAITING) continue;
      if (best == NULL || (int32_t)(t->queued_ms - best->queued_ms) < 0) best = t;
    }
    if (best == NULL) return;
    if (!admit_now(s)) return;

    set_state(best, SCHED_RUNNING);
    best->started_ms = now_ms;
    if (best->budget_ms == 0) best->budget_ms = SCHED_DEFAULT_BUDGET_MS;
    ++s->admitted_total;
    const uint8_t running = count_state(s, SCHED_RUNNING);
    if (running > s->peak_running) s->peak_running = running;
  }
}

sched_take_t sched_take(sched_t* s, const char* id, uint32_t now_ms, uint16_t* out_ticket) {
  if (out_ticket != NULL) *out_ticket = 0;
  if (s == NULL) return SCHED_TAKE_INVALID;

  // Idempotent by id: a repeated request joins its own existing ticket.
  const uint16_t existing = ticket_find_id(s, id);
  if (existing != 0) {
    if (out_ticket != NULL) *out_ticket = existing;
    return sched_running(s, existing) ? SCHED_TAKE_OK : SCHED_TAKE_WAITING;
  }

  // A session that just timed out may not immediately queue again: without this
  // the same hung provider is re-dialed the instant a slot frees up, which turns
  // one bad upstream into a device that never stops handshaking.
  if (sched_in_backoff(s, id, now_ms)) return SCHED_TAKE_BACKOFF;

  sched_ticket_t* slot = NULL;
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    if (s->tickets[i].state == SCHED_UNUSED) {
      slot = &s->tickets[i];
      break;
    }
  }
  if (slot == NULL) {
    ++s->rejected_full;
    return SCHED_TAKE_FULL;
  }

  // A ticket number that just went DONE must not be reissued while its owner is
  // still reading the verdict, so the counter is monotonic; 16 bits of it wrap
  // after 65535 admissions, which is longer than a board stays up in practice.
  // The counter is advanced to a nonzero value BEFORE truncation: masking a
  // 65536th admission to 16 bits would hand out ticket 0, which means "no ticket"
  // and made every later lookup fail.
  uint32_t raw = s->next_ticket++;
  if ((uint16_t)raw == 0) raw = s->next_ticket++;
  const uint16_t ticket = (uint16_t)raw;
  slot->ticket = ticket;
  slot->reason = SCHED_REASON_NONE;
  id_copy(slot->id, id);
  slot->queued_ms = now_ms;
  slot->started_ms = 0;
  slot->budget_ms = SCHED_DEFAULT_BUDGET_MS;
  set_state(slot, SCHED_WAITING);

  if (out_ticket != NULL) *out_ticket = ticket;

  // Try to promote immediately: with an idle board this returns RUNNING on the
  // spot, so the caller never even has to send a queue frame.
  promote(s, now_ms);

  if (slot->state == SCHED_RUNNING) return SCHED_TAKE_OK;
  return SCHED_TAKE_WAITING;
}

void sched_tick(sched_t* s, uint32_t now_ms) {
  if (s == NULL) return;

  // Reap tickets that went DONE on a PREVIOUS tick, before anything can go DONE
  // on this one. Doing it after the expiry loop instead would recycle a ticket
  // in the same call that ended its run, and the owner — which only learns about
  // the timeout by calling this function — would read UNUSED and never find out
  // why it lost its slot. One tick of life is the whole contract.
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    sched_ticket_t* t = &s->tickets[i];
    if (t->state != SCHED_DONE) continue;
    t->state = SCHED_UNUSED;
    t->ticket = 0;
    t->id[0] = '\0';
  }

  // Expire runs that blew their budget. This is the only place a run is ended
  // without its owner: the owner may be blocked on a read from the provider, and
  // a slot that is never returned turns the queue into a dead end.
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    sched_ticket_t* t = &s->tickets[i];
    if (t->state != SCHED_RUNNING) continue;
    if (t->budget_ms == 0) continue;
    if (!reached(now_ms, t->started_ms + t->budget_ms)) continue;
    t->reason = SCHED_REASON_TIMEOUT;
    set_state(t, SCHED_DONE);
    ++s->timed_out_total;
    ++s->rejected_timeout;
    // A shot at the retry delay, so a provider that hangs once does not get
    // hammered by the same session the moment the slot frees up.
    if (t->id[0] != '\0') {
      sched_backoff_t* b = backoff_slot(s, t->id);
      if (b != NULL) {
        ++b->retries;
        uint32_t delay = SCHED_RETRY_BASE_MS;
        for (uint32_t k = 1; k < b->retries && delay < SCHED_RETRY_MAX_MS; ++k) delay *= 2;
        if (delay > SCHED_RETRY_MAX_MS) delay = SCHED_RETRY_MAX_MS;
        b->retry_at_ms = now_ms + delay;
      }
    }
  }

  promote(s, now_ms);
}

void sched_release(sched_t* s, uint16_t ticket, sched_reason_t reason, uint32_t now_ms) {
  if (s == NULL) return;
  sched_ticket_t* t = ticket_find(s, ticket);
  if (t == NULL) return;  // already released, expired, or never ours

  if (t->state == SCHED_WAITING) {
    // Leaving the line voluntarily costs nothing and must not arm a retry delay.
    t->reason = reason;
    set_state(t, SCHED_DONE);
    return;
  }
  if (t->state != SCHED_RUNNING) return;

  t->reason = reason;
  set_state(t, SCHED_DONE);
  if (reason == SCHED_REASON_DONE) ++s->completed_total;
  promote(s, now_ms);
}

sched_state_t sched_state(const sched_t* s, uint16_t ticket) {
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    if (s->tickets[i].ticket == ticket && s->tickets[i].state != SCHED_UNUSED) {
      return (sched_state_t)s->tickets[i].state;
    }
  }
  return SCHED_UNUSED;
}

sched_reason_t sched_reason(const sched_t* s, uint16_t ticket) {
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    if (s->tickets[i].ticket == ticket && s->tickets[i].state != SCHED_UNUSED) {
      return (sched_reason_t)s->tickets[i].reason;
    }
  }
  return SCHED_REASON_NONE;
}

bool sched_running(const sched_t* s, uint16_t ticket) {
  return sched_state(s, ticket) == SCHED_RUNNING;
}

// 1-based, 0 when running (or unknown). Counts the waiting tickets that are
// older, not the array order, so the number the browser shows only goes down.
uint8_t sched_position(const sched_t* s, uint16_t ticket) {
  const sched_ticket_t* mine = NULL;
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    if (s->tickets[i].ticket == ticket && s->tickets[i].state == SCHED_WAITING) {
      mine = &s->tickets[i];
      break;
    }
  }
  if (mine == NULL) return 0;
  uint8_t ahead = 0;
  for (int i = 0; i < SCHED_MAX_TICKETS; ++i) {
    const sched_ticket_t* t = &s->tickets[i];
    if (t->state != SCHED_WAITING) continue;
    if ((int32_t)(t->queued_ms - mine->queued_ms) < 0) ++ahead;
    else if (t->queued_ms == mine->queued_ms && t->ticket < mine->ticket) ++ahead;
  }
  return (uint8_t)(ahead + 1);
}

uint8_t sched_waiting(const sched_t* s) { return count_state(s, SCHED_WAITING); }

uint8_t sched_running_count(const sched_t* s) { return count_state(s, SCHED_RUNNING); }
