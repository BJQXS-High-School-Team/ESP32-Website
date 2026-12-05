#pragma once

#include <Arduino.h>

// Tiny page registry for the in-board agent: the model can write an HTML page
// and the board immediately serves it at /p/<name>. Pages live in PSRAM (not
// flash), so nothing is repartitioned and a reboot wipes them.
namespace PageStore {

void begin();

// name: [a-z0-9._-], 1..PAGE_NAME_MAX-1 chars, no slashes.
bool put(const String& name, const String& html, String& err);
// Same, for callers holding the document in a PSRAM buffer: a 48 KB page never
// has to be copied into the internal heap just to be stored.
bool put(const String& name, const char* html, size_t len, String& err);
bool get(const String& name, String& html);
bool remove(const String& name);
// 把 PSRAM 里所有页面都扔掉，返回扔掉的数量（"清空板子上的东西"用它）。
size_t clear();
bool validName(const String& name);

// [{"name":"demo","bytes":812}, ...]
String listJson();
// The same list as a real page: /p is something a person can click through,
// not raw JSON with one link per page.
String listHtml();
// "demo (812 B), about (1.2 KB)" - one line for the model / the screen.
String listText();
size_t usedBytes();

}  // namespace PageStore
