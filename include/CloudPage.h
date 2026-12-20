#pragma once

#include "NativeText.h"

#include "Cloud.h"
#include "PortalRoutes.h"

// /cloud is the page shelf: what is on the relay, load one into PSRAM, open it in
// the editor, or start a new one. Everything the board serves from /p/<name> can
// be pushed back here, which is what makes a page survive a power cut.
namespace CloudPage {
String page(bool secure, const String& err);
String editor(bool secure, const String& name, const Cloud::Item& item, const char* html,
              size_t len, bool fromServer);
}  // namespace CloudPage
