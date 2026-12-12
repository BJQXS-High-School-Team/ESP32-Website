#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Phase 3.5 policy layer: what to do when the conversation does not fit.
//
// The failure this exists to prevent is not "the request was too big" - that is
// a clear error. It is the provider refusing with a context-length 400 after
// the board has already spent a slot, a TLS handshake and a token budget on it.
// So the decision is taken BEFORE the request is built, from sizes only, and it
// is allowed to lose detail: an answer from a shortened context beats no answer.
//
// Three rules, in order, and the order is the design:
//
//  1. TOOL RESULTS ARE THE FIRST THING TO GO. They are the biggest and least
//     valuable payload in the buffer - a fetched page can be 40 KB and the model
//     needs the one paragraph it asked about, plus the knowledge that the rest
//     existed. They are clipped to head + tail around a marker that states how
//     many bytes were dropped, so the model can quote, or ask again for a
//     narrower fetch, instead of silently believing the page ended.
//
//  2. OLD TURNS ARE DROPPED BEFORE RECENT ONES. A conversation that keeps its
//     last few exchanges still answers "那它呢"; one that keeps the first few
//     does not.
//
//  3. THE SYSTEM PROMPT IS NEVER TOUCHED. It is the only message whose loss
//     changes what the model IS rather than what it remembers.
//
// Everything here is pure: no Arduino, no allocation, no logging.

#ifdef __cplusplus
extern "C" {
#endif

#define CONTEXT_MAX_MESSAGES 48
#define CONTEXT_HEADER_BYTES 24   // role framing: {"role":"assistant","content":""},
#define CONTEXT_MARKER_ROOM 96    // the clipping marker itself must fit
#define CONTEXT_MIN_KEEP 2        // below two exchanges there is nothing to answer with

typedef enum {
  CONTEXT_KIND_SYSTEM = 0,
  CONTEXT_KIND_USER = 1,
  CONTEXT_KIND_ASSISTANT = 2,
  CONTEXT_KIND_TOOL = 3,
} context_kind_t;

typedef struct {
  uint8_t used;
  uint8_t kind;
  uint8_t pinned;   // system prompt, or the newest user turn: never dropped
  uint16_t bytes;   // body size as it currently sits in the buffer
} context_msg_t;

typedef struct {
  uint32_t budget;      // bytes the provider will accept for "messages"
  uint32_t hard_cap;    // bytes this board is willing to spend on it
  uint16_t keep_recent; // exchanges to keep verbatim when compressing
} context_limits_t;

typedef struct {
  uint32_t before;       // bytes the caller offered
  uint32_t after;        // bytes left after the plan is applied
  uint16_t drop_count;   // messages to remove entirely
  uint16_t clip_count;   // tool results to clip
  uint16_t keep_from;    // index of the oldest message kept verbatim
  uint8_t compressed;    // 1 when the plan changes anything
  uint8_t overflow;      // 1 when even the compressed set does not fit
  char note[CONTEXT_MARKER_ROOM];
} context_plan_t;

// Sizes the plan is computed from. `bytes` is the current body length including
// nothing but the text; CONTEXT_HEADER_BYTES is added per message here so the
// caller and the test agree on what "fits" means.
uint32_t context_total(const context_msg_t* msgs, size_t count);

// Decides what to drop and what to clip. `out` is always fully written, and a
// plan that changes nothing is still a valid plan (`compressed == 0`).
void context_plan(const context_limits_t* limits, const context_msg_t* msgs, size_t count,
                  context_plan_t* out);

// Newest-first body sizes. Leave room for older turns before spending the
// remaining budget on recent messages. Returns the number of retained turns.
size_t context_history(const size_t* lengths, size_t count, size_t budget, size_t* slots);

// Clips one tool result to head + tail with a marker naming the dropped size.
// Returns the new length; `out` is always NUL-terminated. When `body` already
// fits, it is copied unchanged (the caller can use the return value to decide
// whether it has to replace the buffer at all).
size_t context_clip(const char* body, size_t len, size_t keep, char* out, size_t cap);

// Length of the longest prefix of `body` that ends on a UTF-8 boundary, so a
// clip never leaves half a Chinese character behind (U+FFFD in a prompt costs
// tokens and reads like corruption).
size_t context_utf8_prefix(const char* body, size_t len);

// The marker text for a clipped tool result, for the callers that build their
// own framing: "…[省略 12345 字节]" style.
size_t context_marker(size_t dropped_bytes, char* out, size_t cap);

#ifdef __cplusplus
}
#endif
