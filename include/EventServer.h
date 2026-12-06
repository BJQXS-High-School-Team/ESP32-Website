#pragma once

#include <Arduino.h>

class WiFiClient;

// The one live channel from the board to every open tab.
//
// This is a DOORBELL, not a data channel: an event says "something on this topic
// changed, and here is the small fact that changed", and the page reacts by
// calling the refresh it already has. Rendering straight from event payloads
// would mean the board has to serialise the full state on every change, which is
// exactly the cost the per-page polling timers were already paying.
//
// Consequence worth stating: a page that misses events (asleep, backgrounded,
// slow) is still correct, because the fetch it makes is a full snapshot. The
// `restart` event exists so it knows to fetch immediately instead of waiting for
// the next change.
namespace EventServer {

// Takes ownership of `client` on success and keeps it open, writing frames, until
// the browser goes away. `lastEventId` is the Last-Event-ID header the browser
// sent on reconnect (empty on the first connect).
//
// Returns false when no stream could be started, in which case the caller still
// owns the socket and should answer with a normal HTTP error.
bool streamAsync(WiFiClient* client, const String& lastEventId);

// How many streams are open right now. Exposed for /api/status so a stuck page
// is visible from another one.
uint8_t activeStreams();

}  // namespace EventServer
