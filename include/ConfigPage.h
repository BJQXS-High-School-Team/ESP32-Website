#pragma once

#include "NativeText.h"

namespace ConfigPage {

// Device configuration page: served for any *.iflytek.com request (so the
// hijacked host becomes the setup UI) and at /setup on the AP address.
// apFactoryName is the MAC-derived fallback shown next to the rename box, so
// the page can offer "reset to factory name" without asking the board again.
String html(const String& apIp, const String& apSsid, const String& apFactoryName);

// Inline SVG favicon so the tab shows a mark instead of a 404.
String icon();

}  // namespace ConfigPage
