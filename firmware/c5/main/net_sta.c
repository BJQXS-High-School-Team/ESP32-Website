// Upstream station link owned by the C5.
//
// This is the piece that makes the dual-radio architecture real: the C5 owns the
// only uplink radio, the S3 keeps its own AP radio. Band mode is left at AUTO so
// a 5 GHz AP is joined on 5 GHz and a 2.4 GHz AP on 2.4 GHz without a rebuild.

#include "net_sta.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_private/wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "proto_codec.h"  // PROTO_SSID_MAX / PROTO_PASS_MIN / PROTO_PASS_MAX

static const char* TAG = "net_sta";

#define STA_CONNECT_TIMEOUT_MS 15000
#define STA_MAX_RETRY          5

static esp_netif_t* s_netif;
static sta_event_cb_t s_on_change;
static proto_sta_phase_t s_state = PROTO_STA_PHASE_IDLE;
static char s_ssid[33];
static char s_pass[65];
static SemaphoreHandle_t s_lock;
static int s_retry;
static uint32_t s_connect_attempts;
static uint32_t s_connect_failures;
static net_counters_t s_counters;
static net_sta_rx_cb_t s_rx_cb;

// RSSI and channel of the association, cached because esp_wifi_sta_get_ap_info()
// is not callable from every context and the S3 polls state regularly.
static int8_t s_rssi;
static uint8_t s_channel;
static uint8_t s_band;
static uint8_t s_bssid[6];

// Cached addresses for the transparent proxy path; defined here because the
// disconnect handler has to invalidate them. See net_sta_transmit_frame().
static uint8_t s_peer_mac[6];
static bool s_peer_mac_ready;

static esp_err_t rx_start(void);

static void notify(void) {
    if (s_on_change) s_on_change();
}

static void set_state(proto_sta_phase_t state) {
    s_state = state;
    ESP_LOGI(TAG, "state -> %d", (int)state);
    notify();
}

// 1-13 is 2.4 GHz, 32 and up is 5 GHz on every regulatory domain that matters
// here. The C5 can only be on one band at a time, which is exactly why the S3
// keeps the access point.
static uint8_t band_from_channel(uint8_t channel) { return channel >= 32 ? 1 : 0; }

static void refresh_ap_info(void) {
    wifi_ap_record_t ap = {0};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        s_rssi = ap.rssi;
        s_channel = ap.primary;
        s_band = band_from_channel(ap.primary);
        memcpy(s_bssid, ap.bssid, sizeof(s_bssid));
    }
}

static void event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    (void)arg;
    (void)data;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_ssid[0] != '\0') {
            set_state(PROTO_STA_PHASE_CONNECTING);
            ++s_connect_attempts;
            esp_wifi_connect();
        }
        return;
    }

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_rssi = 0;
        s_channel = 0;
        s_band = 0;
        // The BSSID we cached belongs to the AP we are leaving, so the next
        // association has to look it up again.
        s_peer_mac_ready = false;
        if (s_ssid[0] == '\0') {
            set_state(PROTO_STA_PHASE_IDLE);
            return;
        }
        if (s_retry < STA_MAX_RETRY) {
            ++s_retry;
            ++s_connect_attempts;
            ESP_LOGW(TAG, "disconnected, retry %d/%d", s_retry, STA_MAX_RETRY);
            set_state(PROTO_STA_PHASE_CONNECTING);
            esp_wifi_connect();
        } else {
            ++s_connect_failures;
            ESP_LOGE(TAG, "giving up on \"%s\"", s_ssid);
            set_state(PROTO_STA_PHASE_FAILED);
        }
        return;
    }

    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_retry = 0;
        refresh_ap_info();
        ESP_LOGI(TAG, "got ip, rssi %d, channel %d (%s)", s_rssi, s_channel,
                 s_band ? "5 GHz" : "2.4 GHz");
        set_state(PROTO_STA_PHASE_CONNECTED);
        return;
    }
}

esp_err_t net_sta_init(sta_event_cb_t on_change) {
    s_on_change = on_change;
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) return ESP_ERR_NO_MEM;

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) return err;

    // The default event loop is created by app_main before this call; creating it
    // twice returns ESP_ERR_INVALID_STATE, which is not an error here.
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    if (s_netif == NULL) {
        s_netif = esp_netif_create_default_wifi_sta();
        if (s_netif == NULL) return ESP_ERR_NO_MEM;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) return err;

    esp_event_handler_instance_t inst;
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL,
                                              &inst);
    if (err != ESP_OK) return err;
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, NULL,
                                              &inst);
    if (err != ESP_OK) return err;

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) return err;

    // AUTO lets the chip pick 2.4 GHz or 5 GHz per association. The C5 is the
    // only 5 GHz radio on this board, so restricting it would throw away the
    // whole point of the architecture.
    err = esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "band mode AUTO refused: %s", esp_err_to_name(err));
    }

    err = esp_wifi_start();
    if (err != ESP_OK) return err;

    wifi_band_mode_t mode = WIFI_BAND_MODE_2G_ONLY;
    if (esp_wifi_get_band_mode(&mode) == ESP_OK) {
        ESP_LOGI(TAG, "band mode %d (3 = 2.4G+5G)", (int)mode);
    }

    // The receive direction has to be live before the first association,
    // otherwise the first inbound packet of every boot is lost - which looks
    // exactly like a broken data path during bring-up.
    err = rx_start();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "rx path unavailable: %s", esp_err_to_name(err));
    }
    return ESP_OK;
}

int net_sta_scan(void (*sink)(const proto_scan_entry_t* entry, void* ctx), void* ctx) {
    if (sink == NULL) return 0;

    wifi_scan_config_t scan = {0};
    scan.show_hidden = true;
    // ESP-IDF v5.5 dropped wifi_scan_config_t::max_scan_ap_num; the list size is
    // controlled by the caller's record buffer instead, which is what the 32-entry
    // cap below does. Keeping the cap in the caller also bounds the SDIO burst.

    esp_err_t err = esp_wifi_scan_start(&scan, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
        // A scan is refused while the station is connecting; report nothing
        // rather than a stale list.
        esp_wifi_clear_ap_list();
        return 0;
    }

    uint16_t found = 0;
    if (esp_wifi_scan_get_ap_num(&found) != ESP_OK || found == 0) {
        esp_wifi_clear_ap_list();
        return 0;
    }
    if (found > 32) found = 32;

    wifi_ap_record_t* records = calloc(found, sizeof(wifi_ap_record_t));
    if (records == NULL) {
        esp_wifi_clear_ap_list();
        return 0;
    }

    uint16_t count = found;
    if (esp_wifi_scan_get_ap_records(&count, records) != ESP_OK) {
        free(records);
        esp_wifi_clear_ap_list();
        return 0;
    }

    int emitted = 0;
    for (uint16_t i = 0; i < count; ++i) {
        if (records[i].ssid[0] == '\0') continue;
        proto_scan_entry_t entry;
        memset(&entry, 0, sizeof(entry));
        entry.rssi = records[i].rssi;
        entry.channel = records[i].primary;
        entry.band = band_from_channel(records[i].primary);
        entry.authmode = (uint8_t)records[i].authmode;
        size_t len = strnlen((const char*)records[i].ssid, 32);
        entry.ssid_len = (uint8_t)len;
        memcpy(entry.ssid, records[i].ssid, len);
        sink(&entry, ctx);
        ++emitted;
    }

    free(records);
    esp_wifi_clear_ap_list();
    ESP_LOGI(TAG, "scan reported %d of %d", emitted, (int)count);
    return emitted;
}

esp_err_t net_sta_connect(const char* ssid, size_t ssid_len, const char* pass, size_t pass_len) {
    // The limits live in proto_codec.h so that the host, the framing layer and
    // this function cannot drift apart: 1..32 B SSID, empty or 8..63 B pass.
    if (ssid == NULL || ssid_len == 0 || ssid_len > PROTO_SSID_MAX) return ESP_ERR_INVALID_ARG;
    if (pass_len > PROTO_PASS_MAX) return ESP_ERR_INVALID_ARG;
    if (pass_len > 0 && pass_len < PROTO_PASS_MIN) return ESP_ERR_INVALID_ARG;
    if (pass == NULL && pass_len > 0) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_ssid, ssid, ssid_len);
    s_ssid[ssid_len] = '\0';
    if (pass && pass_len) {
        memcpy(s_pass, pass, pass_len);
        s_pass[pass_len] = '\0';
    } else {
        s_pass[0] = '\0';
    }
    s_retry = 0;
    xSemaphoreGive(s_lock);

    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, s_ssid, ssid_len);
    memcpy(cfg.sta.password, s_pass, strlen(s_pass));
    // The original firmware had to drop the Arduino default of WPA2 down to
    // WPA-PSK so a WPA1 access point is not filtered out during the scan, and the
    // same reasoning applies to the ESP-IDF default. WPA2 and WPA3 still pass.
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA_PSK;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.pmf_cfg.required = false;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set_config failed: %s", esp_err_to_name(err));
        return err;
    }

    // Reconnecting to the same SSID needs an explicit disconnect first, otherwise
    // esp_wifi_connect() is a no-op and the state machine stalls.
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(50));

    ++s_connect_attempts;
    set_state(PROTO_STA_PHASE_CONNECTING);
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "connect failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t net_sta_disconnect(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ssid[0] = '\0';
    s_pass[0] = '\0';
    s_retry = 0;
    xSemaphoreGive(s_lock);
    esp_err_t err = esp_wifi_disconnect();
    s_rssi = 0;
    s_channel = 0;
    s_band = 0;
    set_state(PROTO_STA_PHASE_IDLE);
    return err;
}

void net_sta_state(proto_sta_state_t* out) {
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    out->state = (uint8_t)s_state;
    out->rssi = s_rssi;
    out->channel = s_channel;
    out->band = s_band;
    size_t len = strlen(s_ssid);
    if (len > 32) len = 32;
    out->ssid_len = (uint8_t)len;
    memcpy(out->ssid, s_ssid, len);
    memcpy(out->bssid, s_bssid, sizeof(out->bssid));
}

void net_sta_ipinfo(proto_ipinfo_t* out) {
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    if (s_state != PROTO_STA_PHASE_CONNECTED || s_netif == NULL) return;

    esp_netif_ip_info_t ip = {0};
    if (esp_netif_get_ip_info(s_netif, &ip) == ESP_OK) {
        out->ip = ip.ip.addr;
        out->netmask = ip.netmask.addr;
        out->gateway = ip.gw.addr;
    }

    esp_netif_dns_info_t dns = {0};
    if (esp_netif_get_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK) {
        out->dns_primary = dns.ip.u_addr.ip4.addr;
    }
    if (esp_netif_get_dns_info(s_netif, ESP_NETIF_DNS_BACKUP, &dns) == ESP_OK) {
        out->dns_secondary = dns.ip.u_addr.ip4.addr;
    }
}

void net_sta_counters(net_counters_t* out) {
    if (out == NULL) return;
    *out = s_counters;
    out->connect_attempts = s_connect_attempts;
    out->connect_failures = s_connect_failures;
}

// Hands one ethernet frame to the radio. The C5 is a station, not a bridge, so
// there is no ethernet netif to inject into: the frame goes out as a raw 802.11
// data frame sourced from our own station MAC, which is what a transparent
// proxy built on the station interface can do.
// The S3's netif has no ARP, so the ethernet header it builds cannot carry a
// usable source address. The radio will not send a frame whose source is not
// this station, so the address is stamped in here, once, at bring-up.
static uint8_t s_sta_mac[6];
static bool s_sta_mac_ready;

static void ensure_sta_mac(void) {
    if (s_sta_mac_ready) return;
    if (esp_wifi_get_mac(WIFI_IF_STA, s_sta_mac) == ESP_OK) s_sta_mac_ready = true;
}

// The destination address has to be one the AP will act on. Two attempts failed
// on 2026-12-08 before this line existed: an invented unicast address
// (02:C5:00:00:00:02) is not a station the AP knows, and the broadcast address
// makes the AP deliver to every station instead of routing it. Sending to the
// BSSID is the one address we know both exists and belongs to the box that can
// route for us: the AP receives it as traffic for itself, and since it is also
// the gateway on every network this board has been on, it forwards it to the
// wired side. That is exactly what a station-side proxy needs.
static void ensure_peer_mac(void) {
    if (s_peer_mac_ready) return;
    // esp_wifi_get_bssid() does not exist in the v5.5 C5 headers; the AP record
    // carries the BSSID and is also the call the state snapshot already uses.
    wifi_ap_record_t ap = {0};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        static const uint8_t zero[6] = {0};
        if (memcmp(ap.bssid, zero, sizeof(zero)) != 0) {
            memcpy(s_peer_mac, ap.bssid, sizeof(s_peer_mac));
            s_peer_mac_ready = true;
        }
    }
}

esp_err_t net_sta_transmit_frame(const uint8_t* frame, size_t len) {
    if (frame == NULL || len < 14) return ESP_ERR_INVALID_ARG;
    ensure_sta_mac();
    ensure_peer_mac();
    if (s_sta_mac_ready) {
        // Bytes 6..11 are the source address; the buffer is this link's scratch
        // space, so patching in place is what the caller expects.
        memcpy((uint8_t*)frame + 6, s_sta_mac, 6);
    }
    if (s_peer_mac_ready) {
        // Bytes 0..5 are the destination: the BSSID, see the comment above.
        memcpy((uint8_t*)frame, s_peer_mac, 6);
    }
    if (s_state != PROTO_STA_PHASE_CONNECTED) return ESP_ERR_INVALID_STATE;
    // Wired: the SDIO receive path delivers frames that must never be larger
    // than the 802.11 MTU plus the ethernet header.
    if (len > 1518) return ESP_ERR_INVALID_SIZE;

    esp_err_t err = esp_wifi_internal_tx(WIFI_IF_STA, (void*)frame, (uint16_t)len);
    if (err == ESP_OK) {
        ++s_counters.tx_frames;
        s_counters.tx_bytes += (uint32_t)len;
    } else {
        ++s_counters.tx_dropped;
    }
    return err;
}

// --- receive ---------------------------------------------------------------
//
// The callback below is the only way a frame reaches this firmware from the
// network: the C5 is a station, so everything that arrives for the S3's
// addresses is addressed to our own station MAC. esp_wifi_internal_reg_rxcb
// hands us exactly those frames, before the (absent) IP stack would see them.
//
// This runs in the Wi-Fi RX task. Everything expensive - fragmentation, the
// SDIO send - happens downstream on its own task; here we only memcpy into a
// staging buffer and notify. Doing the SDIO send inline would stall the Wi-Fi
// stack behind a 1 KiB DMA copy, which is how you turn a hiccup into a beacon
// timeout.
#define RX_STAGE_SIZE 1518
#define RX_STAGE_SLOTS 4

typedef struct {
    uint16_t len;
    uint8_t data[RX_STAGE_SIZE];
} rx_stage_slot_t;

static rx_stage_slot_t s_rx_stage[RX_STAGE_SLOTS];
static volatile uint32_t s_rx_stage_head;  // written by the Wi-Fi task
static volatile uint32_t s_rx_stage_tail;  // written by the forwarder
static TaskHandle_t s_rx_forward_task;

// The driver hands us a frame it owns; the contract (esp_private/wifi.h) is
// that the callback must not free it and must consume it before returning.
static esp_err_t net_rx_cb(void* buffer, uint16_t len, void* eb) {
    (void)eb;
    if (buffer == NULL || len < 14 || len > RX_STAGE_SIZE) {
        ++s_counters.rx_dropped;
        return ESP_OK;
    }
    const uint32_t head = s_rx_stage_head;
    if (head - s_rx_stage_tail >= RX_STAGE_SLOTS) {
        // The forwarder is behind. Dropping here is correct: TCP will
        // retransmit, and blocking the Wi-Fi task to avoid this drop would cost
        // beacon timing for a packet that will be resent anyway.
        ++s_counters.rx_dropped;
        return ESP_OK;
    }
    rx_stage_slot_t* slot = &s_rx_stage[head % RX_STAGE_SLOTS];
    slot->len = len;
    memcpy(slot->data, buffer, len);
    __sync_synchronize();
    s_rx_stage_head = head + 1;
    if (s_rx_forward_task != NULL) xTaskNotifyGive(s_rx_forward_task);
    return ESP_OK;
}

// Drains the staging ring into the frame callback. Runs at a lower priority than
// the Wi-Fi task so a burst of RX interrupts always wins.
static void rx_forward_task(void* arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        while (s_rx_stage_tail != s_rx_stage_head) {
            const uint32_t tail = s_rx_stage_tail;
            const rx_stage_slot_t* slot = &s_rx_stage[tail % RX_STAGE_SLOTS];
            const net_sta_rx_cb_t cb = s_rx_cb;
            if (cb != NULL) {
                cb(slot->data, slot->len);
                ++s_counters.rx_frames;
                s_counters.rx_bytes += slot->len;
            }
            __sync_synchronize();
            s_rx_stage_tail = tail + 1;
        }
    }
}

void net_sta_set_rx_cb(net_sta_rx_cb_t cb) { s_rx_cb = cb; }

// Called from net_sta_init once the radio exists. Registering the RX callback
// before the interface is up is fine and keeps the ordering obvious at boot.
static esp_err_t rx_start(void) {
    esp_err_t err = esp_wifi_internal_reg_rxcb(WIFI_IF_STA, net_rx_cb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "reg rxcb: %s", esp_err_to_name(err));
        return err;
    }
    if (s_rx_forward_task == NULL) {
        BaseType_t ok = xTaskCreate(rx_forward_task, "net_rx_fwd", 4096, NULL, 7,
                                    &s_rx_forward_task);
        if (ok != pdPASS) {
            ESP_LOGE(TAG, "rx forward task");
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}