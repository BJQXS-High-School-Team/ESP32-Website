#include "AiKey.h"

#include <Preferences.h>

#include "Config.h"

#if __has_include("Secrets.h")
#include "Secrets.h"
#define AIKEY_HAS_SECRETS 1
#endif

#ifndef SECRET_AI_API_KEY
#define SECRET_AI_API_KEY AI_API_KEY
#endif

namespace {

const char* kNamespace = "aikey";
const char* kField = "key";

String trimCopy(const String& text) {
  size_t start = 0;
  size_t end = text.length();
  while (start < end && (text[start] == ' ' || text[start] == '\t' || text[start] == '\r' ||
                        text[start] == '\n')) {
    ++start;
  }
  while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' ||
                         text[end - 1] == '\n')) {
    --end;
  }
  return text.substring(start, end);
}

}  // namespace

String AiKey::load() {
  Preferences prefs;
  if (prefs.begin(kNamespace, true)) {
    const String stored = prefs.getString(kField, "");
    prefs.end();
    if (stored.length() > 0) return stored;
  }
  return trimCopy(String(SECRET_AI_API_KEY));
}

bool AiKey::save(const String& key) {
  const String clean = trimCopy(key);
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return false;
  bool ok = false;
  if (clean.length() == 0) {
    prefs.remove(kField);
    ok = true;
  } else if (clean.length() <= 200) {
    ok = prefs.putString(kField, clean) > 0;
  }
  prefs.end();
  return ok;
}

void AiKey::clear() {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) return;
  prefs.remove(kField);
  prefs.end();
}

bool AiKey::present() { return load().length() > 0; }

String AiKey::masked() {
  const String key = load();
  if (key.length() == 0) return String("-");
  const int tail = key.length() > 6 ? 4 : 0;
  String out = "****";
  if (tail > 0) out += key.substring(key.length() - tail);
  return out;
}

const char* AiKey::source() {
  Preferences prefs;
  if (prefs.begin(kNamespace, true)) {
    const String stored = prefs.getString(kField, "");
    prefs.end();
    if (stored.length() > 0) return "nvs";
  }
#ifdef AIKEY_HAS_SECRETS
  if (trimCopy(String(SECRET_AI_API_KEY)).length() > 0) return "secrets";
#endif
  if (trimCopy(String(AI_API_KEY)).length() > 0) return "config";
  return "none";
}
