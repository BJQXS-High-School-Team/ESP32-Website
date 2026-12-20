// The browser half of the declarative UI (Phase 4.2).
//
// Why this is a served script and not inline in each page: the renderer has to
// be the same in /ai and /agent, and a copy per page is a copy that drifts. It
// is handed out as one immutable string from flash - no RAM copy, no build step,
// and the page keeps working if the request fails (every caller guards on
// `window.UIRender`).
#pragma once

#include "NativeText.h"

namespace UiRuntime {

// The whole runtime: component renderers, the shared stylesheet, and the caps.
// Served at /ui.js.
const char* script();
size_t scriptLength();

}  // namespace UiRuntime
