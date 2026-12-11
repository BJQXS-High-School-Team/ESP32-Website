#pragma once

#include <Arduino.h>
#include <IPAddress.h>

// Owns the radio: the soft AP the demo clients join, plus an optional upstream
// STA link that the config page fills in. The two coexist (WIFI_AP_STA), so the
// board itself can reach the internet (NTP, future OTA) while still serving the
// captive portal - the single 2.4 GHz radio time-slices between the two.
//
// Note on client internet access: the AP clients can only route through the
// board when lwIP NAT is compiled in. The stock Arduino-ESP32 prebuilt libraries
// ship with CONFIG_LWIP_IP_FORWARD disabled, so AP clients stay offline; the STA
// side is what gets connectivity. See README §12.
class NetManager {
 public:
  enum StaState : uint8_t { kIdle = 0, kConnecting, kConnected, kFailed };

  void begin();
  void poll();

  // Persists the credentials to NVS and (re)starts the STA link.
  bool saveSta(const String& ssid, const String& pass);
  void forgetSta();

  bool staConnected();
  // "Is there an upstream at all?" The station is one way; when the uplink
  // is handed to the C5 (UPLINK_VIA_C5) this chip keeps no station, so the
  // only evidence is the coprocessor lease. Callers that gate on "can this
  // board reach the internet" must ask this, not staConnected().
  bool uplinkUp();
  bool hasCredentials() const { return savedSsid_.length() > 0; }
  const String& savedSsid() const { return savedSsid_; }
  String staSsid();
  String staIp();
  int32_t staRssi();
  // The channel the station is actually on. Reported separately from apChannel()
  // because the monitor page shows which band carries the uplink, and the AP
  // channel says nothing about that.
  uint8_t staChannel();
  StaState staState() const { return state_; }
  const char* staStateText() const;
  // true = 这一轮开机 S3 没有开 STA，上行交给 C5。页面与 /api/status 用它解释
  // 为什么 sta.ip 是空的。
  bool apOnly() const { return apOnly_; }

  // Blocking scan (~1-3 s) formatted as a JSON array for the config page.
  String scanJson();

  // The access point the demo clients join. Two boards in one room would fight
  // over the same SSID and the same channel, so the factory name carries the
  // last two MAC bytes and the channel is derived from the MAC as well; /setup
  // can override both, and the override wins from then on (NVS).
  const String& apSsid() const { return apSsid_; }
  const String& apPass() const { return apPass_; }
  uint8_t apChannel() const { return apChannel_; }
  String factoryApSsid();
  bool saveAp(const String& ssid, const String& pass);
  void resetAp();

 private:
  void startSta();
  void loadPrefs();
  void storePrefs(const String& ssid, const String& pass);
  void startAp();
  void loadApPrefs();

  String savedSsid_;
  String savedPass_;
  String apSsid_;
  String apPass_;
  uint8_t apChannel_ = 0;  // filled by loadApPrefs() (MAC-derived, 1/6/11)
  StaState state_ = kIdle;
  uint32_t attemptAt_ = 0;
  uint8_t attempts_ = 0;
  bool ntpStarted_ = false;
  bool apOnly_ = false;
  // One-way: after the first fallback the station stays, because the C5
  // comes and goes and a moving address breaks every check mid-run.
  bool fellBack_ = false;
  uint32_t apOnlySince_ = 0;
};

extern NetManager gNet;
