#pragma once

#include <Arduino.h>

#include "PsramString.h"
// harness_mask_t
#include "harness_core.h"

class CaptureLog;
class NetManager;

// Tool table the in-board agent can call. One catalog (OpenAI function schemas)
// plus one dispatcher; everything is synchronous and bounded, because it runs on
// the http task and must never block for long.
namespace AgentTools {

void begin(CaptureLog* log, NetManager* net);

// JSON array for the request's "tools" field (built once, kept in flash).
const char* catalog();

// 拨 TLS 之前把缓存的工具表还回 PSRAM（按需重建）。内部堆是 mbedTLS 握手
// 唯一的落脚处，5 KB 的常驻缓存正好卡在那一块上。
void releaseCatalog();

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

// Phase 3.4: which tools a run may call. `run()` refuses a tool that is outside
// the mask before it dispatches, so a new tool added to the table is covered by
// the same check without a second edit. The default is 0xFFFF ("no policy"),
// which is what an unauthenticated tool test expects; every real run installs a
// role-dependent mask (see AgentLoop), because the page is the caller's choice
// and the account is not.
void setAllowMask(harness_mask_t mask);
harness_mask_t allowMask();

String names();

}  // namespace AgentTools
