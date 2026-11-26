#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "CaptureLog.h"
#include "ChatStore.h"
#include "Config.h"
#include "ConfigPage.h"
#include "DnsServer.h"
#include "HttpPortal.h"
#include "NetManager.h"
#include "SelfTest.h"
#include "TftUi.h"
#include "TlsPortal.h"
#include "TlsSniffer.h"
#include "TouchInput.h"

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

void taskNet(void*) {
  for (;;) {
    gNet.poll();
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
  gUi.begin(&gLog, &gTouch);
  gTouch.begin();

  // ------------------------------- radio -----------------------------------
  gNet.begin();
  Serial.printf("[ap] dhcp hands out dns=%s (default), portal http://%s/setup\n",
                WiFi.softAPIP().toString().c_str(), WiFi.softAPIP().toString().c_str());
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

  xTaskCreatePinnedToCore(taskDns, "dns", 6144, nullptr, 4, nullptr, 0);
  // The HTTP task also runs the /api/ai TLS client, so it needs mbedtls' stack.
  xTaskCreatePinnedToCore(taskHttp, "http", 16384, nullptr, 3, nullptr, 0);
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
  vTaskDelay(pdMS_TO_TICKS(10));
}
