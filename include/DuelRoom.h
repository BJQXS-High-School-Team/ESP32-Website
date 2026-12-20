#pragma once

#include "NativeText.h"

// A single shared room that lets two browsers play a versus game through the
// board. It is deliberately dumb: the board keeps two counters and a winner
// flag, and each client only ever writes its own side, so two phones posting at
// the same time cannot clobber each other's score.
namespace DuelRoom {

void begin();

// POST /api/duel/join -- hands out player 1 or 2, or 0 when the room is full.
String joinJson();

// POST /api/duel/state -- body {"p":1,"taps":37,"win":0} (optionally "reset":true).
// Returns false with a message in err when the payload makes no sense.
bool putState(const String& body, String& err);

// GET /api/duel/state?since=N -- the whole state, or {"same":true} when the
// caller is already up to date.
String stateJson(uint32_t since);

// GET/POST /api/duel/blob -- a shared JSON blob for turn based games (pool,
// boards). The client sends the revision it started from; a stale write is
// refused so two phones cannot silently undo each other's move.
bool putBlob(const String& body, String& err, int& code);
String blobJson(uint32_t since);

// Revision of the blob, mirrored in every POST answer.
uint32_t blobSeq();

// Current revision counter, so a POST can answer with the seq it produced.
uint32_t seq();

}  // namespace DuelRoom
