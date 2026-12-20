#pragma once

#include "NativeText.h"
#include "PsramString.h"
#include "auth_core.h"

class CaptureLog;

// Phase 3.4: what happened to the last agent run, kept where a power cut cannot
// reach it.
//
// The transcript itself stays in PSRAM (AgentSession) - 32 KB per client is not
// something to rewrite on flash every step. What is worth one LittleFS value is
// the SHAPE of the run: which account, which session, how many steps, the
// question that started it and the tool that was running. After a reboot the
// page can then say "上次运行在第 3 步断了" instead of showing a spinner for a
// run whose task no longer exists.
//
// One checkpoint per ACCOUNT, not per session: an account runs one agent task at
// a time (AI_MAX_RUNS is 1), so a per-session table would be four files holding
// the same information. The session id is inside the record for the page.
namespace HarnessStore {

// Loads the stored checkpoints and marks any run that was live at power-off as
// interrupted. Safe to call before anyone logs in: it reads files, not users.
bool begin(CaptureLog* log);

// True when a filesystem is mounted, so a caller can tell "no checkpoint" from
// "no place to keep one".
bool persistent();

// Called by AgentLoop at the boundaries it already has: start of a run, each
// step, end of a run. Cheap (one value, a few hundred bytes) and never fatal.
void noteStart(int user, const String& session, const String& prompt);
void noteStep(int user, int step, const char* lastTool);
void noteEnd(int user, bool ok, bool interrupted=false);

struct Resume {
  String prompt;
  String provider;
  String model;
  uint32_t completedStep = 0;
  uint32_t lastToolSignature = 0;
  bool hasToolSignature = false;
  bool inspectOnly = false, markdownOnly = false;
  char ownerSalt[AUTH_SALT_HEX + 1] = {};
  PsramString messages;
};

// A snapshot is consumed only by the same account and session. Its runnable
// record is replaced before tool dispatch and written again after the batch.
bool clearResume(int user);
bool markToolBatchStarted(int user);
bool saveResume(int user, const Resume& state, const PsramString& messages);
bool loadResume(int user, const String& session, Resume& state);

// The checkpoint for one account as a JSON object, or {} when there is none.
String jsonFor(int user);
// Same for every account the caller may see (admin) - used by /api/status.
String allJson();

// Inserts `"checkpoint":{...}` before the closing brace of an already-formed
// JSON object. Both portals build the agent state themselves and neither should
// grow a dependency on flash just to add one field, so the merge lives here.
String attachCheckpoint(const String& stateJson, int user);

}  // namespace HarnessStore
