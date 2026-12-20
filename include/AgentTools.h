#pragma once

#include "NativeText.h"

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

// Build one immutable PSRAM catalog for this run.
bool catalog(PsramString& built);
bool catalogFetchOnly(PsramString& built);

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

namespace AgentTools { bool readArticle(const String&, PsramString&,String&); }
