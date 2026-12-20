#pragma once

#include "NativeText.h"

// The little LAN chat room served at /chat (any host, since DNS points
// everything at the board). Messages live in ChatStore, i.e. in RAM.
namespace ChatPage {

String html(const String& apIp, const String& apSsid, size_t clients);
String icon();

}  // namespace ChatPage
