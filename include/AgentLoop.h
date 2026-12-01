#pragma once

#include <Arduino.h>

#include "AiClient.h"
#include "AiProvider.h"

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
bool run(const AiProvider::Info& provider, const String& prompt, const String& model,
         StreamSink& sink, bool fetchOnly = false, const String& historyJson = String(),
         bool useImage = false);

// Control surface, reachable while a run is streaming because the run lives in
// its own task and the portal stays free to serve /api/agent/stop.
void requestStop();
void requestPause(bool paused);
bool paused();
bool running();
// True when the last run ended because the browser hung up instead of finishing.
bool clientGone();

}  // namespace AgentLoop
