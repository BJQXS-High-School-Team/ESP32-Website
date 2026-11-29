#pragma once

#include <Arduino.h>

#include "AiClient.h"
#include "AiProvider.h"

// In-board agent loop: the provider decides which tool to call, the board runs
// it and feeds the result back, up to AI_AGENT_MAX_STEPS times. Events go to the
// browser as Server-Sent Events, same shape as the plain chat stream:
//   data: {"t":"step","d":"1"}
//   data: {"t":"tool","d":"device_status -> {..}"}
//   data: {"t":"text","d":"answer token"}
//   data: {"t":"err","d":"..."}
//   data: {"t":"end"}
namespace AgentLoop {

// fetchOnly restricts the catalog to fetch_url and the budget to
// AI_CHAT_TOOL_STEPS: that is the "let the answer look things up" mode the /ai
// page turns on with its 联网抓取 checkbox. The /agent page uses the full set.
bool run(const AiProvider::Info& provider, const String& prompt, const String& model,
         StreamSink& sink, bool fetchOnly = false);

}  // namespace AgentLoop
