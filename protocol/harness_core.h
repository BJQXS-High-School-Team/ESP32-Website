#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Phase 3.4 policy layer: which tools a run may call, and the one line of state
// that has to survive a reboot.
//
// Two jobs, both of which have to be reason-able from outside the firmware:
//
//  1. TOOL PERMISSIONS. Until now every run got the whole catalog, so a chat
//     turn on the /ai page and a full agent run on /agent could both delete a
//     published page or wipe the capture log. The permission is expressed as a
//     16-bit mask over a fixed tool table so it can be stored in a checkpoint,
//     compared in a test, and shown in /api/status without a second encoding.
//
//     The default is by ROLE, not by page, because the page is the attacker's
//     choice: a user cannot gain a tool by calling /api/agent directly instead
//     of /ai. Destructive tools (page_write is not one - it is how the product
//     is meant to work - but page_remove, page_upload and log_clear are) are
//     admin-only.
//
//  2. CHECKPOINTS. The agent transcript lives in PSRAM and dies with the power.
//     What is worth keeping is the shape of the run: which session, which step,
//     what was asked, which tool was running when the lights went out. That is
//     small enough for one LittleFS value and honest about what it cannot do -
//     it does not resurrect a transcript, it tells the next boot what happened.
//
// Everything here is pure: no Arduino, no logging, no filesystem, so the host
// tests can drive every branch.

#ifdef __cplusplus
extern "C" {
#endif

#define HARNESS_TOOL_COUNT 36
// The table filled a uint32 on 2026-12-09: 31 tools used the 31 low bits and the
// top bit stayed reserved, so the 32nd tool would have shifted its bit out of the
// type and come back as "allowed for everybody". The mask is a uint64 now (see
// harness_mask_t below) and the ceiling moved with it. A stored mask stays
// compatible in the useful direction: the low 31 bits mean exactly what they did.
#if HARNESS_TOOL_COUNT > 63
#error "harness_mask_t is one uint64_t and the top bit is reserved: widen the mask"
#endif
#define HARNESS_ID_LEN 13
#define HARNESS_PROMPT_MAX 160
#define HARNESS_TOOL_NAME_MAX 24
#define HARNESS_REASON_MAX 64

// Tool table, in the order the catalog declares it. The bit index IS the enum
// value, so a mask is portable across firmware versions as long as this order
// does not change - and if it does, a stored checkpoint names its tool in text
// as well, so an old checkpoint still reads.
typedef enum {
  HARNESS_TOOL_DEVICE_STATUS = 0,
  HARNESS_TOOL_CAPTURE_RECENT = 1,
  HARNESS_TOOL_AGENT_NOTE = 2,
  HARNESS_TOOL_PAGE_WRITE = 3,
  HARNESS_TOOL_PAGE_LIST = 4,
  HARNESS_TOOL_PAGE_READ = 5,
  HARNESS_TOOL_PAGE_REMOVE = 6,
  HARNESS_TOOL_PAGE_UPLOAD = 7,
  HARNESS_TOOL_PAGE_DOWNLOAD = 8,
  HARNESS_TOOL_PAGE_CLOUD_LIST = 9,
  HARNESS_TOOL_LOG_CLEAR = 10,
  HARNESS_TOOL_WEB_SEARCH = 11,
  HARNESS_TOOL_FETCH_URL = 12,
  // Reads one skill body from the compiled-in catalog. Read-only and harmless,
  // so both roles get it; it exists because the system prompt only carries the
  // skill index (see skills_core.h) and something has to fetch the rest.
  HARNESS_TOOL_SKILL_LOAD = 13,
  // Validates a declarative UI document (see ui_core.h) and hands back a
  // Markdown fallback when it is refused. It stores nothing and publishes
  // nothing, so both roles get it.
  HARNESS_TOOL_UI_RENDER = 14,
  // Phase 5.3: the workspace. Creating a project and writing files inside it
  // allocates flash, so the three that change stored bytes are admin tools for
  // now; reading and listing are not. When 5.4 gives each account its own quota,
  // these move from "admin only" to "your own workspace only".
  HARNESS_TOOL_WORKSPACE_LIST = 15,
  HARNESS_TOOL_WORKSPACE_CREATE = 16,
  HARNESS_TOOL_FILE_LIST = 17,
  HARNESS_TOOL_FILE_READ = 18,
  HARNESS_TOOL_FILE_WRITE = 19,
  HARNESS_TOOL_FILE_PATCH = 20,
  HARNESS_TOOL_APP_PUBLISH = 21,
  // A full workspace the agent cannot clean up is a dead end: four projects and
  // every later create answers "项目已满". Deleting one is admin-only, like the
  // rest of the writes.
  HARNESS_TOOL_WORKSPACE_REMOVE = 22,
  // 知识库：写入和删除会改变每个人得到的答案能引用什么，所以是管理员；
  // 检索和列出只是读，普通账号也该有。
  HARNESS_TOOL_KB_ADD = 23,
  HARNESS_TOOL_KB_REMOVE = 24,
  HARNESS_TOOL_KB_SEARCH = 25,
  HARNESS_TOOL_KB_LIST = 26,
  // A schedule acts while nobody is watching, so creating one is not the
  // same permission as reading the list.
  HARNESS_TOOL_WORKFLOW_CREATE = 27,
  HARNESS_TOOL_WORKFLOW_LIST = 28,
  // Firmware lives here too. Both handlers existed before these two names did,
  // reachable by nobody: a tool the model cannot see is a tool that never runs,
  // and a handler with no table row also escapes the permission gate below
  // (harness_tool_from_name() answers -1 for an unknown name, and -1 is skipped
  // on purpose). Updating the board is an admin act, so both bits are in
  // admin_only_mask(), and ota_pull still demands confirm=true.
  HARNESS_TOOL_OTA_STATUS = 29,
  HARNESS_TOOL_OTA_PULL = 30,
  // GOAL.md「应用工具」那一节列了十二个名字，这里补上还缺的五个（2026-12-09）。
  // 在那之前它们只出现在文档里：模型看不到，也就永远不会调。只读的两个（搜文件、
  // 看预览地址）普通账号也给；改存储或把站点下线的三个仍然只有管理员。
  HARNESS_TOOL_FILE_SEARCH = 31,
  HARNESS_TOOL_WORKSPACE_SNAPSHOT = 32,
  HARNESS_TOOL_WORKSPACE_ROLLBACK = 33,
  HARNESS_TOOL_APP_PREVIEW = 34,
  HARNESS_TOOL_APP_UNPUBLISH = 35,
} harness_tool_t;

// Roles match auth_role_t (1 = user, 2 = admin) so callers do not translate.
#define HARNESS_ROLE_USER 1
#define HARNESS_ROLE_ADMIN 2

// A mask is one bit per tool. It was a uint16 until the workspace tools arrived
// and made the catalog 22 entries long: the 17th tool's bit simply fell off the
// top and the policy silently allowed it for everybody. It was a uint32 until the
// catalog reached 31 on 2026-12-09 (see HARNESS_TOOL_COUNT); a uint64 leaves room
// for another 27 tools, and the guard above stops the 64th from being silently
// allowed instead of refused.
typedef uint64_t harness_mask_t;

// A mask of every tool. The top bit above the table stays zero on purpose, so a
// stray bit can never mean "one more tool" in a later version.
harness_mask_t harness_mask_all(void);

// What a role may call. An unknown role gets the read-only set, not the full
// one: a caller that forgets to pass a role must not end up with log_clear.
harness_mask_t harness_default_mask(int role);

// True when the role may call the tool at all, ignoring per-run restrictions.
bool harness_role_allows(int role, harness_tool_t tool);

// Combined check: the role mask minus whatever a single run turned off (the /ai
// page's "联网抓取" switch is exactly a per-run fetch_url denial).
bool harness_allowed(harness_mask_t mask, harness_tool_t tool);

const char* harness_tool_name(harness_tool_t tool);
// -1 when the name is not in the table. Bounded, so a name cut out of a
// checkpoint does not have to be NUL-terminated first.
int harness_tool_from_name(const char* name, size_t len);

// Tools that stop and ask the person in front of the page before they run.
//
// The role mask above answers "may this account do it at all"; this one answers
// "should a human look at it first". They are different questions: an admin may
// delete a project, and an admin still wants to be asked before it happens.
//
// Only the irreversible ones are here. file_write / file_patch / page_write are
// NOT: writing files into a project IS the job, and a confirmation on every write
// turns the page into a click-through that people learn to approve without
// reading - which is worse than no confirmation at all.
harness_mask_t harness_confirm_mask(void);
// False for an unknown name (-1), the same way the role gate skips it: a tool that
// is not in the table cannot be confirmed, and it cannot run either.
bool harness_needs_confirm(int tool);

// Comma-separated names of the allowed tools, for the page and for /api/status.
// Writes at most `cap` bytes including the terminator and returns the length.
size_t harness_mask_names(harness_mask_t mask, char* out, size_t cap);

// ---------------------------------------------------------------- checkpoint

typedef enum {
  HARNESS_IDLE = 0,      // no run has ever happened in this slot
  HARNESS_RUNNING = 1,
  HARNESS_PAUSED = 2,
  HARNESS_DONE = 3,
  HARNESS_FAILED = 4,
  HARNESS_INTERRUPTED = 5,  // found RUNNING or PAUSED after a reboot
} harness_state_t;

typedef struct {
  bool used;
  uint8_t account;  // which user started it
  uint8_t state;    // harness_state_t
  uint8_t step;     // steps completed, saturating at 255
  uint16_t turns;   // messages the slot had accumulated
  uint32_t started_s;
  uint32_t saved_s;
  char session[HARNESS_ID_LEN];
  char last_tool[HARNESS_TOOL_NAME_MAX];
  char prompt[HARNESS_PROMPT_MAX];
} harness_checkpoint_t;

void harness_checkpoint_reset(harness_checkpoint_t* cp);
// After a reboot: a run that was RUNNING or PAUSED cannot still be running,
// because its task died with the power. Calling this once at boot is what makes
// the page able to say "上次在第 3 步断了" instead of showing a spinner forever.
bool harness_checkpoint_adopt(harness_checkpoint_t* cp);

const char* harness_state_name(harness_state_t state);
bool harness_state_is_live(harness_state_t state);

// One line, `|` separated, with the prompt LAST so a `|` inside it is harmless:
//   v1|<account>|<state>|<step>|<turns>|<started>|<saved>|<session>|<tool>|<prompt>
// Returns the number of bytes written excluding the terminator, or 0 when it
// does not fit (a truncated checkpoint is worse than none: it would report the
// wrong step).
size_t harness_checkpoint_serialize(const harness_checkpoint_t* cp, char* out, size_t cap);

// Parses a line produced by the function above. Returns false and fills `why`
// when the version, a field or a bound is wrong; a checkpoint from a newer
// firmware is rejected rather than half-read.
bool harness_checkpoint_parse(const char* text, size_t len, harness_checkpoint_t* out,
                              char* why, size_t why_cap);

#ifdef __cplusplus
}
#endif
