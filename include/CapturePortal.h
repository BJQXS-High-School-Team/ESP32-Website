#pragma once

#include "NativeText.h"
#include "PortalRoutes.h"
#include "WebProxy.h"

// Authenticated proxy routes. A captured Host is only a name for the normal
// portal; it is classified by PortalHost and reaches PortalRoutes first.
// This module serves the /web address bar and WebProxy's rewritten path
// grammar after the portal has accepted the account and role.
namespace CapturePortal {

// True for the browser-facing same-origin gateway addresses. The address bar
// entry at /web remains a separate legacy landing; both enter through the
// authenticated CAPTURE worker.
bool isGatewayPath(const String& path);

// GET /web (address bar) and the WebProxy path grammar. Returns true when
// `out` has been populated.
bool localRoute(const String& method, const String& path, const String& query,
                const String& body, bool secure, PortalRoutes::Response& out,
                const String& host = String(), const String& client = String(),
                const WebProxy::ClientInfo& info = WebProxy::ClientInfo());

}  // namespace CapturePortal
