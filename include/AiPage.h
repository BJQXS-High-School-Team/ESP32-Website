#pragma once

#include "NativeText.h"

// /ai — a board-hosted chat client for the Command Code provider. The page
// streams the answer over Server-Sent Events; the API key never leaves the
// ESP32.
namespace AiPage {

String html(const String& apIp, const String& apSsid);
String icon();

}  // namespace AiPage
