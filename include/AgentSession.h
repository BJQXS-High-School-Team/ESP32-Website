#pragma once

#include "NativeText.h"

// Conversations owned by the board rather than by a browser tab, one slot per
// client, so a phone and a laptop can each hold their own thread and both see
// what the board is doing.
//
// Two things needed this:
//   * reloading /agent used to wipe the history, because the transcript only
//     lived in a JS array;
//   * a second client could not see - or start - a run while the first one was
//     streaming, and got a 503.
//
// The page invents a session id (sessionStorage) and sends it with every call.
// An empty id means "main", which is what a client that knows nothing about
// sessions gets. Slots sit in PSRAM, so a reload costs nothing and the internal
// heap keeps the TLS buffers it needs.
namespace AgentSession {

void begin();

// Lifecycle, called from AgentLoop::run().
void startRun(const String& id, const String& prompt, int ownerUser);
void noteStep(const String& id, int step, int ownerUser);
void appendAnswer(const String& id, const char* delta, size_t len, int ownerUser);
void endRun(const String& id, bool ok, int ownerUser);

// State for one client: running/paused/step/prompt plus the transcript so far
// (JSON array of {role,content}).
String stateJson(const String& id, int ownerUser);

// The answer of the last finished turn in that slot. The board's session store
// archives it; an empty string means the run produced no visible answer (stopped,
// or it only used tools), and nothing should be stored for it.
String lastAnswer(const String& id, int ownerUser);

size_t messageCount(const String& id = String());
void clear(const String& id, int ownerUser);  // empty id clears this user's idle slots
int runningCount();

}  // namespace AgentSession
