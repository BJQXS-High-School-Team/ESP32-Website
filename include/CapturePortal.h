#pragma once

#include "NativeText.h"
#include "PortalRoutes.h"

// Public, unauthenticated surface reachable through a captured Host.
// It deliberately has no access to PortalRoutes, user data or device APIs.
namespace CapturePortal {

// Only the single hijacked host, optionally with a decimal port or trailing
// dot. Anything else must go through the authenticated local portal.
bool allowedHost(const String& rawHost);

// GET /ca.crt, GET /web (address bar), and the WebProxy path grammar.
// Returns true when `out` has been populated.
bool route(const String& method, const String& path, const String& query,
           const String& body, bool secure, const String& host,
           PortalRoutes::Response& out);
// The same address bar and proxy grammar for an authenticated local request.
bool localRoute(const String& method, const String& path, const String& query,
                const String& body, bool secure, PortalRoutes::Response& out);

}  // namespace CapturePortal
