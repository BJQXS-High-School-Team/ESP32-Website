#pragma once

#include <Arduino.h>

#include "PortalRoutes.h"

// Board-side page proxy. /web is an address bar; /web/r?u=<encoded url> pulls a
// single remote page over our uplink and hands back rewritten markup, so links,
// images and forms keep flowing through the proxy instead of leaving the
// hotspot (or hitting the raw 192.168.4.1 address).
//
// `secure` only decides which origin the proxy's own pages link back to: a
// client that reached us over TLS must not be sent to http:// links, and the
// other way round. Rewritten remote resources stay root-relative (/web/r?u=),
// so the same markup works on both schemes.
namespace WebProxy {

// The /web landing page: one input, a couple of shortcuts, the fine print.
String page(bool secure);

// `target` is the decoded ?u= value. `method` and `body` are forwarded for the
// handful of sites whose forms use POST; everything else is a GET. Answers 200
// with a rewritten page, a passthrough for non-HTML resources, or a short error
// page with a real code.
void handle(const String& method, const String& target, bool textMode, const String& body,
            bool secure, PortalRoutes::Response& out);

}  // namespace WebProxy
