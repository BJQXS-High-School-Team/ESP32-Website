#include "AppMode.h"

#include <Preferences.h>
#include <StorageService.h>
#include <WiFi.h>
#include <esp_system.h>
#include <nvs_flash.h>

#if STORAGE_FLASH_ENABLED
#include <LittleFS.h>
#endif

#include <string.h>

#include "Config.h"

// `include/Config.h` 的 AP_IP_C / AP_IP_LAN_C 与 `protocol/mode_core.h` 的常量是
// 同一个数字的两次书写：一处喂给 `WiFi.softAPConfig()`，一处给纯 C 的模式判定
// （那段要能在宿主上编，不能拖进 Arduino 的头）。它们对不上的表现是"切了模式、
// 网段没变"——所以让它在编译期就停在这里，而不是等人在浏览器里发现。
static_assert(AP_IP_C == APP_MODE_AP_OCTET_HIJACK, "AP_IP_C and APP_MODE_AP_OCTET_HIJACK disagree");
static_assert(AP_IP_LAN_C == APP_MODE_AP_OCTET_LAN, "AP_IP_LAN_C and APP_MODE_AP_OCTET_LAN disagree");

namespace {

// Same namespace NetManager keeps the AP/STA settings in: one place to look, and
// `POST /api/wipe?nvs=1` already knows about it.
constexpr const char* kNamespace = "netcfg";
constexpr const char* kKeyMode = "mode";

app_mode_t gMode = APP_MODE_HIJACK;

// 挂起的动作：0 没有，1 只重启，2 清空存储后重启。为什么要有它：/api/mode
// 的响应得先写到 socket 上，而擦完盘那块 socket 也一起没了。
enum : uint8_t { kNothing = 0, kRestart = 1, kWipe = 2 };
uint8_t gPending = kNothing;
uint32_t gPendingAtMs = 0;
char gPendingWhy[48] = {0};

void schedule(uint8_t what, const char* why) {
  gPending = what;
  gPendingAtMs = millis() + 1000;
  snprintf(gPendingWhy, sizeof(gPendingWhy), "%s", why != nullptr ? why : "asked to");
}

}  // namespace

namespace AppMode {

void begin() {
  gMode = APP_MODE_HIJACK;
  Preferences prefs;
  if (prefs.begin(kNamespace, true)) {
    const String stored = prefs.getString(kKeyMode, "");
    prefs.end();
    app_mode_t parsed = APP_MODE_HIJACK;
    if (app_mode_parse(stored.c_str(), stored.length(), &parsed)) {
      gMode = parsed;
    } else if (stored.length() > 0) {
      // A value we do not understand is not a reason to change behaviour: the
      // factory mode is the one that works without a router.
      Serial.printf("[mode] NVS has mode=\"%s\", which is not a mode; staying hijack\n",
                    stored.c_str());
    }
  }
  Serial.printf("[mode] %s - %s\n", app_mode_text(gMode), app_mode_cn(gMode));
}

app_mode_t mode() { return gMode; }

const char* name() { return app_mode_text(gMode); }

const char* cn() { return app_mode_cn(gMode); }

bool set(app_mode_t m) {
  if (m != APP_MODE_LAN && m != APP_MODE_HIJACK) return false;
  const bool changed = m != gMode;
  gMode = m;

  Preferences prefs;
  bool ok = false;
  if (prefs.begin(kNamespace, false)) {
    ok = prefs.putString(kKeyMode, app_mode_text(m)) > 0;
    prefs.end();
  }
  if (!ok) Serial.println("[mode] could not save the mode to NVS; it lasts until reboot");
  if (changed) Serial.printf("[mode] %s - %s\n", app_mode_text(m), app_mode_cn(m));
  return ok;
}

bool setFromText(const String& text) {
  app_mode_t parsed = gMode;
  if (!app_mode_parse(text.c_str(), text.length(), &parsed)) return false;
  set(parsed);
  return true;
}

app_mode_t toggle() {
  set(app_mode_toggle(gMode));
  return gMode;
}

String origin() {
  if (!lan()) return String(SITE_ORIGIN);

  // A board on the home LAN answers on the address the router handed it. That
  // address can change after a reboot, which is why this is computed, not stored.
  if (WiFi.status() == WL_CONNECTED) {
    const IPAddress ip = WiFi.localIP();
    if (static_cast<uint32_t>(ip) != 0) return String("http://") + ip.toString();
  }
  // No uplink yet: the AP is the only way in, and it is on the LAN-mode octet.
  const uint8_t octet = app_mode_ap_octet(APP_MODE_LAN);
  return String("http://") + String(AP_IP_A) + "." + String(AP_IP_B) + "." + String(octet) + "." +
         String(AP_IP_D);
}

void wipeSoon(const char* why) { schedule(kWipe, why); }

void restartSoon(const char* why) { schedule(kRestart, why); }

void poll() {
  if (gPending == kNothing) return;
  if (static_cast<int32_t>(millis() - gPendingAtMs) < 0) return;

  const uint8_t what = gPending;
  gPending = kNothing;
  if (what == kWipe) {
    wipeAllAndRestart(gPendingWhy);
    return;  // 不会回来
  }
  Serial.printf("[mode] restarting (%s)\n", gPendingWhy);
  Serial.flush();
  delay(100);
  ESP.restart();
}

void wipeAllAndRestart(const char* why) {
  Serial.printf("[wipe] %s: erasing NVS and formatting LittleFS, then restarting\n",
                why != nullptr && why[0] != '\0' ? why : "asked to wipe");
  Serial.flush();

  // Order matters: unmount first, so the format does not fight the VFS, and
  // erase NVS last, because nvs_flash_erase() tears the NVS layer down on its
  // own and anything that touched NVS afterwards would fail.
#if STORAGE_FLASH_ENABLED
  LittleFS.end();
  const bool fsOk = LittleFS.format();
#else
  // The napt env does not mount a filesystem at all (STORAGE_FLASH_ENABLED is 0
  // in include/StorageService.h), so there is nothing to format here.
  const bool fsOk = true;
#endif
  const esp_err_t nvsErr = nvs_flash_erase();

  Serial.printf("[wipe] littlefs %s, nvs %s - rebooting into the factory state\n",
                fsOk ? "formatted" : "format FAILED", esp_err_to_name(nvsErr));
  Serial.flush();
  delay(200);
  ESP.restart();

  // ESP.restart() does not return; if it ever did, the board is no longer in a
  // state worth serving, so park here instead of running with half of it erased.
  for (;;) delay(1000);
}

}  // namespace AppMode
