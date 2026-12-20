#include "native_io.h"
#include "AiProvider.h"


#include "AiKey.h"
#include "Config.h"
#include "PortalPages.h"

#if __has_include("Secrets.h")
#include "Secrets.h"
#define AIPROV_HAS_SECRETS 1
#endif

#ifndef SECRET_DEEPSEEK_API_KEY
#define SECRET_DEEPSEEK_API_KEY ""
#endif

namespace {

const AiProvider::Info kProviders[] = {
    {"commandcode", "Command Code", AI_API_HOST, AI_API_PORT, AI_API_PATH, AI_MODEL_DEFAULT, false},
    {"deepseek", "DeepSeek", AI_OFFICIAL_HOST, AI_OFFICIAL_PORT, AI_OFFICIAL_PATH,
     AI_OFFICIAL_MODEL_DEFAULT, true},
};
const size_t kProviderCount = sizeof(kProviders) / sizeof(kProviders[0]);

const char* const kModelsCommandCode[] = {
    "deepseek/deepseek-v4.1-flash", "Qwen/Qwen3.8-Flash",      "z-ai/glm-5.3-flash",
    "moonshotai/Kimi-K3",           "tencent/hy4-flash",       "inclusionai/ling-3.1-flash",
    "minimax/minimax-m3.1-flash",   "meituan/LongCat-2.0",     "ornith/ornith-1.5-122b",
};
const char* const kModelsOfficial[] = {"deepseek-chat", "deepseek-reasoner"};

const char* const kNs = "aikey";
const char* const kOfficialField = "keyds";

// NVS caps a key at 15 characters, and Preferences enforces that at runtime
// rather than at compile time - "base_commandcode" is 16 and would simply never
// store. Two-letter tags keep the field recognisable in `nvs dump` and legal.
const char* baseField(const AiProvider::Info& provider) {
  return provider.official ? "base_ds" : "base_cc";
}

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

String storedOfficial() {
  NvsStrings prefs;
  if (!prefs.begin(kNs, true)) return String();
  const String stored = prefs.getString(kOfficialField, "");
  prefs.end();
  return trimCopy(stored);
}

String storedBase(const AiProvider::Info& provider) {
  NvsStrings prefs;
  if (!prefs.begin(kNs, true)) return String();
  const String stored = prefs.getString(baseField(provider), "");
  prefs.end();
  return trimCopy(stored);
}

// "\"...\"" for the JSON the status page and the model picker consume.
String jsonString(const String& text) {
  String out;
  out.reserve(text.length() + 2);
  out += '"';
  out += PortalPages::jsonEscape(text);
  out += '"';
  return out;
}

}  // namespace

namespace AiProvider {

size_t count() { return kProviderCount; }

const Info& at(size_t index) { return kProviders[index < kProviderCount ? index : 0]; }

const Info& fallbackDefault() { return kProviders[0]; }

const Info& find(const String& id) {
  if (id.length() > 0) {
    for (size_t i = 0; i < kProviderCount; ++i) {
      if (id.equalsIgnoreCase(kProviders[i].id)) return kProviders[i];
    }
  }
  return kProviders[0];
}

String key(const Info& provider) {
  if (!provider.official) return AiKey::load();
  const String stored = storedOfficial();
  if (stored.length() > 0) return stored;
  return trimCopy(String(SECRET_DEEPSEEK_API_KEY));
}

bool ready(const Info& provider) { return key(provider).length() >= 16; }

String baseUrl(const Info& provider) { return storedBase(provider); }

Endpoint endpoint(const Info& provider) {
  Endpoint out;
  out.custom = false;

  const String stored = storedBase(provider);
  provider_endpoint_t parsed;
  if (stored.length() > 0 && provider_parse_url(stored.c_str(), &parsed)) {
    out.host = parsed.host;
    out.port = parsed.port;
    out.tls = parsed.tls;
    out.path = parsed.path;
    out.custom = true;
  } else {
    out.host = provider.host;
    out.port = provider.port;
    out.tls = true;
    out.path = provider.path;
  }

  // The saved value is a BASE, and most gateways document "/v1"; the request path
  // is the completion endpoint. Normalising here means provider_endpoint() stays
  // the only place that knows the endpoint shape, for both the compiled default
  // and the override.
  while (out.path.endsWith("/")) out.path.remove(out.path.length() - 1);
  if (!out.path.endsWith("/chat/completions")) out.path += "/chat/completions";
  return out;
}

bool setBaseUrl(const String& id, const String& url, String* err) {
  const Info& provider = find(id);
  const String trimmed = trimCopy(url);

  NvsStrings prefs;
  if (!prefs.begin(kNs, false)) {
    if (err != nullptr) *err = "配置区打不开";
    return false;
  }

  bool ok = true;
  if (trimmed.length() == 0) {
    // Clearing is how a provider goes back to its compiled default; leaving a
    // stale override behind after "restore default" is how a device ends up
    // dialling a host nobody remembers setting.
    ok=prefs.remove(baseField(provider));
  } else {
    provider_endpoint_t parsed;
    if (!trimmed.startsWith("https://") || !provider_base_url_ok(trimmed.c_str())) {
      ok = false;
      if (err != nullptr) *err = "base URL 要写成 https://主机[:端口][/路径]，不能有空格";
    } else if (!provider_parse_url(trimmed.c_str(), &parsed)) {
      ok = false;
      if (err != nullptr) *err = "base URL 解析不了：主机名要合法，不能带用户名密码，端口 1-65535";
    } else {
      ok=prefs.putString(baseField(provider),trimmed)>0;
    }
  }
  prefs.end();
  return ok;
}

String baseUrlJson() {
  String json;
  json.reserve(200);
  json += '[';
  for (size_t i = 0; i < kProviderCount; ++i) {
    if (i > 0) json += ',';
    const String stored = storedBase(kProviders[i]);
    json += F("{\"id\":");
    json += jsonString(String(kProviders[i].id));
    json += F(",\"base\":");
    json += jsonString(stored);
    json += F(",\"custom\":");
    json += stored.length() > 0 ? F("true") : F("false");
    json += '}';
  }
  json += ']';
  return json;
}

const char* keySource(const Info& provider) {
  if (!provider.official) return AiKey::source();
  if (storedOfficial().length() > 0) return "nvs";
#ifdef AIPROV_HAS_SECRETS
  if (trimCopy(String(SECRET_DEEPSEEK_API_KEY)).length() > 0) return "secrets";
#endif
  return "none";
}

bool modelAllowed(const Info& provider, const String& model) {
  if (model.length() == 0) return false;
  if (provider.official) {
    for (const char* entry : kModelsOfficial) {
      if (model == entry) return true;
    }
    return false;
  }
  for (const char* entry : kModelsCommandCode) {
    if (model == entry) return true;
  }
  return false;
}

String defaultModel(const Info& provider) { return String(provider.model); }

bool chatEnabled(const Info& provider) {
  if (!provider.official) return true;
  return AI_OFFICIAL_CHAT != 0;
}

String listJson() {
  String json;
  json.reserve(240);
  json += '[';
  for (size_t i = 0; i < kProviderCount; ++i) {
    if (i > 0) json += ',';
    json += F("{\"id\":");
    json += jsonString(String(kProviders[i].id));
    json += F(",\"label\":");
    json += jsonString(String(kProviders[i].label));
    json += F(",\"model\":");
    json += jsonString(String(kProviders[i].model));
    json += F(",\"key\":");
    json += jsonString(String(keySource(kProviders[i])));
    json += F(",\"ready\":");
    json += ready(kProviders[i]) ? F("true") : F("false");
    json += F(",\"chat\":");
    json += chatEnabled(kProviders[i]) ? F("true") : F("false");
    json += '}';
  }
  json += ']';
  return json;
}

}  // namespace AiProvider
