// Reads the token counts a provider puts in its stream.
//
// Why this exists: until now every token number on this board was guessed from
// characters (÷3), because no provider here promised a usage block. The official
// DeepSeek endpoint does send one when the request asks for it — and a guess is
// not a bill. This is the parser, kept away from the network code so it can be
// tested against the exact chunks the endpoint emits.
#ifndef USAGE_CORE_H
#define USAGE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The implementation is C (it is compiled as C by the ESP toolchain and as C++ by
// the host test harness), so a C++ caller needs the name left unmangled.
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint32_t prompt;
  uint32_t completion;
  uint32_t total;
  // prompt_cache_hit_tokens: the part of the prompt billed at a tenth. Zero is a
  // real answer here (nothing was cached), which is why `seen` is separate.
  uint32_t cached;
  bool seen;  // the payload carried a usage object with numbers in it
} usage_tokens_t;

// Scans one `data:` payload, the whole JSON object as the endpoint sends it.
//
// Returns true when a usage object with at least one count was found, and fills
// `out` (a zeroed struct when it returns false). The keys are matched with their
// quotes on, so `"prompt_tokens"` cannot be confused with
// `"prompt_cache_hit_tokens"`. Only the region after `"usage"` is searched: a
// model name or an echoed prompt containing the word must not be read as a count.
bool usage_scan(const char* text, size_t len, usage_tokens_t* out);

#ifdef __cplusplus
}  // extern "C"
#endif

#endif  // USAGE_CORE_H
