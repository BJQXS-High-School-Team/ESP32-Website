#pragma once

#include "NativeText.h"

#include "AiClient.h"

class NetManager;


// Glue between a portal connection and AiClient: sends the SSE prologue, wraps
// every event in chunked-transfer framing, and turns "不再有 token" into a
// clean end of stream.
namespace AiServer {

void stream(StreamSink& sink, const String& method, const String& body, NetManager* net);

// Same answer, executed in its own task with ownership of `client`, so the SSE
// stream can be stopped from the page instead of by closing the tab.


}  // namespace AiServer
