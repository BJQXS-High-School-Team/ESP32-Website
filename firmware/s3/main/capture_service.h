#pragma once

#include "NativeText.h"

// Starts the restored packet-path services after Wi-Fi and the portal
// listeners are up. `allowTlsPortal` is false when the provisioned native
// HTTPS server owns TCP/443; DoT/853 sniffing and plain HTTP capture remain.
bool startCaptureServices(const String& ssid, bool allowTlsPortal);
