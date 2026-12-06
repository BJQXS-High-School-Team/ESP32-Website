#include "C5Link.h"

#include <driver/gpio.h>
#include <driver/sdmmc_host.h>
#include <esp_err.h>
#include <sdmmc_cmd.h>

// ESSL by relative path, not by -I order, and wrapped in extern "C" locally.
//
// Two separate traps, both worth a line of explanation:
//
// 1. The ESP32-S3 has no SDIO *slave* block, so neither shipped copy of the
//    driver has a usable SDIO backend: the Arduino package's prebuilt
//    libesp_serial_slave_link.a contains an empty essl_sdio.c.obj, and ESP-IDF
//    4.4.7 guards the whole of essl_sdio.c with #if SOC_SDIO_SLAVE_SUPPORTED.
//    The backend therefore comes from vendor/essl/, and the path has to be
//    spelled out here rather than placed on the -I list, because PlatformIO
//    applies the project's build_flags to the vendored ESP-IDF sources as well
//    and the 5.5 headers make the 4.4.7 component's essl.c stop compiling.
//
// 2. The 4.4.7 header carries no extern "C" guard (it is a C-only component and
//    older ESP-IDF did not bother). If this translation unit picks it up, the
//    references come out mangled - _Z16essl_send_packetP10essl_dev_tPKvjj - and
//    the linker cannot find them in the C archive. The body below is C names
//    only, and the wrapper is legal even where the header has a guard of its own.
extern "C" {
#include "../../vendor/essl/include/esp_serial_slave_link/essl.h"
#include "../../vendor/essl/include/esp_serial_slave_link/essl_sdio.h"
}

#include "EventBus.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "CaptureLog.h"

// The wire half of the C5 link.
//
// The interesting design choice here is the split: this file only moves byte
// strings and pulses a pin, while every decision (when to probe, when to give
// up, how far to back off) lives in protocol/c5link_core.c where a PC test can
// drive it. That is not tidiness for its own sake - a handshake bug that only
// shows up when the C5 reboots mid-session is close to impossible to debug with
// a scope, and trivial to reproduce with a fake clock.
//
// SDMMC host, not SPI: the C5's SDIO slave is fixed at 4-bit SD mode, and the
// S3 has a real SDMMC host. Using SPI mode would mean repurposing the slave as
// an SPI peripheral just to make the host side easier, and the ESP-IDF ESSL
// layer would not apply.

namespace {

// 40 MHz is the SDIO "high speed" ceiling and also the speed the C5 slave
// advertises; anything above it needs tuning per board and per wire length, so
// the Phase 1.8 sweep starts here rather than assuming it.
constexpr int kSdioFreqKhz = 40000;
// Time the C5 needs from reset release to its first SDIO transaction. Its
// bootloader runs before app_main, so this is boot time, not link time.
constexpr uint32_t kResetHoldMs = 20;
constexpr uint32_t kBootWaitMs = 1200;

// essl_send_packet() splits anything larger than the slave's receive buffer
// into several packets itself, so sends just need a bounded wait.
constexpr uint32_t kSendWaitMs = 100;
constexpr uint32_t kRecvWaitMs = 0;  // polled: never block the link task

}  // namespace

// --- bridge callbacks ------------------------------------------------------

int c5linkBridgeSend(void* ctx, const uint8_t* frame, size_t len) {
    return static_cast<C5Link*>(ctx)->rawSend(frame, len);
}
void c5linkBridgeReset(void* ctx) { static_cast<C5Link*>(ctx)->rawReset(); }
void c5linkBridgeState(void*, c5link_state_t from, c5link_state_t to) {
    // The link is the one thing on this board whose state changes without any
    // request causing it, so it is what the event bus is really for: the page
    // learns about a dropped uplink the moment it happens instead of up to five
    // seconds later when its timer fires.
    char payload[64];
    snprintf(payload, sizeof(payload), "{\"from\":\"%s\",\"to\":\"%s\"}",
             c5link_state_name(from), c5link_state_name(to));
    EventBus::publish(EVENT_TOPIC_LINK, payload, strlen(payload));
}
void c5linkBridgeEvent(void* ctx, const c5link_event_t* ev) {
    static_cast<C5Link*>(ctx)->handleEvent(ev);
}

C5Link& C5Link::instance() {
    static C5Link link;
    return link;
}

uint32_t C5Link::nowMs() { return static_cast<uint32_t>(millis()); }

void C5Link::logLine(const char* fmt, ...) {
    if (log_ == nullptr) return;
    char buf[160];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    log_->add(CAP_HTTP, String("c5link"), String("sdio"), 0, String(buf), 0);
}

// --- lifecycle -------------------------------------------------------------

void C5Link::begin(CaptureLog* log) {
    log_ = log;
    if (started_) {
        last_result_ = kAlreadyStarted;
        return;
    }

    // The C5 is held in reset until the S3 is ready for it: releasing it before
    // the SDMMC host exists would let it start announcing itself into a bus
    // nobody is sampling.
    if (PIN_C5_RESET >= 0) {
        pinMode(PIN_C5_RESET, OUTPUT);
        digitalWrite(PIN_C5_RESET, LOW);
    }

    last_result_ = tryStart();
    if (last_result_ == kOk) {
        started_ = true;
        c5link_ops_t ops{};
        ops.send = c5linkBridgeSend;
        ops.reset = c5linkBridgeReset;
        ops.on_state = c5linkBridgeState;
        ops.on_event = c5linkBridgeEvent;
        ops.ctx = this;
        c5link_init(&core_, &ops, nowMs());
        logLine("sdio host up, waiting for the C5");
    } else {
        // No C5 (or no wiring): the retry timer lets a board that was powered up
        // without the coprocessor recover once the part is fitted, instead of
        // needing a reflash or a manual reboot.
        next_retry_ms_ = nowMs() + 5000;
        // Log the first failure and any change of result code, not every retry:
        // an unwired bench retries forever, and 6 s of "tool result" noise buries
        // the agent lines the capture is being taken for. The counters in
        // /api/status still show it is still trying.
        if (last_result_ != logged_result_) {
            logged_result_ = last_result_;
            logLine("sdio host failed (%u), retry in 5 s", static_cast<unsigned>(last_result_));
        } else {
            ++quiet_retries_;
        }
    }
}

C5Link::BeginResult C5Link::tryStart() {
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.flags = SDMMC_HOST_FLAG_4BIT;
    host.max_freq_khz = kSdioFreqKhz;
    host.slot = SDMMC_HOST_SLOT_1;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = static_cast<gpio_num_t>(PIN_SDIO_CLK);
    slot.cmd = static_cast<gpio_num_t>(PIN_SDIO_CMD);
    slot.d0 = static_cast<gpio_num_t>(PIN_SDIO_D0);
    slot.d1 = static_cast<gpio_num_t>(PIN_SDIO_D1);
    slot.d2 = static_cast<gpio_num_t>(PIN_SDIO_D2);
    slot.d3 = static_cast<gpio_num_t>(PIN_SDIO_D3);
    slot.width = 4;
    // The C5 drives its side; the S3 must not fight it with a pull-up that the
    // SDIO slave's own driver already provides.
    slot.flags = 0;

    esp_err_t err = host.init();
    if (err != ESP_OK) {
        // sdmmc_host_init_slot() cannot succeed before the host controller
        // exists, and IDF deliberately does not call host.init() for you: the
        // driver struct carries the function pointer so the caller sequences
        // the two calls. Skipping it made every attempt answer
        // ESP_ERR_INVALID_STATE and the link never opened at all.
        logLine("sdmmc_host_init: %s", esp_err_to_name(err));
        return kHostInitFailed;
    }

    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err != ESP_OK) {
        logLine("sdmmc_host_init_slot: %s", esp_err_to_name(err));
        host.deinit();
        return kHostInitFailed;
    }

    // Release the C5 and let its bootloader finish before the first command.
    if (PIN_C5_RESET >= 0) {
        delay(kResetHoldMs);
        digitalWrite(PIN_C5_RESET, HIGH);
        delay(kBootWaitMs);
    }

    sdmmc_card_t* card = static_cast<sdmmc_card_t*>(calloc(1, sizeof(sdmmc_card_t)));
    if (card == nullptr) {
        host.deinit();
        return kCardInitFailed;
    }
    err = sdmmc_card_init(&host, card);
    if (err != ESP_OK) {
        logLine("sdmmc_card_init: %s", esp_err_to_name(err));
        free(card);
        host.deinit();
        return kCardInitFailed;
    }

    essl_sdio_config_t cfg{};
    cfg.card = card;
    cfg.recv_buffer_size = C5_SDIO_RECV_BUF;
    essl_handle_t handle = nullptr;
    err = essl_sdio_init_dev(&handle, &cfg);
    if (err != ESP_OK) {
        logLine("essl_sdio_init_dev: %s", esp_err_to_name(err));
        free(card);
        host.deinit();
        return kEsslInitFailed;
    }
    essl_ = handle;
    card_ = card;
    return kOk;
}

void C5Link::end() {
    if (!started_) return;
    started_ = false;
    if (essl_ != nullptr) {
        essl_sdio_deinit_dev(static_cast<essl_handle_t>(essl_));
        essl_ = nullptr;
    }
    if (card_ != nullptr) {
        free(card_);
        card_ = nullptr;
    }
    // SDMMC_HOST_DEFAULT().deinit is this same function; it is called by name
    // here because the driver struct is a local of tryStart().
    sdmmc_host_deinit();
}

// --- pump ------------------------------------------------------------------

void C5Link::poll() {
    const uint32_t now = nowMs();

    if (!started_) {
        if ((int32_t)(now - next_retry_ms_) >= 0) begin(log_);
        return;
    }

    // Drain everything the C5 queued, then let the core decide what it means.
    // Draining first matters: a heartbeat ack sitting in the queue is what
    // keeps the link out of DEGRADED, so the order is not arbitrary.
    uint8_t buf[PROTO_MAX_FRAME * 2];
    for (int i = 0; i < 16; ++i) {
        size_t got = 0;
        const esp_err_t err = essl_get_packet(static_cast<essl_handle_t>(essl_), buf, sizeof(buf),
                                              &got, kRecvWaitMs);
        if (err == ESP_ERR_NOT_FOUND || err == ESP_ERR_TIMEOUT) break;  // nothing queued
        if (err != ESP_OK) {
            // A broken bus: let the core count it and decide about the reset.
            c5link_on_packet(&core_, nullptr, 0, now);
            break;
        }
        if (got == 0) break;
        c5link_on_packet(&core_, buf, got, now);
    }

    c5link_tick(&core_, now);
}

int C5Link::rawSend(const uint8_t* frame, size_t len) {
    if (!started_ || essl_ == nullptr) return -1;
    const esp_err_t err =
        essl_send_packet(static_cast<essl_handle_t>(essl_), frame, len, kSendWaitMs);
    return err == ESP_OK ? 0 : static_cast<int>(err);
}

void C5Link::rawReset() {
    ++resets_;
    if (PIN_C5_RESET < 0) {
        logLine("link reset #%u (no reset pin configured)", static_cast<unsigned>(resets_));
        return;
    }
    // Pull the line low long enough for the C5's reset supervisor to see it,
    // then let the bootloader run. The core will probe again on its own timer.
    digitalWrite(PIN_C5_RESET, LOW);
    delay(kResetHoldMs);
    digitalWrite(PIN_C5_RESET, HIGH);
    delay(kBootWaitMs);
    logLine("link reset #%u", static_cast<unsigned>(resets_));
}

// --- inbound events --------------------------------------------------------

void C5Link::handleEvent(const c5link_event_t* ev) {
    switch (ev->type) {
        case C5LINK_EV_STA_STATE:
            if (ev->payload_len >= sizeof(proto_sta_state_t)) {
                memcpy(&sta_state_, ev->payload, sizeof(sta_state_));
                sta_state_seen_ = true;
            }
            break;
        case C5LINK_EV_IPINFO:
            if (ev->payload_len >= sizeof(proto_ipinfo_t)) {
                memcpy(&ipinfo_, ev->payload, sizeof(ipinfo_));
                ipinfo_seen_ = true;
            }
            break;
        case C5LINK_EV_STATS:
            if (ev->payload_len >= sizeof(proto_link_stats_t)) {
                memcpy(&remote_stats_, ev->payload, sizeof(remote_stats_));
                stats_seen_ = true;
            }
            break;
        case C5LINK_EV_LOG:
            // The coprocessor's own log lines: forwarded verbatim, they are
            // UTF-8 without a terminator by contract, so they get copied.
            if (log_ != nullptr && ev->payload_len > 0) {
                char line[128];
                const size_t n = ev->payload_len < sizeof(line) - 1 ? ev->payload_len
                                                                   : sizeof(line) - 1;
                memcpy(line, ev->payload, n);
                line[n] = '\0';
                log_->add(CAP_HTTP, String("c5"), String("sdio"), 0, String(line), 0);
            }
            break;
        case C5LINK_EV_RESET_NOTICE:
            logLine("C5 rebooted, renegotiating");
            break;
        case C5LINK_EV_DATA:
            if (ip_sink_ != nullptr && ev->payload_len > 0) {
                if (!ip_sink_(ev->payload, ev->payload_len)) {
                    ++downlink_dropped_;
                }
            }
            break;
        default:
            break;
    }
}

// --- commands --------------------------------------------------------------

bool C5Link::scan() { return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_SCAN, nowMs()); }

bool C5Link::connect(const char* ssid, size_t ssid_len, const char* pass, size_t pass_len) {
    return started_ && c5link_send_connect(&core_, ssid, ssid_len, pass, pass_len, nowMs());
}

bool C5Link::disconnect() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_DISCONNECT, nowMs());
}
bool C5Link::requestState() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_STATE, nowMs());
}
bool C5Link::requestIpInfo() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_IPINFO, nowMs());
}
bool C5Link::requestStats() {
    return started_ && c5link_send_cmd(&core_, PROTO_MSG_CMD_STATS, nowMs());
}

bool C5Link::sendData(const uint8_t* payload, size_t len) {
    if (!started_ || !ready() || payload == nullptr || len == 0) return false;
    // One frame's worth, header included. The caller (C5Netif) owns the
    // fragmenting, so a size mismatch here is a programming error rather than a
    // reason to split: refuse it and let the counter show it.
    if (len > PROTO_MAX_PAYLOAD) return false;
    return rawSendEncoded(PROTO_MSG_DATA, payload, len);
}

bool C5Link::rawSendEncoded(uint8_t type, const void* payload, size_t payload_len) {
    uint8_t frame[PROTO_MAX_FRAME];
    const size_t n = proto_encode(frame, sizeof(frame), type, 0, payload, payload_len);
    if (n == 0) return false;
    return rawSend(frame, n) == 0;
}

// --- snapshots -------------------------------------------------------------

bool C5Link::staState(proto_sta_state_t* out) const {
    if (!sta_state_seen_ || out == nullptr) return false;
    *out = sta_state_;
    return true;
}
bool C5Link::ipInfo(proto_ipinfo_t* out) const {
    if (!ipinfo_seen_ || out == nullptr) return false;
    *out = ipinfo_;
    return true;
}
bool C5Link::remoteStats(proto_link_stats_t* out) const {
    if (!stats_seen_ || out == nullptr) return false;
    *out = remote_stats_;
    return true;
}
