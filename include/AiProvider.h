#pragma once

#include <Arduino.h>

// Model providers the board can talk to. Both speak the OpenAI-compatible
// /chat/completions shape, so one client serves both: only the host, the path,
// the model whitelist and the key differ.
//
//   commandcode  the aggregation gateway the board shipped with
//   deepseek     DeepSeek official (api.deepseek.com) - key in include/Secrets.h
//
// The page picks one per request ("provider":"deepseek"), and anything unknown
// falls back to the first entry.
namespace AiProvider {

struct Info {
  const char* id;      // "commandcode" / "deepseek"
  const char* label;   // shown in the page's picker
  const char* host;
  uint16_t port;
  const char* path;    // /chat/completions on both
  const char* model;   // default model id
  bool official;       // true: key read from SECRET_DEEPSEEK_API_KEY / NVS "keyds"
};

size_t count();
const Info& at(size_t index);
const Info& find(const String& id);
const Info& fallbackDefault();

// Any key configured for this provider. Empty when nothing is set.
String key(const Info& provider);
bool ready(const Info& provider);
// "secrets" / "nvs" / "none" - what /api/status reports per provider.
const char* keySource(const Info& provider);

bool modelAllowed(const Info& provider, const String& model);
String defaultModel(const Info& provider);

// false while AI_OFFICIAL_CHAT is 0: /ai hides the provider and /api/ai refuses
// it. The key stays usable for web_search either way.
bool chatEnabled(const Info& provider);

// [{"id":…,"label":…,"model":…,"key":"secrets","ready":true,"chat":false}]

// [{"id":"deepseek","label":"DeepSeek 官方","model":"deepseek-chat","ready":true}]
String listJson();

}  // namespace AiProvider
