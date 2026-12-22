#pragma once

#include "NativeText.h"

// Server-side cookie jar for the gateway. Browsers only see the portal origin,
// so upstream cookies are kept here and attached to the matching domain/path.
// Keeping the jar server-side also means the portal session cookie is never sent
// to an upstream site.
namespace GatewayCookies {

void store(const String& client, const String& host, const String& requestPath,
           bool secure, const String& setCookie);
String requestHeader(const String& client, const String& host, const String& requestPath,
                     bool secure);
void clear();

}  // namespace GatewayCookies
