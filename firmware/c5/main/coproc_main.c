// ESP32-C5 network coprocessor: firmware entry point.
//
// Boot order matters here. The SDIO link comes up first so the S3 can see the
// chip immediately after a hardware reset, then NVS and Wi-Fi, because a Wi-Fi
// init failure must not leave the link dead (the S3 would conclude the chip is
// broken and reset it in a loop).

#include <string.h>

#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "net_sta.h"
#include "proto_codec.h"
#include "sdio_link.h"

static const char* TAG = "coproc";

#define DISPATCH_TASK_STACK 5120
#define DISPATCH_TASK_PRIO  8
#define HEARTBEAT_MS        500

// Scratch buffers live in DMA capable memory because sdio_slave_send_queue hands
// the pointer straight to the DMA engine.
static DMA_ATTR uint8_t s_tx_scratch[PROTO_MAX_FRAME + 4];
static DMA_ATTR uint8_t s_evt_scratch[PROTO_MAX_FRAME + 4];

static uint16_t s_seq;

static uint16_t next_seq(void) {
    ++s_seq;
    if (s_seq == 0) s_seq = 1;  // 0 is reserved for fire-and-forget events
    return s_seq;
}

static void send_event(uint8_t type, const void* payload, size_t len) {
    link_send_msg(s_evt_scratch, sizeof(s_evt_scratch), type, 0, payload, len, 50);
}

static void send_ack(uint16_t seq, uint8_t status, uint16_t detail) {
    proto_ack_t ack = {.status = status, .reserved = 0, .detail = detail};
    link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_ACK, seq, &ack, sizeof(ack), 100);
}

static void send_state_event(void) {
    proto_sta_state_t st;
    net_sta_state(&st);
    send_event(PROTO_MSG_EVT_STATE, &st, sizeof(st));
}

// Called by net_sta on every Wi-Fi state transition. It runs in the event task
// context, so it must stay bounded; a 50 ms queue wait covers a momentarily full
// send queue without stalling the Wi-Fi stack.
static void on_sta_change(void) { send_state_event(); }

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
    send_event(PROTO_MSG_RESET_NOTICE, NULL, 0);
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

    if (req.ssid_len == 0 || req.ssid_len > 32 || req.pass_len > 64) {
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
    st.link_errors = lc.bad_frames;
    link_send_msg(s_tx_scratch, sizeof(s_tx_scratch), PROTO_MSG_CMD_STATS, seq, &st, sizeof(st),
                  100);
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
            // The forwarding layer is built on top of this transport; until it
            // lands, data frames are acknowledged as unsupported rather than
            // silently dropped, so the host can tell the difference between a
            // broken link and a missing feature.
            send_ack(frame->seq, PROTO_ERR_UNSUPPORTED, 0);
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

    err = net_sta_init(on_sta_change);
    if (err != ESP_OK) {
        // A radio that failed to init still leaves the protocol alive, so the S3
        // can report "coprocessor present, no Wi-Fi" instead of a dead link.
        ESP_LOGE(TAG, "Wi-Fi station init failed: %s", esp_err_to_name(err));
    }

    xTaskCreate(dispatch_task, "dispatch", DISPATCH_TASK_STACK, NULL, DISPATCH_TASK_PRIO, NULL);

    // Heartbeats are driven from here rather than from a timer callback so the
    // 500 ms cadence stays visible in the task list.
    for (;;) {
        if (link_host_ready()) {
            proto_ack_t ack = {.status = PROTO_OK, .reserved = 0, .detail = 0};
            link_send_msg(s_evt_scratch, sizeof(s_evt_scratch), PROTO_MSG_HEARTBEAT, 0, &ack,
                          sizeof(ack), 20);
        }
        vTaskDelay(pdMS_TO_TICKS(HEARTBEAT_MS));
    }
}
