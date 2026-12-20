#pragma once

#include "NativeText.h"

// Tiny page registry for the in-board agent: the model can write an HTML page
// and the board immediately serves it at /p/<name>.
//
// Pages are kept in PSRAM because a page is read far more often than it is
// written and PSRAM is the only place with room for a 48 KB document. They are
// also mirrored into LittleFS, so a reboot no longer wipes what the agent
// published: begin() clears the RAM set, restore() reads it back off the
// filesystem. With no filesystem the registry still works for the current boot
// and persistent() says so.
namespace PageStore {

void begin();

// Reads the persisted pages back into the slot table. Called after the
// storage service has mounted; a no-op when it has not.
void restore();

// True when writes reach flash, i.e. when the pages outlive a reboot.
bool persistent();

// name: [a-z0-9._-], 1..PAGE_NAME_MAX-1 chars, no slashes.
bool put(const String& name, const String& html, String& err);
// Same, for callers holding the document in a PSRAM buffer: a 48 KB page never
// has to be copied into the internal heap just to be stored.
bool put(const String& name, const char* html, size_t len, String& err);
bool get(const String& name, String& html);
bool remove(const String& name);
// Drops every page from PSRAM AND from flash, returning how many went away.
size_t clear();
bool validName(const String& name);

// [{"name":"demo","bytes":812}, ...]
String listJson();
// The same list as a real page: /p is something a person can click through,
// not raw JSON with one link per page.
String listHtml();
// "demo (812 B), about (1.2 KB)" - one line for the model / the screen.
String listText();
// Bytes held in PSRAM right now, i.e. what the process is paying for.
size_t usedBytes();

}  // namespace PageStore
