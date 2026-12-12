// Skills, the part that has to be decided before a request is built.
//
// A "skill" here is a short standing instruction — how to write a page, how to
// answer a study question, which tool to reach for when the board is not
// reachable. They are compiled in (GOAL.md §12: static plugins, runtime
// config), so there is no loader and no filesystem format to get wrong.
//
// The system prompt lists every enabled skill. The keyword planner marks
// recommendations, and skill_load retrieves individual bodies on demand.
//
// Everything here is pure: no Arduino, no logging, no allocation, no clock. The
// caller owns the catalog and the strings; this file only decides which entries
// match, in what order, and whether they fit.
#ifndef SKILLS_CORE_H
#define SKILLS_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "harness_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Eight is where the bitmask (one bit per skill) stays a single byte and the
// index block stays under a kilobyte. More skills than this and the index stops
// being cheaper than the bodies it replaces.
#define SKILLS_MAX 8
#define SKILL_ID_MAX 20
#define SKILL_NAME_MAX 20
#define SKILL_SUMMARY_MAX 48
// Upper bound for the injected index. Matched-skill lines are dropped from the
// bottom of the ranking until the block fits, so a chatty catalog degrades to
// fewer suggestions rather than a longer prompt.
#define SKILLS_BLOCK_MAX 512
// How many skills one question may pull in. Three is already a lot of
// instructions to hold at once; beyond that the model follows whichever line it
// read last.
#define SKILLS_PICK_MAX 3

// One catalog entry. `keywords` is a NULL-terminated array (UTF-8, matched
// case-insensitively for ASCII and byte-wise for CJK); `tools` is the
// harness_core tool mask the skill relies on, so a skill whose tools the account
// may not use can be reported instead of silently failing later.
typedef struct {
  const char* id;
  const char* name;
  const char* summary;
  const char* const* keywords;
  harness_mask_t tools;
  uint8_t priority;
} skill_def_t;

// Which skills the operator left enabled. One bit per catalog index, so eight
// skills fit in a byte and the setting is a single integer in NVS.
typedef struct {
  uint8_t enabled;
} skill_state_t;

typedef struct {
  uint8_t picked[SKILLS_PICK_MAX];
  uint8_t count;
  harness_mask_t tools;      // union of the picked skills' tool masks
  uint16_t bytes;      // length of the index block skills_block() will emit
  uint8_t skipped_disabled;
  uint8_t overflow;    // matched but left out (limit or budget)
} skill_plan_t;

void skills_state_init(skill_state_t* state);
bool skills_set_enabled(skill_state_t* state, uint8_t index, bool on);
bool skills_is_enabled(const skill_state_t* state, uint8_t index);
uint8_t skills_enabled_mask(const skill_state_t* state);
void skills_state_from_mask(skill_state_t* state, uint8_t mask);

// Exact byte comparison for administrative operations. Returns -1 when
// the id is unknown or not exactly `len` bytes long (a prefix must not address a
// skill: "page" and "page-publish" would otherwise be the same request).
int skills_find(const skill_def_t* defs, size_t count, const char* id, size_t len);

// Read-only tool lookup. Never used to edit, reset or enable a skill.
int skills_load_index(const skill_def_t* defs, size_t count, const char* input, size_t len);

// Keyword hits, summed. Exposed because the ranking is the whole behaviour and
// it is easier to explain a wrong pick with a number than with a paragraph.
int skills_score(const skill_def_t* defs, size_t count, uint8_t index,
                 const char* question, size_t qlen);

// Chooses at most SKILLS_PICK_MAX enabled skills whose keywords appear in the
// question, ordered by score (then priority, then catalog order), then trims
// until the emitted block fits SKILLS_BLOCK_MAX. Never picks a disabled skill
// and never reports a skill it did not also account for in `bytes`.
void skills_plan(const skill_def_t* defs, size_t count, const skill_state_t* state,
                 const char* question, size_t qlen, skill_plan_t* out);

// All enabled entries, including those without a keyword hit. Never truncate an entry.
#define SKILLS_INDEX_MAX 1024
size_t skills_index(const skill_def_t* defs, size_t count, const skill_state_t* state,
                    const skill_plan_t* plan, char* out, size_t cap);

// Writes just the matched entries. Returns the length written
// (0 when nothing matched, which the caller should treat as "add nothing at
// all", not as an empty heading). Always NUL-terminates when cap > 0.
size_t skills_block(const skill_def_t* defs, size_t count, const skill_plan_t* plan,
                    char* out, size_t cap);

// Name for a catalog index, or "?" out of range — for the page and the log, so
// an index that survives a restart is still readable.
const char* skills_name(const skill_def_t* defs, size_t count, uint8_t index);
const char* skills_id(const skill_def_t* defs, size_t count, uint8_t index);

#ifdef __cplusplus
}
#endif

#endif  // SKILLS_CORE_H
