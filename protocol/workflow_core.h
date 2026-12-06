#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// C++ callers link against these symbols too (the host test compiles both files
// with g++, where the mangling already matches and hides the problem; the
// firmware compiles the .c with gcc, so without this guard every call is an
// undefined reference at link time).
#ifdef __cplusplus
extern "C" {
#endif

// Workflows: a saved instruction plus a trigger, so the board can do something
// unattended instead of only answering when someone is looking at it.
//
// What this file is NOT: a generic task graph, a cron parser, a scripting
// language. Three triggers are enough to be useful and few enough to stay
// correct:
//   manual  - only runs when asked (the page's 跑一次 button)
//   every   - every N minutes (5..1440)
//   daily   - once a day at a local wall-clock minute (0..1439)
//
// The hard parts of a scheduler on a device whose clock is a lie for the first
// seconds after boot live here, in pure C, so they can be tested without a
// board:
//   * next_run is always an absolute epoch second, computed from the wall clock
//     at the moment of scheduling, never "minutes since some counter";
//   * the daily trigger has to survive an unsynced clock, so the caller passes
//     a timezone offset and the maths happens on shifted seconds - the core
//     never calls localtime();
//   * a failing workflow backs off instead of hammering the provider: 60 s,
//     120, 240, 480, 960, 1920, then 3600 s, and fail count is kept so the page
//     can say "连续失败了 3 次".
//
// Prompt text (up to 2 KB each) does NOT live in this struct: eight prompts
// would be 16 KB of static RAM to answer a question nobody has asked yet. The
// index stores prompt_bytes and the adapter keeps the text in flash.
//
// The answer a run produces is captured from the agent's SSE stream by
// wf_collect_answer() and the caller publishes it as a page, because a workflow
// whose only output is a log line is not worth scheduling.

#define WF_MAX 8
#define WF_NAME_MAX 16
#define WF_TITLE_MAX 32
#define WF_PROMPT_MAX (2 * 1024)
#define WF_WHY_MAX 96
#define WF_RUNS_MAX 8
#define WF_RUN_WHY_MAX 64
#define WF_EVERY_MIN_MIN 5
#define WF_EVERY_MIN_MAX 1440
#define WF_DAY_MIN_MAX 1439
#define WF_BACKOFF_BASE_S 60u  // 只给同步队列用；工作流失败不再退避（见 wf_mark_run）
#define WF_BACKOFF_MAX_S 3600u
#define WF_INDEX_MAX (4 * 1024)

typedef enum {
  WF_MANUAL = 0,
  WF_EVERY = 1,
  WF_DAILY = 2,
  WF_TRIGGER_COUNT
} wf_trigger_t;

typedef enum {
  WF_OK = 0,
  WF_ERR_FULL,
  WF_ERR_EXISTS,
  WF_ERR_NOT_FOUND,
  WF_ERR_INVALID,
  WF_ERR_STATE
} wf_status_t;

typedef struct {
  uint32_t at;      // end of the run, epoch seconds
  uint16_t elapsed_s;
  uint16_t bytes;   // answer size; 0 with ok=0 means "failed before an answer"
  uint8_t ok;
  char why[WF_RUN_WHY_MAX];
} wf_run_t;

typedef struct {
  bool used;
  char name[WF_NAME_MAX + 1];
  char title[WF_TITLE_MAX + 1];
  uint8_t trigger;  // wf_trigger_t
  bool enabled;
  uint16_t every_min;    // WF_EVERY
  uint16_t at_min;       // WF_DAILY: local minute of day
  uint16_t prompt_bytes; // the text itself is in flash, keyed by name
  uint8_t fails;
  uint8_t run_head;      // next slot to write
  uint8_t run_count;     // 0..WF_RUNS_MAX
  uint32_t next_run;     // 0 = never (manual)
  uint32_t last_run;
  wf_run_t runs[WF_RUNS_MAX];
} wf_item_t;

typedef struct {
  wf_item_t items[WF_MAX];
} wf_state_t;

void wf_init(wf_state_t* s);

const char* wf_status_name(wf_status_t st);
const char* wf_status_text(wf_status_t st);
const char* wf_trigger_name(wf_trigger_t t);
wf_trigger_t wf_trigger_from(const char* text, size_t len);  // unknown -> WF_TRIGGER_COUNT

// [a-z0-9] then [a-z0-9_-], 1..WF_NAME_MAX. Names are page names too
// (wf-<name>), so the rule is the stricter of the two.
bool wf_name_ok(const char* name, size_t len);

wf_item_t* wf_find(wf_state_t* s, const char* name);
const wf_item_t* wf_find_const(const wf_state_t* s, const char* name);

// now/tz decide the first next_run; tz is seconds east of UTC (CST-8 = 28800).
wf_status_t wf_create(wf_state_t* s, const char* name, const char* title, wf_trigger_t t,
                      uint16_t every_min, uint16_t at_min, uint32_t now, int32_t tz);
wf_status_t wf_set_trigger(wf_item_t* it, wf_trigger_t t, uint16_t every_min, uint16_t at_min,
                           uint32_t now, int32_t tz);
void wf_set_enabled(wf_item_t* it, bool on, uint32_t now, int32_t tz);
wf_status_t wf_remove(wf_state_t* s, const char* name);

// The one place that answers "when next". Manual returns 0.
uint32_t wf_next_after(const wf_item_t* it, uint32_t now, int32_t tz);

// Indices into state->items, earliest first, only those due at `now`.
size_t wf_due(const wf_state_t* s, uint32_t now, uint8_t* out, size_t cap);

// Records the run, advances next_run, and applies the backoff on failure.
void wf_mark_run(wf_item_t* it, uint32_t started, uint32_t ended, bool ok, uint16_t bytes,
                 const char* why, int32_t tz);

// Pulls the answer text out of the agent's SSE stream: concatenates every
// {"t":"text","d":"..."} payload, records the first {"t":"err"} reason, and
// stops at cap. Returns bytes written (never more than cap).
size_t wf_collect_answer(const char* sse, size_t len, char* out, size_t cap, char* err,
                         size_t err_cap);

// Text form persisted to flash: "W1|<workflows>|<runs>\n" then W/R lines. The
// title and the run reason are the last fields on their lines so a | inside
// them cannot shift anything else.
size_t wf_serialize(const wf_state_t* s, char* out, size_t cap);
wf_status_t wf_parse(wf_state_t* s, const char* text, size_t len, char* why, size_t why_cap);

#ifdef __cplusplus
}  // extern "C"
#endif
