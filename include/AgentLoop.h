#pragma once

#include "NativeText.h"

#include "AiClient.h"
#include "AiProvider.h"

namespace HarnessStore { struct Resume; }

// In-board agent loop: the provider decides which tool to call, the board runs
// it and feeds the result back. With AI_AGENT_MAX_STEPS left at 0 the loop keeps
// going until the model stops asking for tools - the only stop conditions are
// the browser hanging up (or its 停止 button), the pause switch, and the heap
// guard. Events go to the browser as Server-Sent Events, same shape as the plain
// chat stream:
//   data: {"t":"step","d":"1"}
//   data: {"t":"tool","d":"device_status -> {..}"}
//   data: {"t":"think","d":"reasoning delta"}
//   data: {"t":"text","d":"answer delta"}
//   data: {"t":"err","d":"..."}
//   data: {"t":"end"}
namespace AgentLoop {

// fetchOnly restricts the catalog to fetch_url and the budget to
// AI_CHAT_TOOL_STEPS: that is the "let the answer look things up" mode the /ai
// page turns on with its 联网抓取 checkbox. The /agent page uses the full set.
// `asUser` is for a run with no HTTP request behind it (a workflow, 6.3b): the
// loop otherwise reads the account from a global that the last authenticated
// request left behind, which would let a schedule inherit an admin. The default
// means "whoever the request authenticated"; -1 means "no account", and then the
// loop installs the user role's tool mask.
bool run(const AiProvider::Info& provider, const String& prompt, const String& model,
         StreamSink& sink, bool fetchOnly = false, const String& historyJson = String(),
         bool useImage = false, const String& sessionId = String(), int asUser = INT32_MIN,
         HarnessStore::Resume* resume = nullptr, const String& skillId = String(),
         bool openUi = true, bool inspectOnly = false, const String& conversation = String());

// 3.4 待确认操作: a run that reaches a tool which changes stored bytes (delete a
// project or a published page, wipe the log, take a site offline, flash the
// board) stops before running it and waits for a person. The page shows a card
// and posts the answer back here; the run then either runs the call or hands the
// model a refusal it has to work around. `allow` is ignored when nothing is
// waiting for that session - the caller answers 409 rather than pretending.
bool decideConfirmation(const String& sessionId, bool allow, int ownerUser);
// What is on screen waiting for an answer (empty when nothing is): the page
// re-learns the card from /api/agent/state after a reload, so a run is never
// waiting for a click nobody can see.
String confirmationWait(const String& sessionId, int ownerUser);

// Control surface, reachable while a run is streaming because the run lives in
// its own task and the portal stays free to serve /api/agent/stop. With several
// clients each run has its own flags: pass the session id the page sent, or an
// empty string to stop / pause whatever is running.
void requestStop(const String& sessionId, int ownerUser);
void requestPause(const String& sessionId, bool paused, int ownerUser);

bool paused(const String& sessionId, int ownerUser);
bool running();
bool running(const String& sessionId);
// True when the last run ended because the browser hung up instead of finishing.
bool clientGone();
int runCount();

}  // namespace AgentLoop
