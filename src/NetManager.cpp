#include "NetManager.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <time.h>

#include "Config.h"

#if __has_include("Secrets.h")
#include "Secrets.h"
#endif

#ifndef SECRET_WIFI_SSID
#define SECRET_WIFI_SSID ""
#endif
#ifndef SECRET_WIFI_PASS
#define SECRET_WIFI_PASS ""
#endif

NetManager gNet;

namespace {

constexpr const char* kNamespace = "netcfg";
constexpr const char* kKeySsid = "ssid";
constexpr const char* kKeyPass = "pass";

// A failed association is retried a few times before the board settles on
// "no uplink" - otherwise a mistyped password keeps the radio busy forever.
constexpr uint32_t kAttemptWindowMs = 15000;
constexpr uint8_t kMaxAttempts = 3;

String jsonEscape(const String& text) {
  String out;
  out.reserve(text.length() + 8);
  for (size_t i = 0; i < text.length(); ++i) {
    const char c = text[i];
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
          out += buf;
        } else {
          out += c;
        }
    }
  }
  return out;
}

// The compiled-in uplink from Secrets.h. It is only a fallback: whatever /setup
// saved to NVS stays the first choice, so a board in the field keeps talking to
// the network it was pointed at.
bool compiledUplink(String& ssid, String& pass) {
  const String name = SECRET_WIFI_SSID;
  if (name.length() == 0) return false;
  ssid = name;
  pass = SECRET_WIFI_PASS;
  return true;
}

}  // namespace

void NetManager::loadPrefs() {
  Preferences prefs;
  if (!prefs.begin(kNamespace, true)) return;
  savedSsid_ = prefs.getString(kKeySsid, "");
  savedPass_ = prefs.getString(kKeyPass, "");
  prefs.end();
  savedSsid_.trim();
  if (savedSsid_.length() > 32) savedSsid_ = savedSsid_.substring(0, 32);
  if (savedPass_.length() > 64) savedPass_ = savedPass_.substring(0, 64);
}

void NetManager::storePrefs(const String& ssid, const String& pass) {
  Preferences prefs;
  if (!prefs.begin(kNamespace, false)) {
    Serial.println("[sta] nvs open failed, credentials not saved");
    return;
  }
  if (ssid.isEmpty()) {
    prefs.remove(kKeySsid);
    prefs.remove(kKeyPass);
  } else {
    prefs.putString(kKeySsid, ssid);
    prefs.putString(kKeyPass, pass);
  }
  prefs.end();
}

void NetManager::begin() {
  loadPrefs();

  WiFi.persistent(false);
  WiFi.setSleep(false);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setAutoReconnect(true);

  const IPAddress ip(AP_IP_A, AP_IP_B, AP_IP_C, AP_IP_D);
  WiFi.softAPConfig(ip, ip, IPAddress(255, 255, 255, 0));
  if (!WiFi.softAP(AP_SSID, AP_PASSWORD, AP_CHANNEL, 0, AP_MAX_STA)) {
    Serial.println("[ap] softAP failed - check AP_PASSWORD length");
  }
  // The Arduino core hardcodes WPA2-PSK for the access point (WiFiAP.cpp:160),
  // so a WPA1-only client is refused at association time no matter what it
  // knows about the password. Mixed WPA/WPA2 with TKIP+CCMP is what the radio
  // supports; WPA2 clients keep working, WPA1 gear can finally join.
  {
    wifi_config_t apCfg = {};
    if (esp_wifi_get_config(WIFI_IF_AP, &apCfg) == ESP_OK) {
      apCfg.ap.authmode = WIFI_AUTH_WPA_WPA2_PSK;
      apCfg.ap.pairwise_cipher = WIFI_CIPHER_TYPE_TKIP_CCMP;
      if (esp_wifi_set_config(WIFI_IF_AP, &apCfg) != ESP_OK) {
        Serial.println("[ap] mixed WPA/WPA2 refused by the radio, staying WPA2");
      } else {
        wifi_config_t check = {};
        esp_wifi_get_config(WIFI_IF_AP, &check);
        Serial.printf("[ap] authmode=%d cipher=%d (3=WPA2, 4=WPA/WPA2 mixed)\n",
                      static_cast<int>(check.ap.authmode),
                      static_cast<int>(check.ap.pairwise_cipher));
      }
    }
  }
  Serial.printf("[ap] ssid=%s pass=%s ip=%s (auth WPA/WPA2 mixed, TKIP+CCMP)\n", AP_SSID,
                AP_PASSWORD, WiFi.softAPIP().toString().c_str());

  if (hasCredentials()) {
    Serial.printf("[sta] saved network \"%s\" found\n", savedSsid_.c_str());
    startSta();
  } else {
    String fallbackSsid;
    String fallbackPass;
    if (compiledUplink(fallbackSsid, fallbackPass)) {
      Serial.printf("[sta] nothing saved, using compiled uplink \"%s\"\n", fallbackSsid.c_str());
      saveSta(fallbackSsid, fallbackPass);
    } else {
      Serial.println("[sta] no saved network - open www.iflytek.com to pick one");
    }
  }
}

void NetManager::startSta() {
  if (!hasCredentials()) return;
  attemptAt_ = millis();
  state_ = kConnecting;
  ++attempts_;
  Serial.printf("[sta] connecting to \"%s\" (attempt %u)\n", savedSsid_.c_str(),
                static_cast<unsigned>(attempts_));
  // arduino-esp32 2.0.17 ships WIFI_AUTH_WPA2_PSK as the baseline for
  // `sta.threshold.authmode`, and the scan filter is applied before we ever see
  // the AP: a WPA1/TKIP network is dropped and begin() just times out. Drop the
  // floor to WPA-PSK - WPA1, WPA2 and WPA3 still pass, open networks do not.
  WiFi.setMinSecurity(WIFI_AUTH_WPA_PSK);
  WiFi.begin(savedSsid_.c_str(), savedPass_.length() > 0 ? savedPass_.c_str() : nullptr);
}

bool NetManager::saveSta(const String& ssid, const String& pass) {
  String name = ssid;
  name.trim();
  if (name.length() == 0 || name.length() > 32) return false;
  String secret = pass;
  if (secret.length() > 64) secret = secret.substring(0, 64);

  savedSsid_ = name;
  savedPass_ = secret;
  storePrefs(savedSsid_, savedPass_);

  attempts_ = 0;
  ntpStarted_ = false;
  WiFi.disconnect(false, false);
  vTaskDelay(pdMS_TO_TICKS(150));
  startSta();
  return true;
}

void NetManager::forgetSta() {
  storePrefs("", "");
  savedSsid_ = "";
  savedPass_ = "";
  attempts_ = 0;
  ntpStarted_ = false;
  state_ = kIdle;
  WiFi.disconnect(true, false);
  Serial.println("[sta] credentials erased");
}

void NetManager::poll() {
  if (!hasCredentials()) return;
  const wl_status_t status = WiFi.status();

  if (state_ == kConnecting) {
    if (status == WL_CONNECTED) {
      state_ = kConnected;
      attempts_ = 0;
      Serial.printf("[sta] connected ssid=%s ip=%s rssi=%d\n", WiFi.SSID().c_str(),
                    WiFi.localIP().toString().c_str(), static_cast<int>(WiFi.RSSI()));
      if (!ntpStarted_) {
        configTime(TIMEZONE_OFFSET_SEC, 0, NTP_SERVER_1, NTP_SERVER_2);
        ntpStarted_ = true;
        Serial.println("[sta] ntp configured");
      }
      return;
    }
    if (millis() - attemptAt_ > kAttemptWindowMs) {
      if (attempts_ < kMaxAttempts) {
        startSta();
      } else {
        // The saved network is gone (renamed AP, changed password, board carried
        // somewhere else). Fall back to the compiled uplink once - after that
        // savedSsid_ equals the fallback and the next give-up sticks.
        String fallbackSsid;
        String fallbackPass;
        if (compiledUplink(fallbackSsid, fallbackPass) && fallbackSsid != savedSsid_) {
          Serial.printf("[sta] \"%s\" unreachable, switching to compiled uplink \"%s\"\n",
                        savedSsid_.c_str(), fallbackSsid.c_str());
          saveSta(fallbackSsid, fallbackPass);
        } else {
          state_ = kFailed;
          Serial.printf("[sta] gave up on \"%s\" (status %d)\n", savedSsid_.c_str(),
                        static_cast<int>(status));
        }
      }
    }
    return;
  }

  if (state_ == kConnected && status != WL_CONNECTED) {
    state_ = kConnecting;
    attemptAt_ = millis();
    attempts_ = 1;
    Serial.println("[sta] link lost, reconnecting");
  }
}

bool NetManager::staConnected() { return WiFi.status() == WL_CONNECTED; }

String NetManager::staSsid() { return staConnected() ? WiFi.SSID() : String(); }

String NetManager::staIp() { return staConnected() ? WiFi.localIP().toString() : String(); }

int32_t NetManager::staRssi() { return staConnected() ? WiFi.RSSI() : 0; }

const char* NetManager::staStateText() const {
  switch (state_) {
    case kConnecting: return "connecting";
    case kConnected: return "connected";
    case kFailed: return "failed";
    case kIdle:
    default: return "idle";
  }
}

String NetManager::scanJson() {
  struct Entry {
    String ssid;
    int32_t rssi;
    bool secure;
  };
  constexpr size_t kMaxEntries = 16;
  Entry entries[kMaxEntries];
  size_t count = 0;

  WiFi.scanDelete();
  const int found = WiFi.scanNetworks(false, true);
  for (int i = 0; i < found; ++i) {
    String name = WiFi.SSID(i);
    if (name.isEmpty()) continue;
    const int32_t rssi = WiFi.RSSI(i);
    const bool secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;

    bool merged = false;
    for (size_t k = 0; k < count; ++k) {
      if (entries[k].ssid == name) {
        if (rssi > entries[k].rssi) entries[k].rssi = rssi;
        merged = true;
        break;
      }
    }
    if (merged || count >= kMaxEntries) continue;
    entries[count].ssid = name;
    entries[count].rssi = rssi;
    entries[count].secure = secure;
    ++count;
  }
  WiFi.scanDelete();

  // Strongest first: that is the order the config page shows them in.
  for (size_t i = 1; i < count; ++i) {
    for (size_t k = i; k > 0 && entries[k].rssi > entries[k - 1].rssi; --k) {
      Entry tmp = entries[k];
      entries[k] = entries[k - 1];
      entries[k - 1] = tmp;
    }
  }

  String json;
  json.reserve(64 + count * 48);
  json += '[';
  for (size_t i = 0; i < count; ++i) {
    if (i > 0) json += ',';
    json += F("{\"ssid\":\"");
    json += jsonEscape(entries[i].ssid);
    json += F("\",\"rssi\":");
    json += String(entries[i].rssi);
    json += F(",\"secure\":");
    json += entries[i].secure ? "true" : "false";
    json += '}';
  }
  json += ']';
  return json;
}
