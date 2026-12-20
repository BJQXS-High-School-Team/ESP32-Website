#pragma once

#include "NativeText.h"

// The unified system monitor served at /monitor (GOAL.md 20). One page for every
// reading the board can take, each with its one minute history, so a slow link or
// a starving heap is visible before it becomes a bug report.
//
// The page keeps itself cheap: it fetches once every two seconds and stops
// entirely when the tab is hidden. A monitor that costs what it measures is the
// one thing this feature must not be.
namespace MonitorPage {

String html(const String& apIp, const String& apSsid, size_t clients);
String icon();

}  // namespace MonitorPage
