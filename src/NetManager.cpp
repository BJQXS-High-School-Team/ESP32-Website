#include "NetManager.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <time.h>

#include "Config.h"
#include "AppMode.h"
#if C5LINK_ENABLED
#include "C5Link.h"
#endif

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
constexpr const char* kKeyApSsid = "apssid";
constexpr const char* kKeyApPass = "appass";
constexpr const char* kKeyApChan = "apchan";
constexpr const char* kKeyApOff = "apoff";
constexpr const char* kKeyApHid = "aphid";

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

// Two boards live in two different places, so there are two compiled uplinks: the
// WPA1 hotspot it is meant for, and a spare for the bench. A NVS entry that points
// at a network which is not in range would otherwise cost three 15 s timeouts on
// every boot, so prefer whichever candidate is actually visible right now.
bool chooseFallback(const String& current, String& ssid, String& pass) {
  String names[2];
  String passes[2];
  size_t count = 0;
  if (compiledUplink(names[count], passes[count])) ++count;
#ifdef SECRET_WIFI_SSID_ALT
  {
    const String alt = SECRET_WIFI_SSID_ALT;
    if (alt.length() > 0 && (count == 0 || alt != names[0])) {
      names[count] = alt;
      passes[count] = SECRET_WIFI_PASS_ALT;
      ++count;
    }
  }
#endif
  if (count == 0) return false;

  const int found = WiFi.scanNetworks();
  int best = -1;
  for (size_t i = 0; i < count; ++i) {
    if (names[i] == current) continue;
    if (best < 0) best = static_cast<int>(i);  // remember a candidate even if unseen
    for (int n = 0; n < found; ++n) {
      if (WiFi.SSID(n) == names[i]) {
        best = static_cast<int>(i);
        break;
      }
    }
    if (best >= 0 && found > 0) {
      bool seen = false;
      for (int n = 0; n < found; ++n) {
        if (WiFi.SSID(n) == names[best]) seen = true;
      }
      if (seen) break;
    }
  }
  WiFi.scanDelete();
  if (best < 0) best = 0;
  ssid = names[best];
  pass = passes[best];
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

void NetManager::loadApPrefs() {
  String ssid;
  String pass;
  uint8_t chan = AP_CHANNEL;
  Preferences prefs;
  if (prefs.begin(kNamespace, true)) {
    ssid = prefs.getString(kKeyApSsid, "");
    pass = prefs.getString(kKeyApPass, "");
    chan = static_cast<uint8_t>(prefs.getUChar(kKeyApChan, AP_CHANNEL));
    apOffWanted_ = prefs.getUChar(kKeyApOff, 0) != 0;
    apHiddenWanted_ = prefs.getUChar(kKeyApHid, 0) != 0;
    prefs.end();
  }
  ssid.trim();
  if (ssid.length() > 32) ssid = ssid.substring(0, 32);
  if (pass.length() > 64) pass = pass.substring(0, 64);

  if (ssid.isEmpty()) {
    // Factory name: prefix + the last two MAC bytes, so two boards in the same
    // room show up as two networks instead of one confusing blob. The channel
    // moves with it as well - 1/6/11 never overlap.
    ssid = factoryApSsid();
    uint8_t mac[6] = {0};
    WiFi.macAddress(mac);
    chan = (mac[5] % 3 == 0) ? 1 : ((mac[5] % 3 == 1) ? 6 : 11);
    // Nothing in NVS yet: take the compile-time password too, otherwise the
    // factory AP would come up open and the mixed WPA/WPA2 switch below would be
    // refused (there is no WPA to mix into an open AP).
    pass = AP_PASSWORD;
    Serial.printf("[ap] factory name %s (mac %02X:%02X:%02X:%02X:%02X:%02X)\n", ssid.c_str(),
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  }
  if (pass.length() > 0 && pass.length() < 8) pass = AP_PASSWORD;
  if (chan != 1 && chan != 6 && chan != 11) chan = AP_CHANNEL;

  apSsid_ = ssid;
  apPass_ = pass;
  apChannel_ = chan;
}

String NetManager::factoryApSsid() {
  uint8_t mac[6] = {0};
  WiFi.macAddress(mac);
  char buf[48];
  snprintf(buf, sizeof(buf), "%s%02X%02X", AP_SSID_PREFIX, mac[4], mac[5]);
  return String(buf);
}

void NetManager::startAp() {
  // The third octet is the one the mode owns: 192.168.4.1 while hijacking names,
  // 192.168.40.1 in LAN mode where the board usually sits on a home router that
  // already owns 192.168.4.0/24. Same AP, same password, different subnet.
  const IPAddress ip(AP_IP_A, AP_IP_B, app_mode_ap_octet(AppMode::mode()), AP_IP_D);
  WiFi.softAPConfig(ip, ip, IPAddress(255, 255, 255, 0));
  // The fourth argument is the "hidden SSID" bit. A hidden AP still beacons, it
  // just does not put the name in the frame: the phone has to be told the name
  // through 添加隐藏网络 (and the password, which is unchanged).
  const bool started = WiFi.softAP(apSsid_.c_str(),
                                  apPass_.length() > 0 ? apPass_.c_str() : nullptr, apChannel_,
                                  apHiddenWanted_ ? 1 : 0, AP_MAX_STA);
  apOn_ = started;
  if (!started) {
    Serial.println("[ap] softAP failed - check the password length");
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
      apCfg.ap.ssid_hidden = apHiddenWanted_ ? 1 : 0;
      if (esp_wifi_set_config(WIFI_IF_AP, &apCfg) != ESP_OK) {
        Serial.println("[ap] mixed WPA/WPA2 refused by the radio, staying WPA2");
      } else {
        wifi_config_t check = {};
        esp_wifi_get_config(WIFI_IF_AP, &check);
        Serial.printf("[ap] authmode=%d cipher=%d hidden=%d (3=WPA2, 4=WPA/WPA2 mixed)\n",
                      static_cast<int>(check.ap.authmode),
                      static_cast<int>(check.ap.pairwise_cipher),
                      static_cast<int>(check.ap.ssid_hidden));
      }
    }
  }
  Serial.printf("[ap] ssid=%s pass=%s ip=%s ch=%u hidden=%d (auth WPA/WPA2 mixed, TKIP+CCMP)\n",
                apSsid_.c_str(), apPass_.c_str(), WiFi.softAPIP().toString().c_str(),
                static_cast<unsigned>(apChannel_), apHiddenWanted_ ? 1 : 0);
}

bool NetManager::saveAp(const String& ssid, const String& pass) {
  String name = ssid;
  name.trim();
  if (name.length() == 0 || name.length() > 32) return false;
  String secret = pass;
  if (secret.length() > 64) secret = secret.substring(0, 64);
  if (secret.length() > 0 && secret.length() < 8) return false;

  apSsid_ = name;
  apPass_ = secret;
  {
    Preferences prefs;
    if (prefs.begin(kNamespace, false)) {
      prefs.putString(kKeyApSsid, apSsid_);
      prefs.putString(kKeyApPass, apPass_);
      prefs.putUChar(kKeyApChan, apChannel_);
      prefs.end();
    }
  }
  if (apOn_) {
    WiFi.softAPdisconnect(true);
    vTaskDelay(pdMS_TO_TICKS(120));
    startAp();
  }
  return true;
}

void NetManager::resetAp() {
  {
    Preferences prefs;
    if (prefs.begin(kNamespace, false)) {
      prefs.remove(kKeyApSsid);
      prefs.remove(kKeyApPass);
      prefs.remove(kKeyApChan);
      prefs.end();
    }
  }
  loadApPrefs();
  if (apOn_) {
    WiFi.softAPdisconnect(true);
    vTaskDelay(pdMS_TO_TICKS(120));
    startAp();
  }
}

// "Is there an address that can still reach this board?" The station counts
// only when it actually holds a lease, the C5 only when it says CONNECTED and
// has an IP - ready() alone is not enough, the coprocessor keeps the SDIO link
// up for a while after the router kicks it off.
bool NetManager::uplinkReadyStrict() {
#if C5LINK_ENABLED
  proto_sta_state_t sta{};
  proto_ipinfo_t info{};
  if (C5Link::instance().ready() && C5Link::instance().staState(&sta) &&
      sta.state == PROTO_STA_PHASE_CONNECTED && C5Link::instance().ipInfo(&info) &&
      info.ip != 0) {
    return true;
  }
#endif
  return staConnected();
}

String NetManager::accessAddress() {
#if C5LINK_ENABLED
  // The C5's own lease, not 10.7.0.2: the coprocessor answers tcp/80 there and
  // pumps it across SDIO (firmware/c5/main/port_forward.c), which is the only
  // address a phone on the home network can actually dial.
  proto_ipinfo_t info{};
  if (C5Link::instance().ready() && C5Link::instance().ipInfo(&info) && info.ip != 0) {
    return IPAddress(info.ip).toString();
  }
#endif
  return staIp();
}

void NetManager::applyApPower(bool on) {
  if (on) {
    startAp();
    return;
  }
  // In AP-only mode this drops the whole radio; in AP_STA the station survives,
  // which is exactly what we want: the uplink keeps working without the AP.
  WiFi.softAPdisconnect(true);
  apOn_ = false;
  Serial.println("[ap] off - the uplink address is the way in now");
}

bool NetManager::uplinkHttpReachable() {
  if (!uplinkReadyStrict()) return false;
  if (staConnected()) {
    // Its own station: the address is this board's, nothing in between.
    return true;
  }
#if C5LINK_ENABLED
  // 上行是 C5 的时候，唯一的入口是"C5 站号 :80 → port_forward → SDIO → 这里"。
  // 在关热点之前先真的连一次：这条回来的路从来没被端到端验证过，而关掉热点
  // 之后如果它不通，板子就只剩拆机擦 NVS 一条路。连接本身就能说明转发器
  // 在听：它接受之后才去拨 10.7.0.2（见 firmware/c5/main/port_forward.c）。
  const String host = accessAddress();
  IPAddress addr;
  if (host.isEmpty() || !addr.fromString(host)) return false;
  WiFiClient probe;
  const bool ok = probe.connect(addr, 80, 2500);
  probe.stop();
  Serial.printf("[ap] uplink entry %s:80 %s\n", host.c_str(), ok ? "answers" : "does NOT answer");
  return ok;
#else
  return false;
#endif
}

bool NetManager::setApOff(bool off) {
  if (off && !uplinkReadyStrict()) return false;
  if (off && !uplinkHttpReachable()) return false;
  apOffWanted_ = off;
  {
    Preferences prefs;
    if (prefs.begin(kNamespace, false)) {
      prefs.putUChar(kKeyApOff, off ? 1 : 0);
      prefs.end();
    }
  }
  applyApPower(!off);
  return true;
}

bool NetManager::setApHidden(bool hidden) {
  apHiddenWanted_ = hidden;
  {
    Preferences prefs;
    if (prefs.begin(kNamespace, false)) {
      prefs.putUChar(kKeyApHid, hidden ? 1 : 0);
      prefs.end();
    }
  }
  if (!apOn_) {
    // Applied next time the AP comes up.
    return true;
  }
  // Beacons are built from this config on every interval, so the change shows up
  // within one beacon (~100 ms) without restarting the AP - a restart would drop
  // every client that is already on.
  wifi_config_t cfg = {};
  if (esp_wifi_get_config(WIFI_IF_AP, &cfg) != ESP_OK) return false;
  cfg.ap.ssid_hidden = hidden ? 1 : 0;
  if (esp_wifi_set_config(WIFI_IF_AP, &cfg) != ESP_OK) return false;
  wifi_config_t check = {};
  if (esp_wifi_get_config(WIFI_IF_AP, &check) == ESP_OK && check.ap.ssid_hidden != cfg.ap.ssid_hidden) {
    return false;
  }
  Serial.printf("[ap] ssid_hidden=%d\n", hidden ? 1 : 0);
  return true;
}

void NetManager::begin() {
  loadPrefs();

  WiFi.persistent(false);
  WiFi.setSleep(false);

  // 上行交给 C5 时，S3 连 AP_STA 模式都不进：只要 WIFI_AP，射频只给自己的热点。
  // 凭据仍然读出来（/api/status 要显示"存的是什么"），只是不用它。
  apOnly_ = UPLINK_VIA_C5 != 0;
#if !C5LINK_ENABLED
  apOnly_ = false;  // 没有 C5 的构建没有别的上行可用
#endif
  if (apOnly_) {
    apOnlySince_ = millis();
    WiFi.mode(WIFI_AP);
    Serial.println("[sta] off: the uplink is the C5's station, this chip keeps the AP only");
  } else {
    WiFi.mode(WIFI_AP_STA);
    WiFi.setAutoReconnect(true);
  }

  // The country code is set once the driver is up (WiFi.mode runs
  // esp_wifi_init) and before startAp(): it fixes the legal channel list, the TX
  // power table and the Country IE in the beacons.
  {
    const esp_err_t cc = esp_wifi_set_country_code(WIFI_COUNTRY_CODE, true);
    if (cc == ESP_OK) {
      Serial.printf("[wifi] country code %s (ieee80211d on)\n", WIFI_COUNTRY_CODE);
    } else {
      Serial.printf("[wifi] country code %s refused: %s\n", WIFI_COUNTRY_CODE,
                    esp_err_to_name(cc));
    }
  }

  loadApPrefs();
  if (apOffWanted_ && uplinkReadyStrict()) {
    // The setting wins, but only because there is somewhere else to go.
    Serial.println("[ap] off by setting - reach the board on the uplink address");
  } else {
    if (apOffWanted_) {
      Serial.println("[ap] setting says off, but the uplink is not up yet: keeping the AP");
    }
    startAp();
  }

  if (apOnly_) return;  // 不开 STA，也就不去扫、不去连

  if (hasCredentials()) {
    // A saved network can simply not be here: the WPA1 hotspot only exists at the
    // venue. One scan at boot decides whether to spend 45 s timing out on it or
    // switch to the compiled candidate that is actually visible.
    bool seen = false;
    const int found = WiFi.scanNetworks();
    for (int n = 0; n < found; ++n) {
      if (WiFi.SSID(n) == savedSsid_) seen = true;
    }
    WiFi.scanDelete();
    String fallbackSsid;
    String fallbackPass;
    if (!seen && chooseFallback(savedSsid_, fallbackSsid, fallbackPass) &&
        fallbackSsid != savedSsid_) {
      bool fallbackSeen = false;
      const int again = WiFi.scanNetworks();
      for (int n = 0; n < again; ++n) {
        if (WiFi.SSID(n) == fallbackSsid) fallbackSeen = true;
      }
      WiFi.scanDelete();
      if (fallbackSeen) {
        Serial.printf("[sta] saved \"%s\" is not in range, switching to \"%s\"\n", savedSsid_.c_str(),
                      fallbackSsid.c_str());
        saveSta(fallbackSsid, fallbackPass);
        return;
      }
    }
    Serial.printf("[sta] saved network \"%s\" found\n", savedSsid_.c_str());
    startSta();
  } else {
    String fallbackSsid;
    String fallbackPass;
    if (chooseFallback(String(), fallbackSsid, fallbackPass)) {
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
  if (C5_UPLINK_ONLY && apOnly_) return false;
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
  // 热点开关跟着上行走：想关、上行在，就关；想关、上行没了，就先开回来 ——
  // 关着一块没有入口的板子，只能拆机按 BOOT 才能救。上行回来之后这里再把
  // 热点收掉，所以"关"这个愿望本身一直保留着。
  if (apOffWanted_) {
    const bool ready = uplinkReadyStrict();
    if (ready && apOn_) {
      applyApPower(false);
    } else if (!ready && !apOn_) {
      Serial.println("[ap] uplink went away - bringing the AP back so the board stays reachable");
      applyApPower(true);
    }
  }
#if C5LINK_ENABLED
  if (apOnly_) {
    // 判据是"C5 的 station 真的连上了、而且有租约"，不是"SDIO 握手完了"：
    // 它可能连上 Wi-Fi 又被 AP 踢掉，五次重试后放弃（`net_sta: giving up`），
    // 而 ready() 一直是 true —— 这种情况守 WIFI_AP 就等于把自己关在门外。
    proto_sta_state_t sta{};
    proto_ipinfo_t info{};
    const bool linked = C5Link::instance().ready() && C5Link::instance().staState(&sta) &&
                        sta.state == PROTO_STA_PHASE_CONNECTED &&
                        C5Link::instance().ipInfo(&info) && info.ip != 0;
    if (linked) {
      // 链路在就把时钟对上：TLS、会话时间戳都靠它。NTP 从 C5 的 NAT 出去，
      // 和站点自己走哪条射频无关。
      if (!ntpStarted_) {
        configTime(TIMEZONE_OFFSET_SEC, 0, NTP_SERVER_1, NTP_SERVER_2);
        ntpStarted_ = true;
        Serial.println("[sta] ntp configured through the C5 uplink");
      }
      return;
    }
    if (!C5_UPLINK_ONLY && millis() - apOnlySince_ > UPLINK_VIA_C5_FALLBACK_MS) {
      // Sticky on purpose: 一旦回落过一次，就一直留着这条 station。C5 的关联会
      // 反复掉，如果它一拿到租约就把我们的 station 收掉，板子的地址会在
      // `.63` 与 `.53` 之间来回跳 —— 巡检正好在跳的那一刻去打，就会看到
      // "session lost" 和 15 秒超时。多一个 DHCP 租约，换一个下午都同一个地址。
      apOnly_ = false;
      fellBack_ = true;
      Serial.printf("[sta] the C5 has no link (%s), falling back to this chip's own station\n",
                    C5Link::instance().stateName());
      WiFi.mode(WIFI_AP_STA);
      WiFi.setAutoReconnect(true);
      if (hasCredentials()) {
        startSta();
      } else {
        String fbSsid;
        String fbPass;
        if (chooseFallback(String(), fbSsid, fbPass)) saveSta(fbSsid, fbPass);
      }
    }
    return;
  }
#endif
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
        if (chooseFallback(savedSsid_, fallbackSsid, fallbackPass) && fallbackSsid != savedSsid_) {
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

bool NetManager::uplinkUp() {
  if (staConnected()) {
    return true;
  }
#if C5LINK_ENABLED && UPLINK_VIA_C5
  proto_ipinfo_t info{};
  if (C5Link::instance().ipInfo(&info) && info.ip != 0) {
    return true;
  }
#endif
  return false;
}

String NetManager::staSsid() { return staConnected() ? WiFi.SSID() : String(); }

String NetManager::staIp() { return staConnected() ? WiFi.localIP().toString() : String(); }

int32_t NetManager::staRssi() { return staConnected() ? WiFi.RSSI() : 0; }

uint8_t NetManager::staChannel() {
  // WiFi.channel() reports the interface that is up; with AP_STA on one radio
  // both share it, so this is the station's channel whenever the station is up.
  return staConnected() ? static_cast<uint8_t>(WiFi.channel()) : 0;
}

const char* NetManager::staStateText() const {
  if (apOnly_) return "ap-only";
  switch (state_) {
    case kConnecting: return "connecting";
    case kConnected: return "connected";
    case kFailed: return "failed";
    case kIdle:
    default: return "idle";
  }
}

String NetManager::scanJson() {
  if (C5_UPLINK_ONLY && apOnly_) return F("[]");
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
