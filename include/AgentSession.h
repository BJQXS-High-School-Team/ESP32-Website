#pragma once

#include <Arduino.h>

// A single shared conversation, owned by the board rather than by a browser tab.
//
// Two things needed it:
//   * reloading /agent used to wipe the history, because the transcript only
//     lived in a JS array;
//   * a second client (phone + laptop on the hotspot) could not see that a run
//     was in progress, let alone what it was doing.
//
// The transcript and the live run state sit in PSRAM: it survives a reload, is
// visible to every client through GET /api/agent/state, and disappears on a
// power cut (which is fine - the pages themselves persist on the relay host).
namespace AgentSession {

void begin();

// Lifecycle, called from AgentLoop::run().
void startRun(const String& prompt);
void noteStep(int step);
void appendAnswer(const char* delta, size_t len);
void endRun(bool ok);

// Shared state for every client: running/paused/step/prompt plus the transcript
// so far (JSON array of {role,content}).
String stateJson();

// Just the messages, for pages that already poll stateJson.
const char* transcriptJson();
size_t messageCount();
void clear();

}  // namespace AgentSession
