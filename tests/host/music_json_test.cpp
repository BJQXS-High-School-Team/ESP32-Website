#include "MusicJson.h"
#include <assert.h>
#include <stdio.h>

int main() {
  const char* song = R"({"songs":[{"code":0,"name":"}\"[code]"}],"privileges":[{"code":0}],"code":200})";
  const char* code = MusicJson::rootKey(song, strlen(song), "\"code\"");
  assert(code && strcmp(code, "\"code\":200}") == 0);
  const char* list = R"({"creator":{"name":"artist"},"name" : "title","more":false})";
  const char* name = MusicJson::rootKey(list, strlen(list), "\"name\"");
  assert(name && strncmp(name, "\"name\" : \"title\"", 16) == 0);
  assert(!MusicJson::rootKey(list, strlen(list), "\"code\""));
  assert(!MusicJson::rootKey(song, strlen(song) - 5, "\"code\""));
  const char* broken = "{\"name\":\"x\\";
  assert(!MusicJson::rootKey(broken, strlen(broken), "\"code\""));
  puts("Music JSON checks passed");
}
