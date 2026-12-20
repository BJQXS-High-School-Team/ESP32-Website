#pragma once

#include "NativeText.h"

// Browser console for the in-board agent: one prompt box, one transcript, and a
// card per tool call so you can see exactly what the model asked the board to
// do. Served at /agent (HTTP only, like /ai).
namespace AgentPage {

String html(const String& apIp, const String& apSsid);

}  // namespace AgentPage
