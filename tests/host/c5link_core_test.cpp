// PC-side test for the S3 link state machine.
//
// A fake transport records what the "C5" would have received and lets the test
// play the C5's part by feeding bytes back in. The clock is a plain counter, so
// three minutes of link behaviour run in microseconds and are deterministic.
#include <cstdio>
#include <cstring>
#include <vector>

#include "c5link_core.h"
#include "proto_codec.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

// --- fake transport --------------------------------------------------------

struct Harness {
    c5link_t link;
    std::vector<std::vector<uint8_t>> sent;  // frames "on the wire" toward the C5
    int resets = 0;
    std::vector<int> transitions;  // packed from*8+to
    int state_events = 0;
    int data_events = 0;
    int station_events = 0;
    int station_rssi = 0;
    size_t station_bytes = 0;
    int log_events = 0;
    int ack_events = 0;
    c5link_state_t last_state = C5LINK_IDLE;
};

int fake_send(void* ctx, const uint8_t* frame, size_t len) {
    auto* h = static_cast<Harness*>(ctx);
    h->sent.emplace_back(frame, frame + len);
    return 0;
}

void fake_reset(void* ctx) { ++static_cast<Harness*>(ctx)->resets; }

void fake_state(void* ctx, c5link_state_t from, c5link_state_t to) {
    auto* h = static_cast<Harness*>(ctx);
    h->transitions.push_back(static_cast<int>(from) * 8 + static_cast<int>(to));
    h->last_state = to;
}

void fake_event(void* ctx, const c5link_event_t* ev) {
    auto* h = static_cast<Harness*>(ctx);
    ++h->state_events;
    switch (ev->type) {
        case C5LINK_EV_STA_STATE: {
            proto_sta_state_t sta{};
            ++h->station_events;
            h->station_bytes = ev->payload_len;
            std::memcpy(&sta, ev->payload, sizeof(sta));
            h->station_rssi = sta.rssi;
            break;
        }
        case C5LINK_EV_DATA: ++h->data_events; break;
        case C5LINK_EV_LOG: ++h->log_events; break;
        case C5LINK_EV_ACK: ++h->ack_events; break;
        default: break;
    }
}

// Built in place, never returned by value: the callbacks carry `ctx = &h`, so a
// copy would leave every state transition and every reset pulse pointing at the
// callee's dead stack frame.
void init_harness(Harness& h) {
    h.sent.clear();
    h.transitions.clear();
    h.resets = 0;
    h.state_events = 0;
    h.data_events = 0;
    h.log_events = 0;
    h.ack_events = 0;
    h.last_state = C5LINK_IDLE;
    std::memset(&h.link, 0, sizeof(h.link));
    c5link_ops_t ops;
    std::memset(&ops, 0, sizeof(ops));
    ops.send = fake_send;
    ops.reset = fake_reset;
    ops.on_state = fake_state;
    ops.on_event = fake_event;
    ops.ctx = &h;
    c5link_init(&h.link, &ops, 0);
}

// Encodes a frame the way the C5 would put it on the bus (4-byte padded, as
// sdio_link.c does with `padded = (frame_len + 3u) & ~3u`).
std::vector<uint8_t> padded_frame(uint8_t type, uint16_t seq, const void* payload,
                                  size_t payload_len) {
    uint8_t raw[PROTO_MAX_FRAME];
    const size_t n = proto_encode(raw, sizeof(raw), type, seq, payload, payload_len);
    std::vector<uint8_t> out(raw, raw + n);
    while (out.size() % 4u != 0u) out.push_back(0xAA);  // poison, not zero
    return out;
}

// --- tests -----------------------------------------------------------------

void test_station_snapshot() {
    Harness h;
    init_harness(h);
    proto_sta_state_t st{};
    st.state = PROTO_STA_PHASE_CONNECTED;
    st.rssi = -69;
    auto event = padded_frame(PROTO_MSG_EVT_STATE, 1, &st, sizeof(st));
    CHECK(c5link_on_packet(&h.link, event.data(), event.size(), 10));
    CHECK(h.station_events == 1 && h.station_rssi == -69);
    auto old = padded_frame(PROTO_MSG_CMD_STATE, 2, &st, sizeof(st));
    CHECK(c5link_on_packet(&h.link, old.data(), old.size(), 20));
    CHECK(h.station_events == 2 && h.station_bytes == sizeof(st));
    uint8_t extended[sizeof(st) + PROTO_STA_HEAP_BYTES] = {};
    st.rssi = -58;
    std::memcpy(extended, &st, sizeof(st));
    auto fresh = padded_frame(PROTO_MSG_CMD_STATE, 3, extended, sizeof(extended));
    CHECK(c5link_on_packet(&h.link, fresh.data(), fresh.size(), 30));
    CHECK(h.station_events == 3 && h.station_rssi == -58 && h.station_bytes == sizeof(extended));
    auto truncated = padded_frame(PROTO_MSG_CMD_STATE, 4, &st, sizeof(st)-1);
    CHECK(c5link_on_packet(&h.link, truncated.data(), truncated.size(), 40));
    CHECK(h.station_events == 3);
}

void test_handshake() {
    Harness h;
    init_harness(h);

    c5link_tick(&h.link, 0);
    CHECK(h.last_state == C5LINK_PROBING);
    CHECK(h.sent.size() == 1);
    CHECK(h.sent[0][3] == PROTO_MSG_HELLO);

    // The C5 answers HELLO with an ACK whose detail carries its version.
    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_OK;
    ack.detail = PROTO_VERSION;
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent[0].data(), h.sent[0].size(), &type, &seq, &payload, &payload_len));

    const auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));
    CHECK(h.last_state == C5LINK_READY);
    CHECK(h.link.peer_version == PROTO_VERSION);
    CHECK(h.link.version_ok);
    CHECK(h.link.backoffs == 0);
    CHECK(c5link_is_ready(&h.link));
    CHECK(std::strcmp(c5link_state_name(h.last_state), "ready") == 0);
}

void test_version_mismatch_parks_degraded() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);

    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent[0].data(), h.sent[0].size(), &type, &seq, &payload, &payload_len));

    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_ERR_VERSION;  // the one answer retrying cannot fix
    ack.detail = 9;
    const auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));
    CHECK(h.last_state == C5LINK_DEGRADED);
    CHECK(h.link.peer_version == 9);
    CHECK(!h.link.version_ok);
    CHECK(!c5link_is_ready(&h.link));
}

void test_probe_timeout_resets_and_backs_off() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);
    CHECK(h.last_state == C5LINK_PROBING);

    // Nobody answers. After the probe timeout the reset line is pulsed once.
    c5link_tick(&h.link, C5LINK_PROBE_TIMEOUT_MS - 1);
    CHECK(h.resets == 0);
    c5link_tick(&h.link, C5LINK_PROBE_TIMEOUT_MS);
    CHECK(h.resets == 1);
    CHECK(h.last_state == C5LINK_DEAD);
    CHECK(h.link.backoffs == 1);
    CHECK(h.link.backoff_ms == C5LINK_BACKOFF_MIN_MS);

    // Backoff doubles on every further failure and stops at the cap.
    uint32_t t = C5LINK_PROBE_TIMEOUT_MS;
    for (int i = 0; i < 8; ++i) {
        t += h.link.backoff_ms;                 // the DEAD timer expires
        c5link_tick(&h.link, t);                // -> IDLE -> PROBING
        CHECK(h.last_state == C5LINK_PROBING);
        t += C5LINK_PROBE_TIMEOUT_MS;
        c5link_tick(&h.link, t);
        CHECK(h.last_state == C5LINK_DEAD);
    }
    CHECK(h.link.backoff_ms == C5LINK_BACKOFF_MAX_MS);
    CHECK(h.resets == 9);
}

void test_heartbeat_and_degraded() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent[0].data(), h.sent[0].size(), &type, &seq, &payload, &payload_len));
    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_OK;
    ack.detail = PROTO_VERSION;
    auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));
    CHECK(h.last_state == C5LINK_READY);

    // Silence on the bus while we keep talking: heartbeats go out every 500 ms.
    const size_t before = h.sent.size();
    c5link_tick(&h.link, 500);
    CHECK(h.sent.size() == before + 1);
    CHECK(h.sent.back()[3] == PROTO_MSG_HEARTBEAT);

    // The C5 answers one of them, which proves the round trip measurement.
    CHECK(proto_decode(h.sent.back().data(), h.sent.back().size(), &type, &seq, &payload,
                       &payload_len));
    const auto hb_ack = padded_frame(PROTO_MSG_HEARTBEAT_ACK, seq, nullptr, 0);
    CHECK(c5link_on_packet(&h.link, hb_ack.data(), hb_ack.size(), 700));
    // Sent at 500 ms, acknowledged at 700: the round trip is measured in
    // milliseconds and saturates at 65 ms, which is the 16-bit field's useful
    // range. A heartbeat slower than that is already a broken link.
    CHECK(h.link.rtt_us == 65000u);
    CHECK(h.last_state == C5LINK_READY);

    // 1.5 s of complete silence drops the link to DEGRADED, not dead: the next
    // step is one probe, and the reset line only after that probe times out.
    c5link_tick(&h.link, 700 + C5LINK_HEARTBEAT_GAP_MS);
    CHECK(h.last_state == C5LINK_DEGRADED);
    CHECK(h.resets == 0);
    c5link_tick(&h.link, 700 + C5LINK_HEARTBEAT_GAP_MS + C5LINK_PROBE_TIMEOUT_MS);
    CHECK(h.resets == 1);
    CHECK(h.last_state == C5LINK_DEAD);
}

void test_heartbeat_request_from_c5_is_answered() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);
    const auto hb = padded_frame(PROTO_MSG_HEARTBEAT, 4242, nullptr, 0);
    CHECK(c5link_on_packet(&h.link, hb.data(), hb.size(), 5));
    CHECK(h.sent.size() == 2);
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent.back().data(), h.sent.back().size(), &type, &seq, &payload,
                       &payload_len));
    CHECK(type == PROTO_MSG_HEARTBEAT_ACK);
    CHECK(seq == 4242);
}

void test_bad_frames_force_backoff() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);
    // Handshake first, so the garbage is not mixed into the probe path.
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent[0].data(), h.sent[0].size(), &type, &seq, &payload, &payload_len));
    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_OK;
    ack.detail = PROTO_VERSION;
    const auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));
    CHECK(h.last_state == C5LINK_READY);

    // A half-connected bus: every packet fails the CRC.
    std::vector<uint8_t> junk = padded_frame(PROTO_MSG_EVT_LOG, 1, "hello", 5);
    junk[PROTO_HEADER_LEN] ^= 0xFF;
    for (uint32_t i = 0; i < C5LINK_BAD_FRAME_LIMIT; ++i) {
        CHECK(!c5link_on_packet(&h.link, junk.data(), junk.size(), 20 + i));
    }
    CHECK(h.link.crc_errors == C5LINK_BAD_FRAME_LIMIT);
    CHECK(h.last_state == C5LINK_DEAD);

    // One good frame in between resets the consecutive counter.
    init_harness(h);
    c5link_tick(&h.link, 0);
    for (uint32_t i = 0; i < C5LINK_BAD_FRAME_LIMIT - 1; ++i) {
        CHECK(!c5link_on_packet(&h.link, junk.data(), junk.size(), 20 + i));
    }
    const auto hb = padded_frame(PROTO_MSG_HEARTBEAT, 7, nullptr, 0);
    CHECK(c5link_on_packet(&h.link, hb.data(), hb.size(), 60));
    CHECK(h.link.bad_frames == 0);
    CHECK(h.last_state == C5LINK_PROBING);
}

void test_padding_is_trimmed() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);
    // A 5-byte EVT_LOG payload makes proto_encode produce 15 bytes; the
    // transport rounds to 16. proto_decode() alone would reject that.
    const auto ev = padded_frame(PROTO_MSG_EVT_LOG, 3, "hello", 5);
    CHECK(ev.size() == 16);
    CHECK(c5link_on_packet(&h.link, ev.data(), ev.size(), 1));
    CHECK(h.log_events == 1);
    CHECK(h.link.crc_errors == 0);
}

void test_data_passthrough_and_ack_events() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);

    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_OK;
    ack.detail = PROTO_VERSION;
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent[0].data(), h.sent[0].size(), &type, &seq, &payload, &payload_len));
    const auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));

    // An IPv4 packet is opaque to the link layer.
    uint8_t ip[20];
    std::memset(ip, 0, sizeof(ip));
    ip[0] = 0x45;
    const auto data = padded_frame(PROTO_MSG_DATA, 11, ip, sizeof(ip));
    CHECK(c5link_on_packet(&h.link, data.data(), data.size(), 20));
    CHECK(h.data_events == 1);

    // An ACK that is not the probe's is reported upwards for correlation.
    const auto stray = padded_frame(PROTO_MSG_ACK, 99, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, stray.data(), stray.size(), 30));
    CHECK(h.ack_events == 1);
}

void test_commands_need_ready() {
    Harness h;
    init_harness(h);
    // Not ready yet: commands are refused rather than queued, because a queued
    // scan from a dead link would fire at a random later time.
    CHECK(!c5link_send_cmd(&h.link, PROTO_MSG_CMD_SCAN, 0));
    CHECK(h.sent.empty());

    c5link_tick(&h.link, 0);
    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_OK;
    ack.detail = PROTO_VERSION;
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent[0].data(), h.sent[0].size(), &type, &seq, &payload, &payload_len));
    const auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));

    CHECK(c5link_send_cmd(&h.link, PROTO_MSG_CMD_SCAN, 20));
    CHECK(h.sent.back()[3] == PROTO_MSG_CMD_SCAN);

    // Credentials: SSID up to 32 bytes and passphrase up to 63, and the packed
    // request goes out whole (104 bytes) so both ends agree on the layout.
    const char ssid[] = "IFLYTEK-LAB";
    const char pass[] = "correct horse battery staple";
    CHECK(c5link_send_connect(&h.link, ssid, sizeof(ssid) - 1, pass, sizeof(pass) - 1, 30));
    CHECK(h.sent.back()[3] == PROTO_MSG_CMD_CONNECT);
    CHECK(proto_decode(h.sent.back().data(), h.sent.back().size(), &type, &seq, &payload,
                       &payload_len));
    CHECK(payload_len == sizeof(proto_connect_req_t));
    proto_connect_req_t req;
    std::memcpy(&req, payload, sizeof(req));
    CHECK(req.ssid_len == sizeof(ssid) - 1);
    CHECK(req.pass_len == sizeof(pass) - 1);
    CHECK(std::strncmp(req.ssid, ssid, sizeof(ssid) - 1) == 0);

    // Oversized credentials are refused at the boundary, not truncated silently.
    CHECK(!c5link_send_connect(&h.link, ssid, 33, pass, 8, 40));
    CHECK(!c5link_send_connect(&h.link, ssid, 8, pass, 64, 40));
    CHECK(!c5link_send_connect(&h.link, nullptr, 8, pass, 8, 40));

    // The three limits in proto_codec.h, checked here so the host, the framing
    // layer and the C5 cannot drift apart: 1..32 B SSID, and either an empty
    // passphrase (open network) or 8..63 bytes. A short one is a typo, and a
    // 64-character hex PSK does not fit the wire field at all.
    CHECK(!c5link_send_connect(&h.link, ssid, 8, pass, 7, 45));
    CHECK(!c5link_send_connect(&h.link, ssid, 8, pass, PROTO_PASS_MAX + 1, 45));
    CHECK(!c5link_send_connect(&h.link, ssid, PROTO_SSID_MAX + 1, pass, 8, 45));
    CHECK(c5link_send_connect(&h.link, ssid, 8, pass, PROTO_PASS_MIN, 50));
    char max_pass[PROTO_PASS_MAX];
    std::memset(max_pass,'p',sizeof max_pass);
    CHECK(c5link_send_connect(&h.link, ssid, 8, max_pass, sizeof max_pass, 55));
    CHECK(c5link_send_connect(&h.link, ssid, 8, nullptr, 0, 60));  // open network
    CHECK(proto_decode(h.sent.back().data(), h.sent.back().size(), &type, &seq, &payload,
                       &payload_len));
    proto_connect_req_t open_req;
    std::memcpy(&open_req, payload, sizeof(open_req));
    CHECK(open_req.pass_len == 0);
    CHECK(open_req.ssid_len == 8);

    // Reconnect is the same frame with both lengths zero: the C5 reads that as
    // "use what NVS holds" (coproc_main.c handle_connect). An empty SSID never
    // travels for any other reason, so this is free compatibility rather than a
    // new opcode — and an older coprocessor answers PROTO_ERR_INVAL instead of
    // guessing.
    CHECK(c5link_send_reconnect(&h.link, 65));
    CHECK(h.sent.back()[3] == PROTO_MSG_CMD_CONNECT);
    CHECK(proto_decode(h.sent.back().data(), h.sent.back().size(), &type, &seq, &payload,
                       &payload_len));
    CHECK(payload_len == sizeof(proto_connect_req_t));
    proto_connect_req_t back_req;
    std::memcpy(&back_req, payload, sizeof(back_req));
    CHECK(back_req.ssid_len == 0);
    CHECK(back_req.pass_len == 0);

    // It is a command, not a data-plane write: a link that is not READY refuses
    // it the same way connect() does, so the caller can surface 409 instead of
    // pretending something was sent.
    h.link.state = C5LINK_IDLE;
    CHECK(!c5link_send_reconnect(&h.link, 70));
}

void test_restart_negotiates_again() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);
    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_OK;
    ack.detail = PROTO_VERSION;
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent[0].data(), h.sent[0].size(), &type, &seq, &payload, &payload_len));
    const auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));
    CHECK(c5link_is_ready(&h.link));

    // A deliberate restart does not count as a failure: the backoff must not
    // creep up just because the user pressed "forget the uplink" ten times.
    c5link_restart(&h.link, 100);
    CHECK(h.last_state == C5LINK_IDLE);
    CHECK(h.link.backoffs == 0);
    c5link_tick(&h.link, 100);
    CHECK(h.last_state == C5LINK_PROBING);
}

void test_counters() {
    Harness h;
    init_harness(h);
    c5link_tick(&h.link, 0);
    const auto ev = padded_frame(PROTO_MSG_EVT_LOG, 3, "hello", 5);
    CHECK(c5link_on_packet(&h.link, ev.data(), ev.size(), 1));
    const auto ev2 = padded_frame(PROTO_MSG_EVT_LOG, 4, "hi", 2);
    CHECK(c5link_on_packet(&h.link, ev2.data(), ev2.size(), 2));

    proto_link_stats_t stats;
    c5link_counters(&h.link, &stats);
    CHECK(stats.tx_frames == 1);
    CHECK(stats.rx_frames == 2);
    CHECK(stats.tx_bytes == h.sent[0].size());
    CHECK(stats.link_errors == 0);
}

void test_reset_notice_renegotiates() {
    Harness h;
    init_harness(h);

    // A C5 that boots announces itself with RESET_NOTICE before anything else,
    // so the probe answer is already on the wire when HELLO goes out. The notice
    // must not abort the probe: it is a hint, not a handshake.
    const auto early = padded_frame(PROTO_MSG_RESET_NOTICE, 0, nullptr, 0);
    CHECK(c5link_on_packet(&h.link, early.data(), early.size(), 1));
    CHECK(h.last_state == C5LINK_IDLE);

    c5link_tick(&h.link, 2);
    CHECK(h.last_state == C5LINK_PROBING);

    // Handshake, then the C5 reboots underneath a working link.
    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = nullptr;
    size_t payload_len = 0;
    CHECK(proto_decode(h.sent.back().data(), h.sent.back().size(), &type, &seq, &payload,
                       &payload_len));
    proto_ack_t ack;
    std::memset(&ack, 0, sizeof(ack));
    ack.status = PROTO_OK;
    ack.detail = PROTO_VERSION;
    const auto reply = padded_frame(PROTO_MSG_ACK, seq, &ack, sizeof(ack));
    CHECK(c5link_on_packet(&h.link, reply.data(), reply.size(), 10));
    CHECK(h.last_state == C5LINK_READY);

    CHECK(c5link_on_packet(&h.link, early.data(), early.size(), 20));
    CHECK(h.last_state == C5LINK_HANDSHAKING);
    CHECK(h.link.probe_seq != 0);

    // Silence in HANDSHAKING for too long means the "reboot" was really a glitch:
    // go back to probing instead of waiting forever.
    c5link_tick(&h.link, 20 + C5LINK_HEARTBEAT_GAP_MS + 1);
    CHECK(h.last_state == C5LINK_PROBING);
}

}  // namespace

int main() {
    test_station_snapshot();
    test_handshake();
    test_version_mismatch_parks_degraded();
    test_probe_timeout_resets_and_backs_off();
    test_heartbeat_and_degraded();
    test_heartbeat_request_from_c5_is_answered();
    test_bad_frames_force_backoff();
    test_padding_is_trimmed();
    test_data_passthrough_and_ack_events();
    test_commands_need_ready();
    test_restart_negotiates_again();
    test_counters();
    test_reset_notice_renegotiates();

    if (g_failures) {
        std::printf("FAILED c5link_core: %d check(s)\n", g_failures);
        return 1;
    }
    std::printf("PASS c5link_core\n");
    return 0;
}
