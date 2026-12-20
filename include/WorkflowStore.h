#pragma once

#include "NativeText.h"

#include "CaptureLog.h"
#include "workflow_core.h"

// Workflows that actually run (Phase 6.3b).
//
// protocol/workflow_core.c decides WHAT is due and WHEN the next run is; this
// layer owns everything that touches the world: the index in flash, the prompt
// bodies, the agent run itself, and publishing the answer as a page.
//
// Three rules, all of them consequences of "nobody is watching":
//
//  1. A run never overlaps another run or the chat pages. One agent run at a
//     time is the whole concurrency story on this board (AiServer's quota), and
//     a scheduler that ignores it would starve the person using /agent.
//  2. A run gets LESS authority than a logged-in admin, not more. Nobody is
//     present to read a confirmation, so the tool mask is the user role's.
//  3. A run's output is a page. A scheduled task whose only output is a log line
//     is not worth scheduling, and a page has a URL the user can open.
//
// The prompt text lives in flash under wfp<name> and the index keeps only its
// byte count: eight 2 KB prompts resident would be 16 KB of static RAM, and this
// board already paid for that mistake once (6.1's gIndex[4] cost 11 KB and
// starved the TLS handshake).
namespace WorkflowStore {

// Loads the index. False means "no filesystem": everything still works, it just
// does not survive a reboot, and the caller says so once at boot.
bool begin(CaptureLog* log);
bool ready();
bool reload();  // 备份恢复之后：重新读调度表
bool persistent();

// Every workflow with its schedule, next run, last run and last result. This is
// what /workflows and the agent tool show, so it has to be readable without a
// second request per row.
String listJson();

// create() refuses a duplicate name rather than overwriting: a schedule is
// something the user asked for, and silently replacing one is how a working
// automation disappears.
bool create(const String& name, const String& title, uint8_t trigger, uint16_t everyMin,
            uint16_t atMin, const String& prompt, char* why, size_t whyCap);

bool setEnabled(const String& name, bool on, char* why, size_t whyCap);
bool remove(const String& name, char* why, size_t whyCap);

// Marks the workflow due now instead of running it here: one execution path
// means the "run now" button and the schedule cannot behave differently.
bool runNow(const String& name, char* why, size_t whyCap);

// Called from loop(). Returns immediately; when something is due it spawns the
// run task and returns.
void tick();

// True while a workflow run owns the agent loop.
bool running();

// The page a run publishes, so the route layer and the tools agree on the name.
String pageName(const String& name);

size_t count();

}  // namespace WorkflowStore
