// Upstream station link owned by the C5.
//
// This is the piece that makes the dual-radio architecture real: the C5 owns the
// only uplink radio, the S3 keeps its own AP radio. Band mode is left at AUTO so
// a 5 GHz AP is joined on 5 GHz and a 2.4 GHz AP on 2.4 GHz without a rebuild.

#include "net_sta.h"
#include <nvs.h>

// Where the station remembers the last network it joined.
static const char* const kStaNamespace = "netsta";

// Defined further down; the connect handler is the only caller that matters.
static void sta_save(const char* ssid, const char* pass);

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_private/wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "proto_codec.h"  // PROTO_SSID_MAX / PROTO_PASS_MIN / PROTO_PASS_MAX

static const char* TAG = "net_sta";

// No connect timeout here: esp_wifi_connect() reports through the event handler
// and IDF owns the retry timing (a local 15 s constant was measured once and never
// read, so it is gone rather than left as a second, wrong source of truth).
#define STA_RETRY_BASE_MS     2000
#define STA_RETRY_MAX_MS      8000

static esp_netif_t* s_netif;
static sta_event_cb_t s_on_change;
static proto_sta_phase_t s_state = PROTO_STA_PHASE_IDLE;
static char s_ssid[33];
static char s_pass[65];
static SemaphoreHandle_t s_lock;
static int s_retry;
static bool s_radio_tuned;  // the radio policy has been applied once
static int s_retry_ms = STA_RETRY_BASE_MS;
// Driver restarts since the last successful association.
static uint8_t s_restarts;
// Consecutive NO_AP_FOUND events (reason 201), and when the chip was last
// restarted because of them.
static uint8_t s_noap;
static esp_timer_handle_t s_retry_timer;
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


static esp_err_t rx_start(void);

// How many four-way handshakes in a row the AP has timed out.
static uint8_t s_handshake_fails;

// The 400 ms between "command acknowledged" and "radio re-tuned".
static esp_timer_handle_t s_connect_timer;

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

// Runs in the esp_timer task, so it may take the driver's mutex; the wifi event
// task must not block. This is the only caller of esp_wifi_connect() after a drop.
// Forward declaration: the radio policy is applied again after a restart.
static void apply_radio_policy(void);

// The driver can wedge after an attempt at a network that is not there: it keeps
// answering `esp_wifi_connect()` with ESP_OK but every scan comes back empty and
// the event says `reason 201` (NO_AP_FOUND). stop()/start() is the only reliable
// way back -- it re-arms the radio and STA_START reconnects for us.
static void restart_station(void) {
    // No amount of failing to join is worth rebooting for. Two restarts of the
    // driver, then back off and keep trying: ESP32-C5 self-restarts cost ~15 s of
    // downtime each and kill every request in flight behind the relay, which is
    // far worse than a link that limps. (2026-12-11: the board was restarting the
    // coprocessor every three minutes under load and clients saw 3-minute hang.)
    ++s_restarts;
    ESP_LOGW(TAG, "radio looks wedged, restarting the station (%u)", s_restarts);
    esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(30));
    // stop() tore the radio down, so the policy has to be applied again -- that
    // is what the guard in apply_radio_policy() is being cleared for.
    s_radio_tuned = false;
    apply_radio_policy();
    const esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) ESP_LOGE(TAG, "restart failed: %s", esp_err_to_name(err));
}

static void retry_cb(void* arg) {
    (void)arg;
    if (s_ssid[0] == '\0') return;
    ++s_connect_attempts;
    ESP_LOGW(TAG, "retry: connecting to \"%s\" again", s_ssid);
    set_state(PROTO_STA_PHASE_CONNECTING);
    if (s_retry >= 3) {
        s_retry = 0;
        s_retry_ms = STA_RETRY_BASE_MS;
        if (s_retry_timer != NULL) esp_timer_stop(s_retry_timer);
        restart_station();
        return;
    }
    // Three handshake timeouts in a row used to trade in a new station address
    // right here. Don't: the locally administered address is exactly what this
    // router refuses - it associates it and then deauthenticates. Retrying with
    // the factory address is the only thing that ever worked.
    if (s_handshake_fails >= 3) {
        ESP_LOGW(TAG, "handshake timed out %u times in a row", (unsigned)s_handshake_fails);
        s_handshake_fails = 0;
    }
    esp_wifi_connect();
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
        const wifi_event_sta_disconnected_t* const info =
            (const wifi_event_sta_disconnected_t*)data;
        s_rssi = 0;
        s_channel = 0;
        s_band = 0;
        // The BSSID we cached belongs to the AP we are leaving, so the next
        // association has to look it up again.
            if (s_ssid[0] == '\0') {
            set_state(PROTO_STA_PHASE_IDLE);
            return;
        }
        // One line, because the log forwarding budget is two lines a second and the
        // driver spends all of it on its own `wifi:` warnings for the same drop.
        // The reason code is the only clue to *why*: 15 means the four-way
        // handshake timed out (wrong password, or a WPA3 AP), 200 a beacon timeout
        // (out of range), 3 the AP kicking us deliberately.
        const int reason = info->reason;
        // 15 is the four-way handshake timing out. Three in a row and the
                if (reason == 15 && s_handshake_fails < 200) ++s_handshake_fails;
        if (reason == 201) {
            // The scan list can come back empty with the AP right there, and the
            // driver answers esp_wifi_connect() with ESP_OK while nothing happens.
            // The cure is restart_station() (see retry_cb), not a chip restart.
            if (++s_noap == 4) {
                ESP_LOGE(TAG, "no AP four times in a row - restarting the radio, not the chip");
            }
        } else {
            s_noap = 0;
        }
        ++s_retry;
        ++s_connect_failures;
        set_state(PROTO_STA_PHASE_CONNECTING);
        int delay_ms = 0;
        if (s_retry_timer != NULL) {
            esp_timer_stop(s_retry_timer);
            delay_ms = s_retry_ms;
            esp_timer_start_once(s_retry_timer, (uint64_t)s_retry_ms * 1000);
            s_retry_ms *= 2;
            if (s_retry_ms > STA_RETRY_MAX_MS) s_retry_ms = STA_RETRY_MAX_MS;
        }
        ESP_LOGW(TAG, "disconnected, reason %d, retry %d in %d ms", reason, s_retry, delay_ms);
        return;
    }

    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_handshake_fails = 0;
        s_retry = 0;
        s_retry_ms = STA_RETRY_BASE_MS;
        s_restarts = 0;
        s_noap = 0;
        if (s_retry_timer != NULL) esp_timer_stop(s_retry_timer);
        // The pair works: this is the only place it is written down. Saving it in
        // net_sta_connect() meant a wrong or empty password overwrote the good
        // copy, and the next boot could only repeat the bad one.
        sta_save(s_ssid, s_pass);
        refresh_ap_info();
        ESP_LOGI(TAG, "got ip, rssi %d, channel %d (%s)", s_rssi, s_channel,
                 s_band ? "5 GHz" : "2.4 GHz");
        set_state(PROTO_STA_PHASE_CONNECTED);
        return;
    }
}

// The radio work -- everything that can block -- lives in this task, never in
// the esp_timer service: retry_cb() also runs there, and blocking it stops every
// future retry (that is how the station went quiet at 2026-12-11 16:33).
static SemaphoreHandle_t s_connect_sem;

static void connect_task(void* arg) {
    (void)arg;
    for (;;) {
        if (xSemaphoreTake(s_connect_sem, portMAX_DELAY) != pdTRUE) continue;
        if (s_ssid[0] == '\0') continue;
        // Reconnecting to the same SSID needs an explicit disconnect first,
        // otherwise esp_wifi_connect() is a no-op and the state machine stalls.
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(50));
        ++s_connect_attempts;
        set_state(PROTO_STA_PHASE_CONNECTING);
        const esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) ESP_LOGE(TAG, "connect failed: %s", esp_err_to_name(err));
    }
}

// Timer callback: signal only. Runs 400 ms after a connect command was
// acknowledged, which is enough for the response to leave over this station.
static void connect_now(void* arg) {
    (void)arg;
    if (s_connect_sem != NULL) xSemaphoreGive(s_connect_sem);
}

esp_err_t net_sta_init(sta_event_cb_t on_change) {
    s_on_change = on_change;
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) return ESP_ERR_NO_MEM;

    const esp_timer_create_args_t targs = {
        .callback = retry_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "sta_retry",
    };
    const esp_err_t terr = esp_timer_create(&targs, &s_retry_timer);
    if (terr != ESP_OK) return terr;

    const esp_timer_create_args_t cargs = {
        .callback = connect_now,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "sta_conn",
    };
    const esp_err_t cerr = esp_timer_create(&cargs, &s_connect_timer);
    if (cerr != ESP_OK) return cerr;

    if (s_connect_sem == NULL) s_connect_sem = xSemaphoreCreateBinary();
    if (s_connect_sem == NULL) return ESP_ERR_NO_MEM;
    if (xTaskCreate(connect_task, "sta_conn", 3072, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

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
    // Same regulatory domain as the S3. Without it the scan only reports the
    // channels the default domain knows, so the 5 GHz channel a venue uses can
    // be missing from the list the portal shows.
    err = esp_wifi_set_country_code("CN", true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "country code CN refused: %s", esp_err_to_name(err));
    }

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

// Credentials outlive a reset. Without this a reboot of the coprocessor silently
// takes it off the air: the station kept the SSID and password in RAM only, so
// the board's one reachable address (the C5's lease) disappeared until someone
// sent /api/c5/connect again - and once UPLINK_VIA_C5 is 1 there is no second
// path to send it over.
static void sta_save(const char* ssid, const char* pass) {
    nvs_handle_t h;
    if (nvs_open(kStaNamespace, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "nvs open failed, credentials will not survive a reset");
        return;
    }
    if (nvs_set_str(h, "ssid", ssid) != ESP_OK || nvs_set_str(h, "pass", pass) != ESP_OK ||
        nvs_commit(h) != ESP_OK) {
        ESP_LOGW(TAG, "nvs write failed, credentials will not survive a reset");
    }
    nvs_close(h);
}

static void sta_forget(void) {
    nvs_handle_t h;
    if (nvs_open(kStaNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, "ssid");
    nvs_erase_key(h, "pass");
    nvs_commit(h);
    nvs_close(h);
}

esp_err_t net_sta_autostart(void) {
    nvs_handle_t h;
    if (nvs_open(kStaNamespace, NVS_READONLY, &h) != ESP_OK) return ESP_ERR_NOT_FOUND;
    char ssid[PROTO_SSID_MAX + 1] = {0};
    char pass[PROTO_PASS_MAX + 1] = {0};
    size_t ssid_len = sizeof(ssid);
    size_t pass_len = sizeof(pass);
    const esp_err_t a = nvs_get_str(h, "ssid", ssid, &ssid_len);
    const esp_err_t b = nvs_get_str(h, "pass", pass, &pass_len);
    nvs_close(h);
    if (a != ESP_OK || ssid_len <= 1) return ESP_ERR_NOT_FOUND;
    ESP_LOGI(TAG, "rejoining \"%s\" from nvs", ssid);
    return net_sta_connect(ssid, ssid_len - 1, b == ESP_OK ? pass : "", b == ESP_OK ? pass_len - 1 : 0);
}

// Radio policy, applied once before the first connect.
//
// The access point in this lab is an 802.11ax router on 5 GHz ch36: the station
// associates cleanly (`assoc -> run`, rssi -49, S-MCS7) and then, three seconds
// later, goes `run -> init` with `reason 15` — the 4-way handshake timing out,
// over and over. That is the classic 11ax interop hang, and this relay only ever
// needs a few Mbps, so the station is capped at 11a/b/g/n. Power save goes off
// too: a sleepy station that misses the group-key update drops exactly this way.
//
// The first version of this function called esp_wifi_set_protocol(), which the
// driver refuses while the chip is in WIFI_BAND_MODE_AUTO (it wants the per-band
// call instead) — and the failure was only visible as one `E wifi:` line at
// boot, so for two rounds the "11n cap made no difference" finding was really
// "the cap was never applied": `E (1164) wifi:can not set wifi protocol under
// WiFi band mode WIFI_BAND_MODE_AUTO`. Both bands are set here because the C5
// picks the band at connect time.

static void apply_radio_policy(void) {
    if (s_radio_tuned) return;
    s_radio_tuned = true;

    esp_err_t ps = esp_wifi_set_ps(WIFI_PS_NONE);
    wifi_protocols_t protocols = {
        .ghz_2g = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N,
        .ghz_5g = WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N,
    };
    esp_err_t proto = esp_wifi_set_protocols(WIFI_IF_STA, &protocols);
    ESP_LOGW(TAG, "radio: ps=off(%s) protocol=11bgn/11an(%s)", esp_err_to_name(ps),
             esp_err_to_name(proto));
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

    // Deliberately not saved here: see the note on IP_EVENT_STA_GOT_IP.
    apply_radio_policy();

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set_config failed: %s", esp_err_to_name(err));
        return err;
    }

    // A retry scheduled by the credentials this call is replacing would fire a
    // second or two from now and disconnect the association we are about to make
    // (`wifi:sta is connected, disconnect before connecting to new ap` is what that
    // looked like on 2026-12-12, right after a heal). One command, one owner of the
    // radio.
    if (s_retry_timer != NULL) esp_timer_stop(s_retry_timer);

    // The radio is re-tuned 400 ms from now: this command arrived over the
    // station it is about to replace, and the response has to get out first.
    if (s_connect_timer != NULL) {
        esp_timer_stop(s_connect_timer);
        const esp_err_t serr = esp_timer_start_once(s_connect_timer, 400 * 1000);
        if (serr != ESP_OK) ESP_LOGE(TAG, "cannot schedule the connect: %s",
                                     esp_err_to_name(serr));
    } else {
        connect_now(NULL);
    }
    return ESP_OK;
}

esp_err_t net_sta_disconnect(void) {
    // Forgetting is the honest reading of "disconnect": a saved network that
    // comes back on the next reset is not disconnected.
    sta_forget();
    // Otherwise a retry that is already scheduled re-joins a minute later and the
    // "disconnect" did not disconnect anything.
    if (s_retry_timer != NULL) esp_timer_stop(s_retry_timer);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ssid[0] = '\0';
    s_pass[0] = '\0';
    s_retry = 0;
    s_retry_ms = STA_RETRY_BASE_MS;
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