// SessionStore -- the AI conversations the device owns instead of the tab.
//
// Before this, a conversation lived in the browser: the page kept the
// transcript and POSTed all of it back on every turn. So the thread died with
// the tab, moved with nothing, and every request re-uploaded text the board
// already had. Here the board is the home of the conversation:
//
//   index        one storage entry per user, "sess0".."sess3", one line each
//   transcript   one storage entry per session, "sess.<id>", length-prefixed
//
// The index policy (ids, titles, ordering, search, branch pointers) lives in
// protocol/session_core.c and is tested on a PC. This file is the part that
// cannot be: storage, locking, and turning it into JSON.
//
// PER-USER, NOT GLOBAL. Accounts exist since Phase 2.6, so one shared table
// would show one person's conversations to another. Each account gets its own
// index file; transcripts are keyed by a random id, and an id only appears in
// the index of the account that created it. Switching accounts reloads the
// index, because the alternative — four indexes resident at once — costs RAM on
// a device that has none to spare and would need cache invalidation anyway.
//
// WHY THE TRANSCRIPT IS LENGTH-PREFIXED AND NOT JSON LINES
// A turn contains arbitrary UTF-8 including newlines, quotes and backslashes.
// Storing JSON means escaping on write and, worse, parsing on read — and a
// hand-written JSON reader that is 95% right silently corrupts a conversation
// after a month. A 7-byte header (role, length, timestamp) makes the reader a
// pointer walk with no way to be wrong, and JSON is produced only on the way
// out.
#pragma once

#include "NativeText.h"

#include "session_core.h"

class CaptureLog;

namespace SessionStore {

// Creates the lock and registers the store. The index itself is loaded lazily
// on first use, because which index to load depends on who is asking.
bool begin(CaptureLog* log);

bool ready();
// True when the index and transcripts survive a reboot on this build.
bool persistent();

// `user` is the account index from UserService (0-3). Every call takes it
// explicitly: the store must not consult "the current user", because a
// background task publishing an event would then read whichever account
// happened to log in last.
bool create(int user, const String& title, String* outId, char* why, size_t whyCap);
bool rename(int user, const String& id, const String& title, char* why, size_t whyCap);
bool setArchived(int user, const String& id, bool on, char* why, size_t whyCap);
// Removes a session and, when `sweep` is set, its descendants. Returns how many
// sessions disappeared, or -1 with `why` set.
int remove(int user, const String& id, bool sweep, char* why, size_t whyCap);
// Forks: copies the first `at` turns of the parent into a new transcript.
bool branch(int user, const String& parentId, uint16_t at, String* outId, char* why,
            size_t whyCap);

// Appends one turn and persists the transcript. Best-effort: a failed write is
// logged and the turn stays in RAM, because losing a conversation after a
// reboot is bad and refusing to answer is worse. `epochS` of 0 means "stamp it
// now", which is what the run task wants after a long answer.
bool appendTurn(int user, const String& id, const char* role, const String& text,
                uint32_t epochS = 0);

// True when this account owns a session with that id. Used by the chat path to
// decide between "continue this thread" and "start a new one", without a failed
// write being the signal.
bool exists(int user, const String& id);

// Sets the title from the first question while the session still has none, so a
// list of conversations is readable without asking anyone to name anything.
void adoptTitle(int user, const String& id, const String& question);

// {"ok":true,"count":N,"sessions":[...]} — `query` is the raw query string, so
// `?q=` and `?archived=1` are honoured without a second parser.
String listJson(int user, const String& query);
// {"ok":true,"id":..,"truncated":bool,"turns":[{role,text,ts}...]}
String turnsJson(int user, const String& id);
// History for the model, shaped exactly like the page's own payload so the two
// paths cannot disagree about what a turn looks like.
// A user-level reference for this request only. Never save it as a transcript turn.
void appendReference(String& history, const String& reference);
String historyJson(int user, const String& id, size_t maxTurns);

size_t count(int user);
const session_t* core();

}  // namespace SessionStore
