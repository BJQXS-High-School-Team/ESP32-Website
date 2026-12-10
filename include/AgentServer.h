#pragma once

#include <Arduino.h>

#include "AiClient.h"

class NetManager;
class WiFiClient;

// SSE endpoint for the in-board agent: POST /api/agent {prompt, model?}.
// Everything the model asks the board to do happens through AgentTools.
namespace AgentServer {

// `body` is mutable on purpose: once the fields are parsed the request text is
// dropped, because it is an Arduino String (internal RAM) and the run needs
// that heap back for the TLS handshake. See AgentServer.cpp.
void stream(StreamSink& sink, const String& method, String& body, NetManager* net);

// Same run, executed in its own task with ownership of `client`: the portal
// returns at once and stays able to serve /api/agent/stop while the model talks.
// Returns false when a run is already in flight or the task cannot be created -
// the caller owns `client` again and must answer 503 itself.
bool streamAsync(WiFiClient* client, const String& method, const String& body, NetManager* net,
                 int user, const String& token);

}  // namespace AgentServer
