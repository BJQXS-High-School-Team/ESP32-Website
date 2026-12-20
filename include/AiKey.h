#pragma once

#include "NativeText.h"

// Where the Command Code API key comes from, in priority order:
//   1. NVS ("aikey" written from the device config page) - survives reflashes
//   2. include/Secrets.h  (gitignored, optional)          - baked into the image
//   3. AI_API_KEY in Config.h (empty in the repository)   - baked into the image
//   4. -D AI_API_KEY=... on the build command line        - baked into the image
// Nothing secret is compiled in unless you create Secrets.h yourself or pass
// the key as a build flag.
namespace AiKey {

String load();
bool save(const String& key);
void clear();
bool present();
String masked();
// "nvs" / "secrets" / "config" / "none" - handy when a stale NVS key keeps
// winning over the one that was just compiled in.
const char* source();

}  // namespace AiKey
