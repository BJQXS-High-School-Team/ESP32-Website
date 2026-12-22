#include "sta_egress.h"

#ifdef ESP_PLATFORM
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "C5Netif.h"
#include "nvs.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include <string.h>

namespace {
esp_netif_t* gNetif = nullptr;
bool gStarted = false;
uint32_t gLastAttempt = 0;
String gSsid, gPass, gLastError;
esp_event_handler_instance_t gIpHandler = nullptr;
esp_event_handler_instance_t gWifiHandler = nullptr;

void onIpEvent(void*, esp_event_base_t, int32_t id, void*) {
  if (id == IP_EVENT_STA_GOT_IP) c5netifInstance().claimDefaultRoute();
}
void onWifiEvent(void*, esp_event_base_t, int32_t id, void*) {
  if (id == WIFI_EVENT_STA_DISCONNECTED) c5netifInstance().claimDefaultRoute();
}

bool validSsid(const String& s) {
  if (s.isEmpty() || s.length() > 32) return false;
  for (const char* p = s.c_str(); *p; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c < 0x20 || c == 0x7f) return false;
  }
  return true;
}

bool validPassword(const String& s) {
  if (s.isEmpty()) return true;  // open network
  if (s.length() == 64) {
    for (const char* p = s.c_str(); *p; ++p) {
      if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')))
        return false;
    }
    return true;
  }
  if (s.length() < 8 || s.length() > 63) return false;
  for (const char* p = s.c_str(); *p; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c < 0x20 || c == 0x7f) return false;
  }
  return true;
}

String readKey(nvs_handle_t nv, const char* key) {
  size_t n = 0;
  if (nvs_get_str(nv, key, nullptr, &n) != ESP_OK || n == 0 || n > 128) return String();
  String v;
  v.resize(n);
  return nvs_get_str(nv, key, v.data(), &n) == ESP_OK ? v : String();
}
void loadSaved() {
  nvs_handle_t nv;
  if (nvs_open("sta_egress", NVS_READONLY, &nv) != ESP_OK) return;
  gSsid = readKey(nv, "ssid");
  gPass = readKey(nv, "pass");
  nvs_close(nv);
}
bool apply() {
  wifi_config_t cfg{};
  strlcpy(reinterpret_cast<char*>(cfg.sta.ssid), gSsid.c_str(), sizeof cfg.sta.ssid);
  strlcpy(reinterpret_cast<char*>(cfg.sta.password), gPass.c_str(), sizeof cfg.sta.password);
  cfg.sta.threshold.authmode = gPass.isEmpty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
  cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  gLastAttempt = millis();
  esp_err_t rc = esp_wifi_set_config(WIFI_IF_STA, &cfg);
  if (rc != ESP_OK) { gLastError = "无法写入 STA 配置"; return false; }
  rc = esp_wifi_connect();
  if (rc != ESP_OK) { gLastError = "STA 发起连接失败"; return false; }
  gLastError = "";
  return true;
}
}

void staEgressSetNetif(esp_netif_t* netif) {
  gNetif = netif;
  if (gNetif && !gIpHandler)
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onIpEvent, nullptr, &gIpHandler);
  if (gNetif && !gWifiHandler)
    esp_event_handler_instance_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, onWifiEvent, nullptr, &gWifiHandler);
}
void staEgressStart() {
  if (gStarted) return;
  gStarted = true;
  loadSaved();
  if (!gSsid.isEmpty() && gNetif) apply();
}
void staEgressTick() {
  if (!gNetif || gSsid.isEmpty()) return;
  if (staEgressReady(nullptr)) return;
  if (gLastAttempt && millis() - gLastAttempt < 15000) return;
  apply();
}
bool staEgressReady(uint32_t* ipBe) {
  if (!gNetif || !esp_netif_is_netif_up(gNetif)) return false;
  esp_netif_ip_info_t info{};
  if (esp_netif_get_ip_info(gNetif, &info) != ESP_OK || info.ip.addr == 0) return false;
  if (ipBe) *ipBe = info.ip.addr;
  return true;
}
bool staEgressDeviceName(char* name, size_t cap) {
  if (!name || cap < 8 || !gNetif || !staEgressReady(nullptr)) return false;
  // lwIP netif_find() expects the implementation name including its numeric
  // suffix ("st0", etc.), not only the registered two-byte prefix. The
  // esp-netif API formats exactly that name from the live lwIP interface.
  if (esp_netif_get_netif_impl_name(gNetif, name) != ESP_OK) return false;
  name[cap - 1] = '\0';
  return name[0] != '\0';
}
bool staEgressBindSocket(int fd) {
  if (fd < 0) return false;
  struct ifreq ifr{};
  if (!staEgressDeviceName(ifr.ifr_name, sizeof ifr.ifr_name)) return false;
  return setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof ifr) == 0;
}
bool staEgressConfigure(const String& ssid, const String& password, String* why) {
  if (!validSsid(ssid)) {
    if (why) *why = "SSID 必须为 1–32 个可打印字节";
    return false;
  }
  if (!validPassword(password)) {
    if (why) *why = "密码须为空（开放网络）、8–63 字节，或 64 位十六进制 PSK";
    return false;
  }
  nvs_handle_t nv;
  if (nvs_open("sta_egress", NVS_READWRITE, &nv) != ESP_OK) { if (why) *why = "NVS 打开失败"; return false; }
  esp_err_t rc = nvs_set_str(nv, "ssid", ssid.c_str());
  if (rc == ESP_OK) rc = password.isEmpty() ? nvs_erase_key(nv, "pass") : nvs_set_str(nv, "pass", password.c_str());
  if (rc == ESP_ERR_NVS_NOT_FOUND) rc = ESP_OK;
  if (rc == ESP_OK) rc = nvs_commit(nv);
  nvs_close(nv);
  if (rc != ESP_OK) { if (why) *why = "STA 配置写入 NVS 失败"; return false; }
  gSsid = ssid;
  gPass = password;
  gLastError = "";
  gLastAttempt = 0;
  esp_wifi_disconnect();
  c5netifInstance().claimDefaultRoute();
  if (!apply()) { if (why) *why = gLastError; return false; }
  return true;
}
bool staEgressForget() {
  nvs_handle_t nv;
  if (nvs_open("sta_egress", NVS_READWRITE, &nv) != ESP_OK) return false;
  nvs_erase_key(nv, "ssid");
  nvs_erase_key(nv, "pass");
  const esp_err_t rc = nvs_commit(nv);
  nvs_close(nv);
  if (rc != ESP_OK) return false;
  gSsid = ""; gPass = ""; gLastError = ""; gLastAttempt = 0;
  esp_wifi_disconnect();
  c5netifInstance().claimDefaultRoute();
  return true;
}
String staEgressJson() {
  String out = F("{\"configured\":");
  out += gSsid.isEmpty() ? "false" : "true";
  out += F(",\"connected\":");
  const bool ready = staEgressReady(nullptr);
  out += ready ? "true" : "false";
  out += F(",\"ssid\":\"");
  // SSID is at most 32 bytes; escape quotes and backslashes for JSON.
  for (const char* p = gSsid.c_str(); *p; ++p) {
    if (*p == '"' || *p == '\\') out += '\\';
    out += *p;
  }
  out += F("\",\"ip\":\"");
  if (ready) {
    uint32_t be = 0;
    staEgressReady(&be);
    in_addr a{};
    a.s_addr = be;
    char b[INET_ADDRSTRLEN]{};
    if (inet_ntop(AF_INET, &a, b, sizeof b)) out += b;
  }
  out += F("\",\"message\":\"");
  out += gLastError;
  out += F("\"}");
  return out;
}
#endif  // ESP_PLATFORM
