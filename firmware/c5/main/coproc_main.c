// ESP32-C5 network coprocessor: firmware entry point.
//
// Boot order matters here. The SDIO link comes up first so the S3 can see the
// chip immediately after a hardware reset, then NVS and Wi-Fi, because a Wi-Fi
// init failure must not leave the link dead (the S3 would conclude the chip is
// broken and reset it in a loop).

#include <stdarg.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "net_sta.h"
#include "proto_codec.h"
#include "proto_data.h"
#include "sdio_link.h"
#include "tcp_relay.h"
#include "port_forward.h"
#include "uplink_netif.h"
#include "wiretest.h"
// 临时开关：1 时 app_main 只跑接线诊断，不建 SDIO 链路。查完改回 0。
#define C5_WIRETEST 0

static const char* TAG = "coproc";

#define DISPATCH_TASK_STACK 5120
#define DISPATCH_TASK_PRIO  8
#define HEARTBEAT_MS        500

// Scratch buffers live in DMA capable memory because sdio_slave_send_queue hands
// the pointer straight to the DMA engine.
static DMA_ATTR uint8_t s_tx_scratch[PROTO_MAX_FRAME + 4];
static DMA_ATTR uint8_t s_evt_scratch[PROTO_MAX_FRAME + 4];

// Data-path scratch. Separate from s_tx_scratch/s_evt_scratch because the two
// data directions run on different tasks and a shared buffer would be a race
// that only shows up under load.
#define PROTO_DATA_SCRATCH_SIZE (PROTO_DATA_HDR_LEN + PROTO_DATA_MAX_FRAG)
static DMA_ATTR uint8_t s_data_scratch[PROTO_DATA_SCRATCH_SIZE + 4];

// Encoder scratch for the network->S3 direction. link_send_msg encodes into the
// caller's buffer before copying into a DMA slot, so two tasks sharing one
// scratch buffer is a real race: the heartbeat loop owns s_evt_scratch and
// s_tx_scratch, and this one belongs to the Wi-Fi RX task.
static DMA_ATTR uint8_t s_down_scratch[PROTO_MAX_FRAME + 4];
static uint32_t s_data_bad;

// Declared here rather than next to the data path because handle_stats above
// reports its drop counters, and the data path itself sits below the command
// handlers it serves.
static proto_data_reasm_t s_uplink_reasm;

// A "rejoin what NVS holds" that arrived while restart_station() had the driver
// stopped cannot be applied at that instant (esp_wifi_set_config() answers
// ESP_ERR_WIFI_STATE between esp_wifi_stop() and esp_wifi_start()). The request is
// parked here and retried by the heartbeat loop instead of being answered with a
// failure the host has no way to act on - this is the recovery path, it must not
// depend on winning a race against our own radio restart. 0 means nothing parked.
static uint32_t s_reconnect_due_ms;


static void send_event(uint8_t type, const void* payload, size_t len) {
    link_send_msg(s_evt_scratch, sizeof(s_evt_scratch), type, 0, payload, len, 50);
}

static void send_ack(uint16_t seq, uint8_t status, uint16_t detail) {
    proto_ack_t ack = {.status = status, .reserved = 0, .detail = detail};
    link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_ACK, seq, &ack, sizeof(ack), 100);
}

// --- log forwarding ----------------------------------------------------------
//
// In the product this chip has no console: COM9 is a dev-only UART, and opening
// it asserts DTR/RTS and resets the chip, which is exactly what you do not want
// while chasing a fault. So the lines that matter ride to the S3 as EVT_LOG and
// land in the capture log beside everything else.
//
// --- BOOT button -------------------------------------------------------------
//
// The dev board's BOOT button is the only control this chip has, and the S3 owns
// the other one. Both do the same two things (switch the run mode / erase
// everything), because "hold the button on the board" should not depend on
// knowing which chip that button sits on.
//
// The pin is the assumption in this file: ESP32-C5 dev kits strap GPIO28 to
// BOOT, and nothing in this repository documents the wiring. With the internal
// pull-up, a board where the button is on a different pin simply reads a steady
// high here and the feature stays dormant - it cannot misfire.

#define BTN_GPIO            28
#define BTN_SAMPLE_MS       20
#define BTN_SHORT_MS        1200
#define BTN_LONG_MS         3000

static DMA_ATTR uint8_t s_btn_scratch[PROTO_MAX_FRAME + 4];

// One byte, same contract as PROTO_MSG_EVT_BTN on the S3: 0 = short, 1 = long.
static void send_button(uint8_t kind) {
    link_send_msg(s_btn_scratch, sizeof(s_btn_scratch), PROTO_MSG_EVT_BTN, 0, &kind, 1, 50);
}

static void button_task(void* arg) {
    (void)arg;
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BTN_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "boot button pin %d could not be configured", BTN_GPIO);
        vTaskDelete(NULL);
        return;
    }

    bool down = false;
    bool long_fired = false;
    TickType_t down_at = 0;
    for (;;) {
        const bool pressed = gpio_get_level((gpio_num_t)BTN_GPIO) == 0;
        const TickType_t now = xTaskGetTickCount();
        if (pressed && !down) {
            down = true;
            long_fired = false;
            down_at = now;
        } else if (!pressed && down) {
            down = false;
            const uint32_t held = (uint32_t)((now - down_at) * portTICK_PERIOD_MS);
            // A long press already reported itself; only a short one is left.
            if (!long_fired && held >= BTN_SHORT_MS) {
                ESP_LOGW(TAG, "boot button %u ms: switching the run mode", (unsigned)held);
                send_button(0);
            }
        } else if (pressed && !long_fired &&
                   (uint32_t)((now - down_at) * portTICK_PERIOD_MS) >= BTN_LONG_MS) {
            long_fired = true;
            ESP_LOGW(TAG, "boot button held: erasing everything");
            send_button(1);
        }
        vTaskDelay(pdMS_TO_TICKS(BTN_SAMPLE_MS));
    }
}

// Three rules keep that from becoming a liability: only warnings and errors
// travel (info lines are the ones that repeat, and the S3's capture log is a
// ring - a chatty coprocessor would push everything else out of it), at most
// LOG_FWD_PER_SEC lines per second, and never from inside the forwarder itself
// (sending can log, and a log that logs forever is a hang).

#define LOG_FWD_MAX         120
#define LOG_FWD_PER_SEC     4
#define LOG_FWD_LINE        192

static DMA_ATTR uint8_t s_log_scratch[PROTO_MAX_FRAME + 4];
static char s_log_line[LOG_FWD_LINE];
static volatile bool s_log_busy;
static uint32_t s_log_window_ms;
static int s_log_in_window;
static uint32_t s_log_forwarded;
static uint32_t s_log_quiet;  // dropped because it was an info line

// The console's original writer, kept so this hook can still print to UART.
// esp_log_set_vprintf REPLACES the writer rather than wrapping it, so a hook that
// only forwards to SDIO silences UART completely: COM7 showed the boot banner and
// then nothing at all, which is exactly how a field report loses its only witness.
static vprintf_like_t s_log_console;

static int log_forward_vprintf(const char* fmt, va_list args) {
    va_list copy;
    va_copy(copy, args);
    // Keep UART alive: the console writer must see every line, or the only
    // witness this chip has goes silent. Return value is the console's, so
    // callers still see the UART's byte count.
    if (s_log_console) {
        (void)s_log_console(fmt, copy);
    }
    va_end(copy);

    const int n = vsnprintf(s_log_line, sizeof(s_log_line), fmt, args);
    if (n <= 0 || s_log_busy) return n;
    if (!link_host_ready()) return n;

    // The default IDF format starts with the level character: "E (1234) tag: ...".
    // Info lines are the repeat offenders, so they stay on UART only.
    if (!((s_log_line[0] == 'E' || s_log_line[0] == 'W') && s_log_line[1] == ' ')) {
        s_log_quiet++;
        return n;
    }

    // Tick-based: esp_timer is not in this component's REQUIRES and a one-second
    // window does not need microsecond truth.
    const uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    if (now - s_log_window_ms >= 1000) {
        s_log_window_ms = now;
        s_log_in_window = 0;
    }
    if (s_log_in_window >= LOG_FWD_PER_SEC) return n;
    s_log_in_window++;

    size_t len = (size_t)n < LOG_FWD_LINE ? (size_t)n : LOG_FWD_LINE;
    while (len > 0 && (s_log_line[len - 1] == '\n' || s_log_line[len - 1] == '\r')) len--;
    if (len > LOG_FWD_MAX) len = LOG_FWD_MAX;

    s_log_busy = true;
    link_send_msg(s_log_scratch, sizeof(s_log_scratch), PROTO_MSG_EVT_LOG, 0, s_log_line, len, 20);
    s_log_busy = false;
    s_log_forwarded++;
    return n;
}

static void send_state_event(void) {
    proto_sta_state_t st;
    net_sta_state(&st);
    send_event(PROTO_MSG_EVT_STATE, &st, sizeof(st));
}

// Called by net_sta on every Wi-Fi state transition. It runs in the event task
// context, so it must stay bounded; a 50 ms queue wait covers a momentarily full
// send queue without stalling the Wi-Fi stack.
//
// The NAPT switch rides along here because it is only meaningful while there is
// a lease to translate to: enabling it earlier makes lwIP translate to an empty
// address, and leaving it on after a disconnect would translate to an address
// the radio no longer holds.
static void on_sta_change(void) {
    send_state_event();
    proto_sta_state_t st;
    net_sta_state(&st);
    uplink_netif_set_napt(st.state == PROTO_STA_PHASE_CONNECTED);
    // Reachability in the other direction: tcp/80 on the lease goes to the S3's
    // portal, so the board can be opened by IP from the same Wi-Fi. The lease
    // has to be in hand for that, which CONNECTED implies; 0 clears it.
    proto_ipinfo_t info;
    net_sta_ipinfo(&info);
    uplink_netif_set_portmap(st.state == PROTO_STA_PHASE_CONNECTED ? info.ip : 0);
}

// --- scan streaming -------------------------------------------------------

typedef struct {
    bool ok;
} scan_ctx_t;

static void scan_sink(const proto_scan_entry_t* entry, void* ctx) {
    (void)ctx;
    send_event(PROTO_MSG_EVT_SCAN, entry, sizeof(*entry));
}

// --- command dispatch -----------------------------------------------------

static void handle_hello(uint16_t seq, const uint8_t* payload, size_t len) {
    (void)payload;
    (void)len;
    // The host restarted or just reset us: everything it knew about the previous
    // session is stale, so re-announce the current state instead of leaving the
    // S3 with a blank screen.
    link_set_host_ready(true);
    ESP_LOGI(TAG, "host handshake, seq %u", (unsigned)seq);

    proto_ack_t ack = {.status = PROTO_OK, .reserved = 0, .detail = PROTO_VERSION};
    link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_ACK, seq, &ack, sizeof(ack), 100);
    // Once per boot, not on every HELLO. Sending it with every handshake put the
    // host back to HANDSHAKING microseconds after it reached READY, so its next tick
    // probed again: measured 2026-12-07, one handshake every 1.5 s for minutes, rx/tx
    // climbing, state never staying at ready.
    static bool announced = false;
    if (!announced) {
        announced = true;
        send_event(PROTO_MSG_RESET_NOTICE, NULL, 0);
    }
    send_state_event();
}

static void handle_scan(uint16_t seq) {
    // Scanning takes seconds and blocks the radio, so answer the command first
    // and stream results as events afterwards.
    send_ack(seq, PROTO_OK, 0);
    const int count = net_sta_scan(scan_sink, NULL);
    send_ack(seq, PROTO_OK, (uint16_t)count);
}

static void handle_connect(uint16_t seq, const uint8_t* payload, size_t len) {
    if (len < 4) {
        send_ack(seq, PROTO_ERR_INVAL, 0);
        return;
    }
    proto_connect_req_t req;
    memset(&req, 0, sizeof(req));
    const size_t copy = len < sizeof(req) ? len : sizeof(req);
    memcpy(&req, payload, copy);

    if (req.ssid_len == 0) {
        // "Rejoin what you already know": no credentials at all means the ones in
        // NVS. net_sta_autostart() is the same call app_main() makes at boot, so
        // there is one code path for both, and nothing has to remember the
        // passphrase to undo a wrong one.
        const esp_err_t back = net_sta_autostart();
        if (back == ESP_ERR_WIFI_STATE) {
            // See s_reconnect_due_ms: the driver was mid-restart. Answer OK (the
            // frame did arrive) and let the heartbeat loop finish the job.
            s_reconnect_due_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS) + 1200;
            ESP_LOGW(TAG, "reconnect deferred: the driver is restarting, retrying in 1.2 s");
            send_ack(seq, PROTO_OK, 0);
            return;
        }
        if (back != ESP_OK) {
            ESP_LOGW(TAG, "reconnect refused: nothing usable in nvs (%s)", esp_err_to_name(back));
        }
        send_ack(seq, back == ESP_OK ? PROTO_OK : PROTO_ERR_INVAL, (uint16_t)back);
        return;
    }
    if (req.ssid_len > PROTO_SSID_MAX || req.pass_len > PROTO_PASS_MAX ||
        (req.pass_len > 0 && req.pass_len < PROTO_PASS_MIN)) {
        // Same limits as c5link_send_connect() on the S3 and net_sta_connect()
        // below; saying which one broke saves a round trip through the host log.
        ESP_LOGW(TAG, "connect refused: ssid %u B (1..%d), pass %u B (0 or %d..%d)", req.ssid_len,
                 PROTO_SSID_MAX, req.pass_len, PROTO_PASS_MIN, PROTO_PASS_MAX);
        send_ack(seq, PROTO_ERR_INVAL, 0);
        return;
    }
    // SSID and password are copied byte for byte: an SSID is binary, not a C
    // string, and a trailing 0x00 is legal inside one.
    const esp_err_t err = net_sta_connect(req.ssid, req.ssid_len, req.pass, req.pass_len);
    send_ack(seq, err == ESP_OK ? PROTO_OK : PROTO_ERR_INTERNAL, (uint16_t)err);
}

static void handle_disconnect(uint16_t seq) {
    const esp_err_t err = net_sta_disconnect();
    send_ack(seq, err == ESP_OK ? PROTO_OK : PROTO_ERR_INTERNAL, (uint16_t)err);
}

static void handle_state(uint16_t seq) {
    proto_sta_state_t st;
    net_sta_state(&st);
    link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_CMD_STATE, seq, &st, sizeof(st),
                  100);
}

static void handle_ipinfo(uint16_t seq) {
    proto_ipinfo_t info;
    net_sta_ipinfo(&info);
    link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_CMD_IPINFO, seq, &info,
                  sizeof(info), 100);
}

static void handle_stats(uint16_t seq) {
    link_counters_t lc;
    link_get_counters(&lc);
    net_counters_t nc;
    net_sta_counters(&nc);

    proto_link_stats_t st;
    memset(&st, 0, sizeof(st));
    st.tx_frames = lc.tx_frames;
    st.rx_frames = lc.rx_frames;
    st.tx_bytes = lc.tx_bytes;
    st.rx_bytes = lc.rx_bytes;
    st.tx_dropped = lc.tx_dropped + nc.tx_dropped;
    st.rx_dropped = lc.rx_dropped + nc.rx_dropped;
    // Data-path failures folded into link_errors: the S3 shows one number for
    // "frames lost in transit", and the split is visible in the C5 log only,
    // which is where somebody debugging would be looking anyway.
    st.link_errors = lc.bad_frames + s_data_bad + (uint32_t)s_uplink_reasm.dropped_bad +
                     (uint32_t)s_uplink_reasm.dropped_timeout;
    link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_CMD_STATS, seq, &st, sizeof(st),
                  100);
}

// --- data path ------------------------------------------------------------
//
// Two directions, two very different contexts:
//
//   S3 -> network   arrives as PROTO_MSG_DATA on the dispatch task, one
//                   fragment at a time, and leaves through uplink_netif_input.
//   network -> S3   arrives on the Wi-Fi RX callback, gets fragmented here, and
//                   leaves as PROTO_MSG_DATA frames.
//
// Both share the packet-id counter so a trace on either side can be followed
// across the whole hop.

static uint16_t s_data_packet_id;

static uint16_t next_packet_id(void) {
    ++s_data_packet_id;
    if (s_data_packet_id == 0) s_data_packet_id = 1;  // 0 means "no packet"
    return s_data_packet_id;
}

// Emits one fragment as a PROTO_MSG_DATA frame. Runs on the Wi-Fi RX task for
// the network->S3 direction, so it must not block: a full send queue drops the
// fragment and the abort below tells the S3 to bin the half packet rather than
// wait out its timeout.
// Fragments the SDIO send queue refused, seen by emit_downlink_fragment and
// reported by the heartbeat (a drop here is the first sign the link is full).
static uint32_t s_down_drop;

static bool emit_downlink_fragment(void* ctx, const proto_data_hdr_t* hdr, const uint8_t* bytes,
                                   size_t len) {
    (void)ctx;
    // Header and fragment body sit contiguous in s_data_scratch, which belongs
    // to this direction alone; s_evt_scratch is only the encoder's staging area
    // inside link_send_msg, and the heartbeat loop owns s_tx_scratch.
    uint8_t* out = s_data_scratch;
    if (PROTO_DATA_HDR_LEN + len > PROTO_DATA_SCRATCH_SIZE) return false;
    memcpy(out, hdr, PROTO_DATA_HDR_LEN);
    if (len > 0) memcpy(out + PROTO_DATA_HDR_LEN, bytes, len);
    // No wait: this runs on the Wi-Fi receive task, and a full SDIO queue used to
    // park that task for 20 ms per fragment. A 45 KB upload is ~90 fragments, so
    // the radio went deaf for seconds and even ICMP to the coprocessor stopped
    // answering (2026-12-11). Dropping the fragment makes the host abandon one
    // packet and TCP retransmits it.
    const esp_err_t err = link_send_msg(s_down_scratch, sizeof(s_down_scratch), PROTO_MSG_DATA, 0,
                                        out, PROTO_DATA_HDR_LEN + len, 0);
    if (err != ESP_OK) {
        if (++s_down_drop <= 5 || s_down_drop % 64 == 0) {
            ESP_LOGW("c5data", "downlink dropped: %u B, link busy (%u so far)",
                     (unsigned)len, (unsigned)s_down_drop);
        }
    }
    return err == ESP_OK;
}

// Network -> S3. Called by net_sta's forwarder once the frame is out of the
// driver's buffer, so the pointer is safe to copy from and the Wi-Fi stack is
// already free.
//
// Also called from the private netif's output (uplink_netif.c) on the tcpip
// thread: with NAPT on, that is how a reply gets back to the S3.
void c5_send_uplink_frame(const uint8_t* frame, size_t len) {
    if (!link_host_ready()) return;  // nobody to send to; the S3 will re-handshake
    proto_data_fragment(next_packet_id(), frame, len, emit_downlink_fragment, NULL);
}

static void on_uplink_frame(const uint8_t* frame, size_t len) {
    c5_send_uplink_frame(frame, len);
}

// S3 -> network. `frame->data` holds the whole PROTO frame, so the payload has
// to be decoded out of it before the fragment header can be read.
static void handle_data(const link_frame_t* frame) {
    // A DATA frame that arrives and then goes nowhere is the expensive kind of
    // silence, so the arrival itself is counted. 2026-12-08: the S3 showed six
    // frames leaving its uplink netif while the radio counters never moved, and
    // there was no way to tell "never arrived" from "arrived, not reassembled".
    static uint32_t s_data_seen;
    if (++s_data_seen <= 5 || s_data_seen % 32 == 0) {
        ESP_LOGI("c5data", "data frame #%u: %u B", (unsigned)s_data_seen, (unsigned)frame->len);
    }
    const uint8_t* payload = NULL;
    size_t plen = 0;
    if (!proto_decode(frame->data, frame->len, NULL, NULL, &payload, &plen)) {
        if (++s_data_bad <= 5 || s_data_bad % 64 == 0) {
            ESP_LOGW("c5data", "uplink data: frame did not decode (len=%u, bad=%u)",
                     (unsigned)frame->len, (unsigned)s_data_bad);
        }
        return;
    }
    if (plen < PROTO_DATA_HDR_LEN) {
        if (++s_data_bad <= 5) {
            ESP_LOGW("c5data", "uplink data: payload too short (%u)", (unsigned)plen);
        }
        return;
    }
    proto_data_hdr_t hdr;
    memcpy(&hdr, payload, PROTO_DATA_HDR_LEN);

    const uint8_t* out = NULL;
    size_t out_len = 0;
    if (!proto_data_reasm_feed(&s_uplink_reasm, &hdr, payload + PROTO_DATA_HDR_LEN,
                               plen - PROTO_DATA_HDR_LEN, (uint32_t)(esp_log_timestamp()),
                               &out, &out_len)) {
        // Not an error: a multi-fragment frame is still being collected. Only
        // worry when the counter keeps climbing without a completed frame, which
        // is why the running total is printed.
        static uint32_t s_data_partial;
        if (++s_data_partial <= 5 || s_data_partial % 32 == 0) {
            ESP_LOGI("c5data", "fragment did not complete a frame (partial=%u, ok=%u)",
                     (unsigned)s_data_partial, (unsigned)s_uplink_reasm.packets_ok);
        }
        return;
    }
    // Complete frame: hand it to our own IP stack. The station's L2 transmit is
    // not used any more - an AP will not deliver a station's frame to somebody
    // else, which is why three different destination MACs all vanished on
    // 2026-12-08. Here the frame only has to reach lwIP: forwarding plus NAPT
    // makes it the C5's own traffic.
    const esp_err_t rx = uplink_netif_input(out, out_len);
    if (rx != ESP_OK) {
        static uint32_t fails;
        if (++fails <= 5 || fails % 64 == 0) {
            ESP_LOGW("c5data", "uplink data: lwIP refused %u B -> 0x%x (fails=%u)",
                     (unsigned)out_len, (unsigned)rx, (unsigned)fails);
        }
    } else {
        static uint32_t oks;
        if (++oks <= 5) {
            ESP_LOGI("c5data", "uplink data: %u B handed to lwIP (ok #%u)", (unsigned)out_len,
                     (unsigned)oks);
        }
    }
}

// Half-assembled packets from a peer that went away are useless and, worse,
// hold slots. Swept from the heartbeat loop.
static void expire_uplink_reasm(void) {
    proto_data_reasm_expire(&s_uplink_reasm, (uint32_t)esp_log_timestamp());
}

static void dispatch(const link_frame_t* frame) {
    switch (frame->type) {
        case PROTO_MSG_HELLO:
            handle_hello(frame->seq, NULL, 0);
            break;
        case PROTO_MSG_HEARTBEAT: {
            proto_ack_t ack = {.status = PROTO_OK, .reserved = 0, .detail = 0};
            link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_HEARTBEAT_ACK, frame->seq,
                          &ack, sizeof(ack), 20);
            break;
        }
        case PROTO_MSG_CMD_SCAN:
            handle_scan(frame->seq);
            break;
        case PROTO_MSG_CMD_CONNECT: {
            const uint8_t* payload = NULL;
            size_t plen = 0;
            proto_decode(frame->data, frame->len, NULL, NULL, &payload, &plen);
            handle_connect(frame->seq, payload, plen);
            break;
        }
        case PROTO_MSG_CMD_DISCONNECT:
            handle_disconnect(frame->seq);
            break;
        case PROTO_MSG_CMD_STATE:
            handle_state(frame->seq);
            break;
        case PROTO_MSG_CMD_IPINFO:
            handle_ipinfo(frame->seq);
            break;
        case PROTO_MSG_CMD_STATS:
            handle_stats(frame->seq);
            break;
        case PROTO_MSG_DATA:
            handle_data(frame);
            break;
        default:
            send_ack(frame->seq, PROTO_ERR_UNSUPPORTED, 0);
            break;
    }
}

static void dispatch_task(void* arg) {
    (void)arg;
    link_frame_t frame;
    for (;;) {
        if (xQueueReceive(link_rx_queue(), &frame, portMAX_DELAY) != pdTRUE) continue;
        dispatch(&frame);
    }
}

void app_main(void) {
    ESP_LOGI(TAG, "ESP32-C5 coprocessor booting");

#if C5_WIRETEST
    wiretest_run();  // 不返回
#endif

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    // Link first: the S3 polls it right after releasing the reset line.
    err = link_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SDIO link init failed: %s", esp_err_to_name(err));
    }

    // From here on the chip's own log lines also travel to the S3 (see
    // log_forward_vprintf). Installed after link_init so the boot lines that
    // explain a link failure still go to UART; the hook itself drops everything
    // until the host says hello.
    s_log_console = esp_log_set_vprintf(log_forward_vprintf);

    err = net_sta_init(on_sta_change);
    if (err != ESP_OK) {
        // A radio that failed to init still leaves the protocol alive, so the S3
        // can report "coprocessor present, no Wi-Fi" instead of a dead link.
        ESP_LOGE(TAG, "Wi-Fi station init failed: %s", esp_err_to_name(err));
    } else if (net_sta_autostart() == ESP_ERR_NOT_FOUND) {
        // Nothing in nvs: this chip stays off the air until the host configures
        // it, which is what the S3's setup page is for.
        ESP_LOGI(TAG, "no saved network, waiting for the host");
    }

    // After net_sta_init because the netif_add has to run on the tcpip thread,
    // and that thread is started by esp_netif_init() inside net_sta_init.
    err = uplink_netif_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "private netif failed: %s", esp_err_to_name(err));
    } else {
        // A lease can already be in hand (fast reconnect on a warm boot), in
        // which case the state change that would have enabled NAPT happened
        // before the netif existed.
        proto_sta_state_t st;
        net_sta_state(&st);
        uplink_netif_set_napt(st.state == PROTO_STA_PHASE_CONNECTED);
        proto_ipinfo_t info;
        net_sta_ipinfo(&info);
        uplink_netif_set_portmap(st.state == PROTO_STA_PHASE_CONNECTED ? info.ip : 0);
    }
    // The relay is what the S3 actually dials when a request has to leave
    // through this chip; forwarding packets instead needs the S3 to route an
    // off-subnet address into this netif, which its lwIP cannot do (see
    // tcp_relay.h).
    err = tcp_relay_start();
  err = port_forward_start();
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "port forward not started: %d", err);
  }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "relay failed: %s", esp_err_to_name(err));
    }
    // The reassembler has to be clean before the first fragment can arrive.
    proto_data_reasm_init(&s_uplink_reasm);
    net_sta_set_rx_cb(on_uplink_frame);

    xTaskCreate(dispatch_task, "dispatch", DISPATCH_TASK_STACK, NULL, DISPATCH_TASK_PRIO, NULL);

    // The button is polled, not interrupt driven: 20 ms of jitter on a human
    // finger is nothing, and an ISR would have to send over SDIO.
    xTaskCreate(button_task, "bootbtn", 3072, NULL, 4, NULL);

    // Heartbeats are driven from here rather than from a timer callback so the
    // 500 ms cadence stays visible in the task list.
    //
    // Not gated on link_host_ready(): that flag means "the host has said hello",
    // and the host cannot say hello until it has seen traffic from us. The SDIO
    // host side (vendor/essl) refuses to write a packet while the slave has no
    // send buffer outstanding, so waiting for a hello before speaking is a
    // deadlock - measured 2026-12-07: host read PKT_LEN as 0 forever, its first
    // write came back failed, and the link sat in "up but silent". Speaking first
    // costs one frame per 500 ms and breaks the cycle.
    for (;;) {
        proto_ack_t ack = {.status = PROTO_OK, .reserved = 0, .detail = 0};
        link_send_msg(s_evt_scratch, sizeof(s_evt_scratch), PROTO_MSG_HEARTBEAT, 0, &ack,
                      sizeof(ack), 20);
        expire_uplink_reasm();
        // A reconnect parked by handle_connect() while the driver was restarting.
        if (s_reconnect_due_ms != 0) {
            const uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
            if ((int32_t)(now_ms - s_reconnect_due_ms) >= 0) {
                s_reconnect_due_ms = 0;
                const esp_err_t back = net_sta_autostart();
                ESP_LOGW(TAG, "reconnect retry from the heartbeat: %s", esp_err_to_name(back));
                send_state_event();
            }
        }
        // A wedge looks exactly like a dead chip from the outside: the board
        // falls off the LAN, the UART goes quiet, and nothing says whether the
        // application is still running. One line every 10 s answers that, and
        // the heap numbers say whether it starved or merely stopped talking
        // (2026-12-12: a 25 KB PATCH to /api/appdata can take .63 off the air).
        static uint32_t beats;
        if ((++beats % (10000 / HEARTBEAT_MS)) == 0) {
            // tasks and fwd: a forward task that never reaches its cleanup holds
            // 5,120 bytes of stack plus a socket, and that is the only thing on
            // this chip big enough to explain 47 KB going missing in three
            // seconds (2026-12-12). If "tasks" climbs per request the leak is a
            // task; if only "fwd" climbs, the connection is stuck in its pump.
            int fwd_clients = 0;
            unsigned fwd_opened = 0, fwd_up = 0, fwd_down = 0;
            port_forward_stats(&fwd_clients, &fwd_opened, &fwd_up, &fwd_down);
            ESP_LOGI("c5stat",
                     "alive: heap %u, largest int %u, min %u, tasks %u, fwd %d/%u, "
                     "up %u, down %u, drops %u",
                     (unsigned)esp_get_free_heap_size(),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                     (unsigned)esp_get_minimum_free_heap_size(),
                     (unsigned)uxTaskGetNumberOfTasks(), fwd_clients, fwd_opened,
                     fwd_up, fwd_down, (unsigned)s_down_drop);
        }
        vTaskDelay(pdMS_TO_TICKS(HEARTBEAT_MS));
    }
}
