#pragma once

#include "NativeText.h"

// Host and Origin rules for the board's portal. The AP address, any
// 192.168.4.x host, and www.iflytek.com are aliases of the same portal: the
// path is never rewritten and every alias shares the same authentication gate.
namespace PortalHost {

enum class Kind { Invalid, Local, Alias };

// `tls` is the transport actually accepting the request, not the URL scheme the
// client typed. Only the transport's default port (80 or 443) may be explicit
// in Host. `localAddress` is the address on which the portal accepted this
// request (for example the AP address or a C5 LAN lease), or an empty String
// on the TLS listener where any 192.168.4.x address is accepted.
Kind classify(const String& rawHost, const String& localAddress, bool tls);

// Compare a browser Origin header with the already accepted Host. Scheme must
// match the actual transport; host case, a trailing dot, and an explicit
// default port are normalized. Returns false for origins carrying paths,
// credentials, or a non-default port.
bool sameOrigin(const String& rawOrigin, const String& rawHost, bool tls);

}  // namespace PortalHost
