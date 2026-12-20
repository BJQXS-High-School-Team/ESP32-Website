#include "c5link_core.h"

#include <string.h>

// --- helpers ---------------------------------------------------------------

static const char* const kStateNames[] = {
    "idle", "probing", "handshaking", "ready", "degraded", "dead",
};

const char* c5link_state_name(c5link_state_t state) {
    const size_t n = sizeof(kStateNames) / sizeof(kStateNames[0]);
    return (size_t)state < n ? kStateNames[state] : "?";
}

static void set_state(c5link_t* link, c5link_state_t to, uint32_t now_ms) {
    const c5link_state_t from = link->state;
    if (from == to) return;
    link->state = to;
    link->state_since = now_ms;
    if (link->ops.on_state) link->ops.on_state(link->ops.ctx, from, to);
}

static uint16_t take_seq(c5link_t* link) {
    uint16_t s = ++link->next_seq;
    if (s == 0) s = ++link->next_seq;  // 0 is reserved for unsolicited events
    return s;
}

static bool send_frame(c5link_t* link, uint8_t type, uint16_t seq, const void* payload,
                       size_t payload_len, uint32_t now_ms) {
    const size_t n = proto_encode(link->tx_frame, sizeof(link->tx_frame), type, seq, payload,
                                  payload_len);
    if (n == 0) return false;
    if (link->ops.send == NULL) return false;
    if (link->ops.send(link->ops.ctx, link->tx_frame, n) != 0) {
        ++link->tx_dropped;
        return false;
    }
    ++link->tx_frames;
    link->tx_bytes += (uint32_t)n;
    link->last_tx_ms = now_ms;
    return true;
}

// Backoff doubles up to the cap. Reset to the floor on a successful handshake,
// not on a single heartbeat: a link that flaps must keep getting slower to
// retry, otherwise two boards in a reset loop retry in lockstep forever.
static void enter_backoff(c5link_t* link, uint32_t now_ms) {
    if (link->backoff_ms < C5LINK_BACKOFF_MIN_MS) {
        link->backoff_ms = C5LINK_BACKOFF_MIN_MS;
    } else if (link->backoff_ms < C5LINK_BACKOFF_MAX_MS) {
        link->backoff_ms *= 2;
        if (link->backoff_ms > C5LINK_BACKOFF_MAX_MS) link->backoff_ms = C5LINK_BACKOFF_MAX_MS;
    }
    link->next_probe_ms = now_ms + link->backoff_ms;
    ++link->backoffs;
    link->probe_inflight = false;
    set_state(link, C5LINK_DEAD, now_ms);
}

static void start_probe(c5link_t* link, uint32_t now_ms) {
    link->probe_seq = take_seq(link);
    link->probe_inflight = send_frame(link, PROTO_MSG_HELLO, link->probe_seq, NULL, 0, now_ms);
    set_state(link, link->probe_inflight ? C5LINK_PROBING : C5LINK_DEAD, now_ms);
    if (!link->probe_inflight) enter_backoff(link, now_ms);
}

static void emit(c5link_t* link, c5link_event_type_t type, uint8_t msg_type, uint16_t seq,
                 const uint8_t* payload, size_t payload_len) {
    if (link->ops.on_event == NULL) return;
    c5link_event_t ev;
    ev.type = type;
    ev.msg_type = msg_type;
    ev.seq = seq;
    ev.payload = payload;
    ev.payload_len = payload_len;
    link->ops.on_event(link->ops.ctx, &ev);
}

// --- heartbeat bookkeeping -------------------------------------------------

static void hb_note_sent(c5link_t* link, uint16_t seq, uint32_t now_ms) {
    link->hb[link->hb_at].seq = seq;
    link->hb[link->hb_at].sent_ms = now_ms;
    link->hb_at = (uint8_t)((link->hb_at + 1u) % C5LINK_HB_RING);
}

static bool hb_match_ack(c5link_t* link, uint16_t seq, uint32_t now_ms) {
    for (uint8_t i = 0; i < C5LINK_HB_RING; ++i) {
        if (link->hb[i].seq != seq || link->hb[i].seq == 0) continue;
        const uint32_t dt = now_ms - link->hb[i].sent_ms;
        // Round trip in microseconds, saturated: the field is 16 bits and a
        // heartbeat that came back after 65 ms is already bad news.
        const uint32_t us = dt * 1000u;
        link->rtt_us = (uint16_t)(us > 65000u ? 65000u : us);
        link->hb[i].seq = 0;
        return true;
    }
    return false;
}

// --- inbound ---------------------------------------------------------------

// Pulls the declared length out of the header and trims the transport padding
// the host adds. proto_decode() insists on an exact length, so this is not
// optional: without it every frame off a 4-byte-aligned transport fails.
static size_t trim_to_declared(const uint8_t* data, size_t len) {
    if (len < PROTO_HEADER_LEN + PROTO_CRC_LEN) return len;
    if (proto_read_u16(data) != PROTO_MAGIC) return len;
    const size_t declared = PROTO_HEADER_LEN + proto_read_u16(data + 6) + PROTO_CRC_LEN;
    return declared <= len ? declared : len;
}

bool c5link_on_packet(c5link_t* link, const uint8_t* data, size_t len, uint32_t now_ms) {
    if (data == NULL || len < PROTO_HEADER_LEN + PROTO_CRC_LEN) {
        ++link->bad_frames;
        return false;
    }
    const size_t frame_len = trim_to_declared(data, len);

    uint8_t type = 0;
    uint16_t seq = 0;
    const uint8_t* payload = NULL;
    size_t payload_len = 0;
    if (!proto_decode(data, frame_len, &type, &seq, &payload, &payload_len)) {
        ++link->bad_frames;
        ++link->crc_errors;
        // A run of garbage is how a half-connected bus looks. Past the limit the
        // link is declared dead instead of silently counting forever; the
        // adapter's reset line is the only thing that actually fixes it.
        if (link->bad_frames >= C5LINK_BAD_FRAME_LIMIT) {
            link->bad_frames = 0;
            enter_backoff(link, now_ms);
        }
        return false;
    }

    link->bad_frames = 0;
    link->last_rx_ms = now_ms;
    ++link->rx_frames;
    link->rx_bytes += (uint32_t)frame_len;

    switch (type) {
        case PROTO_MSG_HEARTBEAT:
            // The C5 sends its own heartbeat; answer it so both sides can tell a
            // live peer from a stuck one, and so the C5 can measure the link.
            send_frame(link, PROTO_MSG_HEARTBEAT_ACK, seq, payload, payload_len, now_ms);
            break;

        case PROTO_MSG_HEARTBEAT_ACK:
            hb_match_ack(link, seq, now_ms);
            break;

        case PROTO_MSG_ACK: {
            if (link->probe_inflight && seq == link->probe_seq) {
                link->probe_inflight = false;
                proto_ack_t ack;
                memset(&ack, 0, sizeof(ack));
                if (payload_len >= sizeof(ack)) memcpy(&ack, payload, sizeof(ack));
                link->peer_version = (uint8_t)(ack.detail & 0xFF);
                link->version_ok = (ack.status == PROTO_OK);
                if (ack.status != PROTO_OK) {
                    // The peer answered but refused: a version mismatch is the
                    // one case where retrying cannot help, so stay DEGRADED and
                    // let the monitor page say why.
                    set_state(link, C5LINK_DEGRADED, now_ms);
                    break;
                }
                link->backoff_ms = 0;
                link->backoffs = 0;
                set_state(link, C5LINK_READY, now_ms);
                break;
            }
            emit(link, C5LINK_EV_ACK, type, seq, payload, payload_len);
            break;
        }

        case PROTO_MSG_CMD_STATE:  // reply to a periodic poll
        case PROTO_MSG_EVT_STATE:
            if (payload_len >= sizeof(proto_sta_state_t)) {
                emit(link, C5LINK_EV_STA_STATE, type, seq, payload, payload_len);
            }
            break;

        case PROTO_MSG_EVT_SCAN:
            if (payload_len >= sizeof(proto_scan_entry_t)) {
                emit(link, C5LINK_EV_SCAN_ENTRY, type, seq, payload, payload_len);
            }
            break;

        case PROTO_MSG_EVT_LOG:
            emit(link, C5LINK_EV_LOG, type, seq, payload, payload_len);
            break;

        case PROTO_MSG_EVT_BTN:
            if (payload_len >= 1) {
                emit(link, C5LINK_EV_BTN, type, seq, payload, payload_len);
            }
            break;

        case PROTO_MSG_RESET_NOTICE:
            // The C5 rebooted: whatever it knew is gone. Even a READY link has
            // to renegotiate, otherwise the S3 keeps sending commands to a peer
            // that forgot its credentials and IP.
            if (link->state != C5LINK_HANDSHAKING && link->state != C5LINK_PROBING &&
                link->state != C5LINK_IDLE) {
                set_state(link, C5LINK_HANDSHAKING, now_ms);
            }
            emit(link, C5LINK_EV_RESET_NOTICE, type, seq, payload, payload_len);
            break;

        case PROTO_MSG_CMD_IPINFO:
            emit(link, C5LINK_EV_IPINFO, type, seq, payload, payload_len);
            break;

        case PROTO_MSG_CMD_STATS:
            emit(link, C5LINK_EV_STATS, type, seq, payload, payload_len);
            break;

        case PROTO_MSG_DATA:
            emit(link, C5LINK_EV_DATA, type, seq, payload, payload_len);
            break;

        default:
            // Unknown types are not an error: a newer C5 may speak more than
            // this S3 knows, and the version handshake already told us whether
            // the pair is compatible.
            break;
    }
    return true;
}

// --- outbound --------------------------------------------------------------

bool c5link_send_cmd(c5link_t* link, uint8_t msg_type, uint32_t now_ms) {
    return c5link_send_cmd_with_seq(link, msg_type, now_ms, NULL);
}

bool c5link_send_cmd_with_seq(c5link_t* link, uint8_t msg_type, uint32_t now_ms, uint16_t* seq) {
    if (link->state != C5LINK_READY && link->state != C5LINK_DEGRADED) return false;
    const uint16_t assigned = take_seq(link);
    if (seq != NULL) *seq = assigned;
    return send_frame(link, msg_type, assigned, NULL, 0, now_ms);
}

bool c5link_send_connect(c5link_t* link, const char* ssid, size_t ssid_len, const char* pass,
                         size_t pass_len, uint32_t now_ms) {
    if (link->state != C5LINK_READY) return false;
    if (ssid == NULL || ssid_len == 0 || ssid_len > PROTO_SSID_MAX) return false;
    // Same rule as the C5 side (coproc_main.c handle_connect) and the route in
    // src/PortalRoutes.cpp: empty means an open network, otherwise a WPA2
    // passphrase, which is 8..63 bytes. A 64-character hex PSK does not fit the
    // wire field, so it is refused here rather than truncated.
    if (pass_len > PROTO_PASS_MAX) return false;
    if (pass_len > 0 && pass_len < PROTO_PASS_MIN) return false;
    if (pass == NULL && pass_len > 0) return false;

    proto_connect_req_t req;
    memset(&req, 0, sizeof(req));
    req.ssid_len = (uint8_t)ssid_len;
    req.pass_len = (uint8_t)pass_len;
    req.flags = 0;
    memcpy(req.ssid, ssid, ssid_len);
    if (pass != NULL && pass_len > 0) memcpy(req.pass, pass, pass_len);
    return send_frame(link, PROTO_MSG_CMD_CONNECT, take_seq(link), &req, sizeof(req), now_ms);
}

bool c5link_send_reconnect(c5link_t* link, uint32_t now_ms) {
    if (link->state != C5LINK_READY) return false;
    // Same message type and same 104-byte shape as c5link_send_connect(), with
    // both lengths zero. The C5 reads ssid_len == 0 as "use what NVS holds"
    // (firmware/c5/main/coproc_main.c handle_connect), which is why this needs no
    // opcode of its own: a coprocessor from before that change answers
    // PROTO_ERR_INVAL instead of doing something surprising with an empty SSID.
    proto_connect_req_t req;
    memset(&req, 0, sizeof(req));
    return send_frame(link, PROTO_MSG_CMD_CONNECT, take_seq(link), &req, sizeof(req), now_ms);
}

void c5link_restart(c5link_t* link, uint32_t now_ms) {
    link->probe_inflight = false;
    link->backoff_ms = 0;
    link->bad_frames = 0;
    memset(link->hb, 0, sizeof(link->hb));
    link->hb_at = 0;
    set_state(link, C5LINK_IDLE, now_ms);
    link->next_probe_ms = now_ms;
}

// --- tick ------------------------------------------------------------------

void c5link_init(c5link_t* link, const c5link_ops_t* ops, uint32_t now_ms) {
    memset(link, 0, sizeof(*link));
    if (ops) link->ops = *ops;
    link->state = C5LINK_IDLE;
    link->state_since = now_ms;
    link->last_rx_ms = now_ms;
    link->last_tx_ms = now_ms;
    link->next_probe_ms = now_ms;
}

void c5link_tick(c5link_t* link, uint32_t now_ms) {
    switch (link->state) {
        case C5LINK_IDLE:
            if ((int32_t)(now_ms - link->next_probe_ms) >= 0) start_probe(link, now_ms);
            break;

        case C5LINK_PROBING:
            if ((int32_t)(now_ms - link->last_tx_ms) >= (int32_t)C5LINK_PROBE_TIMEOUT_MS) {
                // No answer to HELLO: the coprocessor is not running, or the bus
                // is not wired. Pulse the reset line once before backing off, so
                // a chip that booted into the wrong mode recovers by itself.
                if (link->ops.reset) link->ops.reset(link->ops.ctx);
                enter_backoff(link, now_ms);
            }
            break;

        case C5LINK_HANDSHAKING:
            // The C5 acknowledged HELLO and re-announced its state; one more
            // exchange (a heartbeat) proves the path works in both directions.
            if ((int32_t)(now_ms - link->state_since) > (int32_t)C5LINK_HEARTBEAT_GAP_MS) {
                start_probe(link, now_ms);
            }
            break;

        case C5LINK_READY:
            if ((int32_t)(now_ms - link->last_rx_ms) >= (int32_t)C5LINK_HEARTBEAT_GAP_MS) {
                // Three missed heartbeats. Not dead yet: try one probe, and only
                // if that goes unanswered does the reset line come out.
                set_state(link, C5LINK_DEGRADED, now_ms);
                break;
            }
            if ((int32_t)(now_ms - link->last_tx_ms) >= (int32_t)C5LINK_HEARTBEAT_MS) {
                const uint16_t seq = take_seq(link);
                proto_ack_t ack;
                memset(&ack, 0, sizeof(ack));
                if (send_frame(link, PROTO_MSG_HEARTBEAT, seq, &ack, sizeof(ack), now_ms)) {
                    hb_note_sent(link, seq, now_ms);
                }
            }
            break;

        case C5LINK_DEGRADED:
            if ((int32_t)(now_ms - link->state_since) >= (int32_t)C5LINK_PROBE_TIMEOUT_MS) {
                if (link->ops.reset) link->ops.reset(link->ops.ctx);
                enter_backoff(link, now_ms);
            }
            break;

        case C5LINK_DEAD:
            if ((int32_t)(now_ms - link->next_probe_ms) >= 0) {
                set_state(link, C5LINK_IDLE, now_ms);
                start_probe(link, now_ms);
            }
            break;
    }
}

bool c5link_is_ready(const c5link_t* link) { return link->state == C5LINK_READY; }
c5link_state_t c5link_state(const c5link_t* link) { return link->state; }

void c5link_counters(const c5link_t* link, proto_link_stats_t* out) {
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    out->tx_frames = link->tx_frames;
    out->rx_frames = link->rx_frames;
    out->tx_bytes = link->tx_bytes;
    out->rx_bytes = link->rx_bytes;
    out->tx_dropped = link->tx_dropped;
    out->rx_dropped = link->rx_dropped;
    out->link_errors = link->crc_errors;
    out->rtt_us = link->rtt_us;
}
