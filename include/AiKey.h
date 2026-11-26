#pragma once

#include <Arduino.h>

// Where the Command Code API key comes from, in priority order:
//   1. NVS ("aikey" written from the device config page) - survives reflashes
//   2. include/Secrets.h  (gitignored, optional)
//   3. AI_API_KEY in Config.h (empty in the repository)
// Nothing secret is compiled in unless you create Secrets.h yourself.
namespace AiKey {

String load();
bool save(const String& key);
void clear();
bool present();
String masked();

}  // namespace AiKey
