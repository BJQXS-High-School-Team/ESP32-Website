#pragma once

#include <Arduino.h>

class CaptureLog;
class TftUi;
class NetManager;

// Tool table the in-board agent can call. One catalog (OpenAI function schemas)
// plus one dispatcher; everything is synchronous and bounded, because it runs on
// the http task and must never block for long.
namespace AgentTools {

void begin(CaptureLog* log, NetManager* net, TftUi* ui);

// JSON array for the request's "tools" field (built once, kept in flash).
const char* catalog();

// Runs one call. `args` is the raw JSON object text the model produced ("" when
// the tool takes no arguments). Never returns more than AI_AGENT_TOOL_MAX bytes
// of text, and never blocks longer than a few milliseconds except wifi_scan.
String run(const String& name, const String& args);

String names();

}  // namespace AgentTools
