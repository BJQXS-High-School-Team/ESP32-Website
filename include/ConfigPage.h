#pragma once

#include <Arduino.h>

namespace ConfigPage {

// Device configuration page: served for any *.iflytek.com request (so the
// hijacked host becomes the setup UI) and at /setup on the AP address.
String html(const String& apIp, const String& apSsid);

// Inline SVG favicon so the tab shows a mark instead of a 404.
String icon();

}  // namespace ConfigPage
