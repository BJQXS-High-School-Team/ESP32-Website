#pragma once

#include "NativeText.h"

// After the proxy rewrites a page it knows exactly which images, stylesheets
// and scripts the browser is about to ask for. Handing those URLs here lets the
// board pull them into the PSRAM cache while the browser is still parsing, so
// the browser's own requests are answered from memory instead of one TLS
// handshake each.
//
// One worker, one connection at a time: the uplink is shared with the portal and
// a second TLS client costs ~40 KB of heap we would rather keep.
namespace Prefetch {

// `fetch` runs on the worker task; `mode` is the proxy mode the resource was
// referenced from, because the cache key includes it.
void begin(void (*fetch)(const String& url, int mode));

// Replaces the pending list: a new page makes the previous page's resources
// pointless.
void submit(const String* urls, size_t count, int mode);

// The portal raises this while it is serving a request, so the worker steps
// aside instead of competing for the uplink.
void setBusy(bool busy);
bool busy();

void clear();
size_t pending();

// True while the worker owns the uplink. The portal waits on this before it
// opens its own connection: two TLS handshakes at once is more than the heap
// has to give.
bool fetching();

}  // namespace Prefetch
