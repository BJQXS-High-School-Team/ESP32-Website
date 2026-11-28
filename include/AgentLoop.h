#pragma once

#include <Arduino.h>

#include "AiClient.h"

// In-board agent loop: the provider decides which tool to call, the board runs
// it and feeds the result back, up to AI_AGENT_MAX_STEPS times. Events go to the
// browser as Server-Sent Events, same shape as the plain chat stream:
//   data: {"t":"step","d":"1"}
//   data: {"t":"tool","d":"device_status -> {..}"}
//   data: {"t":"text","d":"answer token"}
//   data: {"t":"err","d":"..."}
//   data: {"t":"end"}
namespace AgentLoop {

bool run(const String& prompt, const String& model, StreamSink& sink);

}  // namespace AgentLoop
