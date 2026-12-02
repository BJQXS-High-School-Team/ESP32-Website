#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "AgentSession.h"
#include "AgentTools.h"
#include "CaptureLog.h"
#include "ChatStore.h"
#include "Config.h"
#include "ConfigPage.h"
#include "CaptureDns.h"
#include "HttpPortal.h"
#include "NetManager.h"
#include "NaptState.h"
#include "DuelRoom.h"
#include "ImageStore.h"
#include "Ota.h"
#include "PageStore.h"
#include "RelayGateway.h"
#include "SelfTest.h"
#include "TftUi.h"
#include "TlsPortal.h"
#include "TlsSniffer.h"
#include "TouchInput.h"
#include "WebProxy.h"

#if CAPTURE_NAPT
#include "esp_netif.h"
#include "lwip/lwip_napt.h"
#endif

// ---------------------------------------------------------------------------
// IFLYTEK TRACE
//
// soft AP (192.168.4.1) -> wildcard DNS -> :443 ClientHello sniff -> self-signed
// TLS portal -> capture log -> 320x240 TFT console.
//
// The three network services live on core 0, the display and touch handling on
// core 1 (Arduino's loop task). NetManager owns the radio: the AP the clients
// join, plus an optional STA uplink configured from www.iflytek.com (which this
// device intercepts and serves as its own setup page).
// ---------------------------------------------------------------------------

namespace {

CaptureLog gLog;
DnsServer gDns;
HttpPortal gHttp;
TlsPortal gTls;
TlsSniffer gSniffer;
TouchInput gTouch;
TftUi gUi;

void taskDns(void*) {
  for (;;) {
    gDns.poll();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void taskHttp(void*) {
  for (;;) {
    gHttp.poll();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void taskTls(void*) {
  for (;;) {
    gSniffer.poll();
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

#if CAPTURE_NAPT
// lwIP is built with IP_FORWARD + IPV4_NAPT in the esp32-s3-napt env, so the AP
// subnet can be routed onto the uplink: clients browse for real and the board
// stops being a TCP relay. Only the iflytek names still land here.
// ESP-IDF 4.4 exposes NAPT straight from lwIP (esp_netif_napt_enable() is 5.x).
esp_netif_t* apNetif() {
  esp_netif_t* ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (ap != nullptr) {
    return ap;
  }
  // Arduino-as-component has been seen to key the soft AP netif differently, so
  // fall back to "the netif that owns the soft AP address".
  const IPAddress want = WiFi.softAPIP();
  esp_netif_t* it = nullptr;
  while ((it = esp_netif_next(it)) != nullptr) {
    esp_netif_ip_info_t info = {};
    if (esp_netif_get_ip_info(it, &info) == ESP_OK && info.ip.addr != 0 &&
        IPAddress(info.ip.addr) == want) {
      return it;
    }
  }
  return nullptr;
}

bool startNapt() {
  esp_netif_t* ap = apNetif();
  esp_netif_ip_info_t info = {};
  if (ap == nullptr || esp_netif_get_ip_info(ap, &info) != ESP_OK || info.ip.addr == 0) {
    return false;
  }
  const bool wasUp = NaptState::enabled();
  ip_napt_enable(info.ip.addr, 1);
  NaptState::setEnabled(true);
  if (!wasUp) {
    Serial.printf("[napt] routing %s/<mask %s> -> uplink is on (lwIP NAT, no relay)\n",
                  IPAddress(info.ip.addr).toString().c_str(),
                  IPAddress(info.netmask.addr).toString().c_str());
  }
  return true;
}
#endif

void taskNet(void*) {
#if CAPTURE_NAPT
  bool naptUp = false;
#endif
  for (;;) {
    gNet.poll();
#if CAPTURE_NAPT
    // Enabling NAPT early is fine, but the uplink may only come up later (the
    // user picks a network on /setup) — re-arm it once the STA is really up.
    if (!naptUp && gNet.staConnected() && startNapt()) {
      naptUp = true;
    }
#endif
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1200);  // native USB CDC needs a moment to enumerate after reset
  Serial.println();
  Serial.println("[boot] IFLYTEK TRACE - ESP32-S3 DNS hijack console");

  gLog.begin();
  gChat.begin();
  PageStore::begin();
  ImageStore::begin();
  AgentSession::begin();
  DuelRoom::begin();
  // The proxy's prefetch worker lives in its own task so the portal never waits
  // for a background fetch.
  WebProxy::begin();
  gUi.begin(&gLog, &gTouch);
  gTouch.begin();
  // The agent tools read the same log/net/ui the portals use.
  AgentTools::begin(&gLog, &gNet, &gUi);

  // ------------------------------- radio -----------------------------------
  gNet.begin();
  Serial.printf("[ap] dhcp hands out dns=%s (default), portal " SITE_ORIGIN "/setup\n",
                WiFi.softAPIP().toString().c_str());

#if CAPTURE_NAPT
  if (!startNapt()) {
    Serial.println("[napt] AP netif not ready yet - routing arms with the first uplink");
  }
#endif

  setenv("TZ", "CST-8", 1);
  tzset();

  // ------------------------------ services ---------------------------------
  gDns.begin(&gLog);
  gHttp.begin(&gLog, &gNet, String(AP_SSID));
  if (CAPTURE_TLS_PORTAL) {
    if (!gTls.begin(&gLog, &gNet, String(AP_SSID))) {
      Serial.println("[tls] portal unavailable, SNI sniffing only");
    }
  }
  gSniffer.begin(&gLog, &gHttp, &gTls);
  RelayGateway::begin(&gLog);

  xTaskCreatePinnedToCore(taskDns, "dns", 6144, nullptr, 4, nullptr, 0);
  // The HTTP task also runs the /api/ai TLS client, so it needs mbedtls' stack.
  xTaskCreatePinnedToCore(taskHttp, "http", 20480, nullptr, 3, nullptr, 0);
  xTaskCreatePinnedToCore(taskTls, "tls", 20480, nullptr, 3, nullptr, 0);
  xTaskCreatePinnedToCore(taskNet, "net", 6144, nullptr, 2, nullptr, 0);

  selfTestStart();

  Serial.println("[boot] ready - join the AP and open any site");
}

void loop() {
  TouchEvent event;
  if (gTouch.poll(event)) {
    gUi.onTouch(event);
  }
  gUi.tick();
  // An OTA answer is already on the wire by the time this fires.
  if (Ota::rebootDue()) {
    Serial.println("[ota] rebooting into the freshly written slot");
    vTaskDelay(pdMS_TO_TICKS(200));
    ESP.restart();
  }
  vTaskDelay(pdMS_TO_TICKS(10));
}
