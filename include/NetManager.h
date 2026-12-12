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

  // 热点可以关，也可以藏。关掉之后唯一的入口是上行那条链路：S3 自己的 STA
  // 地址，或者 C5 站号（它把 tcp/80 转给 SDIO 另一头的 S3，见
  // firmware/c5/main/port_forward.c）。藏起来只是信标里不带 SSID，手机要
  // 「添加隐藏网络」手输名字。两者都落 NVS，重启仍然生效。
  //
  // 关热点只在"上行确实在"的时候才算数：上行没起来就把入口关掉，板子会
  // 变成一块砖（要拆机按 BOOT 才能救），所以 poll() 会看着上行，断了就把
  // 热点开回来，回来了再关掉。
  bool apOn() const { return apOn_; }
  bool apHidden() const { return apHiddenWanted_; }
  bool apOffWanted() const { return apOffWanted_; }
  // false = 上行还没就绪，拒绝关（调用方回 409 把话说明白）。
  bool setApOff(bool off);
  bool setApHidden(bool hidden);
  // 现在该让人从哪个地址进：有 C5 租约就是 C5 的站号，否则是本机 STA。
  // 空串 = 两个都没有（热点关掉时页面要拿它显示"暂时不可达"）。
  String accessAddress();

 private:
  void startSta();
  void loadPrefs();
  void storePrefs(const String& ssid, const String& pass);
  void startAp();
  void loadApPrefs();
  // "Is there an address that can still reach this board?" Stricter than
  // uplinkUp(): the C5 has to be connected with a lease, not merely linked.
  bool uplinkReadyStrict();
  // True only when the entry the page would tell the user to open really works:
  // the C5's address has to answer tcp/80 through its forwarder. Turning the AP
  // off is gated on this, because after that the AP is the only way back in.
  bool uplinkHttpReachable();
  void applyApPower(bool on);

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
  // The stored wish and the state it is in right now are separate on purpose:
  // the wish survives an uplink outage, the state follows the uplink.
  bool apOffWanted_ = false;
  bool apHiddenWanted_ = false;
  bool apOn_ = false;
};

extern NetManager gNet;
