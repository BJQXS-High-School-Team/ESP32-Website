#pragma once

#include "NativeText.h"

#include "provider_core.h"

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

// What a request is actually dialled against. The compiled defaults live in the
// provider table; an admin can override the base URL on the setup page, and both
// cases are read through this one struct so no caller has to know which it got.
struct Endpoint {
  String host;
  uint16_t port;
  bool tls;     // false for a plain-http base URL, i.e. a gateway on the LAN
  String path;  // request path; always ends in /chat/completions
  bool custom;  // true when a stored base URL produced this endpoint
};

Endpoint endpoint(const Info& provider);

// The stored override, or "" when the provider runs on its compiled default.
String baseUrl(const Info& provider);
// Stores or (empty url) clears the override. Refuses anything that would not
// parse, so a typo is rejected at the form instead of at the first run.
bool setBaseUrl(const String& id, const String& url, String* err);
// [{"id":"deepseek","base":"https://gw.local/v1","custom":true}]
String baseUrlJson();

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
