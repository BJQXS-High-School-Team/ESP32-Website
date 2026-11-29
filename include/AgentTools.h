#pragma once

#include <Arduino.h>

#include "PsramString.h"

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

// Same array with fetch_url only: what the /ai page offers when its 联网抓取
// checkbox is on. A chat turn should be able to look something up, not wipe the
// capture log or publish pages.
const char* catalogFetchOnly();

// Runs one call and writes the JSON result into `out`, which lives in PSRAM:
// a page fetched by fetch_url or an HTML document handed to page_write never
// passes through the internal heap. Never writes more than AI_AGENT_TOOL_MAX
// bytes, and never blocks longer than a few tens of ms except fetch_url.
void run(const char* name, size_t nameLen, const char* args, size_t argsLen, PsramString& out);

// Same thing for the callers that already have Arduino Strings (tests, tools).
String run(const String& name, const String& args);

String names();

}  // namespace AgentTools
