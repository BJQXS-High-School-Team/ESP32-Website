// Link state machine for the S3 side of the SDIO link, in plain C with no
// Arduino and no ESP-IDF dependency.
//
// The point of putting it here (next to proto_codec.c) is that the interesting
// part of a dual-SoC link is not the register poking, it is the state machine:
// when to probe, when to give up, how long to back off, how to tell "the other
// chip is dead" from "the wire is noisy". All of that is policy, and policy can
// be tested on a PC with a fake clock and a fake transport in milliseconds
// instead of on two boards with a scope.
//
// src/C5Link.cpp is the thin adapter: it owns the SDMMC host, the ESSL packet
// layer and the reset GPIO, and forwards packets in and callbacks out.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "proto_codec.h"

#ifdef __cplusplus
extern "C" {
#endif

// --- timing contract -------------------------------------------------------
// The numbers are the ones ARCHITECTURE.md §5 promises, in one place so the
// adapter and the tests cannot disagree about them.
#define C5LINK_HEARTBEAT_MS          500u
#define C5LINK_HEARTBEAT_GAP_MS      1500u  // 3 missed heartbeats
#define C5LINK_PROBE_TIMEOUT_MS      2000u  // HELLO unanswered
#define C5LINK_BACKOFF_MIN_MS        1000u
#define C5LINK_BACKOFF_MAX_MS        60000u
#define C5LINK_BAD_FRAME_LIMIT       32u    // consecutive decode failures
#define C5LINK_HB_RING               8u

typedef enum {
    C5LINK_IDLE = 0,
    C5LINK_PROBING,
    C5LINK_HANDSHAKING,
    C5LINK_READY,
    C5LINK_DEGRADED,
    C5LINK_DEAD,
} c5link_state_t;

// Everything the S3 gets to see. Data frames are passed through untouched: the
// forwarding layer lives above this, not inside it.
typedef enum {
    C5LINK_EV_STA_STATE = 0,  // payload: proto_sta_state_t
    C5LINK_EV_SCAN_ENTRY,     // payload: proto_scan_entry_t
    C5LINK_EV_LOG,            // payload: opaque bytes from the coprocessor
    C5LINK_EV_RESET_NOTICE,   // the C5 restarted; host-side caches are stale
    C5LINK_EV_IPINFO,         // payload: proto_ipinfo_t
    C5LINK_EV_STATS,          // payload: proto_link_stats_t
    C5LINK_EV_DATA,           // payload: raw IPv4 packet (Phase 1.4)
    C5LINK_EV_ACK,            // payload: proto_ack_t, msg_type is what it acks
    C5LINK_EV_BTN,            // payload: 1 byte, 0 = short press, 1 = long press
} c5link_event_type_t;

typedef struct {
    c5link_event_type_t type;
    uint8_t msg_type;      // the frame's own type, for ACK correlation
    uint16_t seq;
    const uint8_t* payload;  // only valid for the duration of the callback
    size_t payload_len;
} c5link_event_t;

// Transport the adapter has to provide.
typedef int (*c5link_send_fn)(void* ctx, const uint8_t* frame, size_t len);
typedef void (*c5link_reset_fn)(void* ctx);
typedef void (*c5link_state_fn)(void* ctx, c5link_state_t from, c5link_state_t to);
typedef void (*c5link_event_fn)(void* ctx, const c5link_event_t* ev);

typedef struct {
    c5link_send_fn send;      // 0 = accepted, anything else = dropped
    c5link_reset_fn reset;    // pulse the coprocessor's reset line; may be NULL
    c5link_state_fn on_state; // may be NULL
    c5link_event_fn on_event; // may be NULL
    void* ctx;
} c5link_ops_t;

typedef struct {
    uint16_t seq;
    uint32_t sent_ms;
} c5link_hb_t;

typedef struct {
    c5link_state_t state;
    uint32_t state_since;

    uint32_t last_rx_ms;
    uint32_t last_tx_ms;
    uint32_t next_probe_ms;
    uint32_t backoff_ms;

    uint16_t next_seq;
    uint16_t probe_seq;      // HELLO awaiting its ACK
    bool probe_inflight;

    uint32_t backoffs;       // how many times we had to start over
    uint8_t bad_frames;      // consecutive
    uint32_t crc_errors;     // total
    uint8_t peer_version;    // from the HELLO ACK's detail field
    bool version_ok;

    uint16_t rtt_us;         // last heartbeat round trip

    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t tx_dropped;
    uint32_t rx_dropped;
    uint32_t tx_bytes;
    uint32_t rx_bytes;

    c5link_hb_t hb[C5LINK_HB_RING];
    uint8_t hb_at;

    c5link_ops_t ops;
    uint8_t tx_frame[PROTO_MAX_FRAME];
} c5link_t;

void c5link_init(c5link_t* link, const c5link_ops_t* ops, uint32_t now_ms);

// Drives the state machine. Call it at least every 100 ms; it is cheap and it
// does not allocate.
void c5link_tick(c5link_t* link, uint32_t now_ms);

// Feeds one packet as it came off the wire (the ESSL packet boundary). Returns
// true when the bytes formed a valid frame.
bool c5link_on_packet(c5link_t* link, const uint8_t* data, size_t len, uint32_t now_ms);

// Fire-and-forget commands that carry no payload: CMD_SCAN, CMD_DISCONNECT,
// CMD_STATE, CMD_IPINFO, CMD_STATS.
bool c5link_send_cmd(c5link_t* link, uint8_t msg_type, uint32_t now_ms);
// Assigns the sequence before transmission so the receiver can correlate ACKs.
bool c5link_send_cmd_with_seq(c5link_t* link, uint8_t msg_type, uint32_t now_ms, uint16_t* seq);

// CMD_CONNECT: the credentials travel as a proto_connect_req_t.
bool c5link_send_connect(c5link_t* link, const char* ssid, size_t ssid_len, const char* pass,
                         size_t pass_len, uint32_t now_ms);

// CMD_CONNECT with both lengths zero: "rejoin what you already know". The C5
// keeps its uplink credentials in NVS, so this is the recovery path after
// somebody typed a wrong password into the change-network form - and the only
// way back for anything that does not know the passphrase (the suite's C5 step
// breaks the association on purpose, see tools/board_features_check.py).
bool c5link_send_reconnect(c5link_t* link, uint32_t now_ms);

// Cuts the link on purpose (config page "forget the uplink"): drops to IDLE and
// renegotiates from scratch, without counting it as a link failure.
void c5link_restart(c5link_t* link, uint32_t now_ms);

bool c5link_is_ready(const c5link_t* link);
c5link_state_t c5link_state(const c5link_t* link);
const char* c5link_state_name(c5link_state_t state);

// Link counters in the wire shape, so /api/status can print one struct whether
// the numbers came from the C5 or from the local half.
void c5link_counters(const c5link_t* link, proto_link_stats_t* out);

#ifdef __cplusplus
}  // extern "C"
#endif
