#pragma once

#include <Arduino.h>

#include "AiClient.h"

class NetManager;

// SSE endpoint for the in-board agent: POST /api/agent {prompt, model?}.
// Everything the model asks the board to do happens through AgentTools.
namespace AgentServer {

void stream(StreamSink& sink, const String& method, const String& body, NetManager* net);

}  // namespace AgentServer
