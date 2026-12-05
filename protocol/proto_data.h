// Fragmentation and reassembly for the C5 data path.
//
// Why this exists at all: a PROTO frame carries at most PROTO_MAX_PAYLOAD (1024)
// bytes, and an ethernet frame is up to 1518. So every packet that is not
// already small has to be split, and the receiver has to put it back together
// before lwIP sees it. That is the whole job of this file - no sockets, no
// lwIP types, no Arduino - so the reassembly rules can be tested on a PC with a
// fake clock instead of on a bench with a packet generator.
//
// Both ends use the same rules, which is the reason this lives in protocol/
// rather than next to either driver: the C5 fragments on transmit exactly the
// way the S3 expects on receive, and the S3 does the same in reverse.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "proto_codec.h"

#ifdef __cplusplus
extern "C" {
#endif

// One data frame on the wire. The header rides in the first PROTO_DATA_HDR_LEN
// bytes of the PROTO payload, immediately followed by that fragment's bytes.
//
// frag_len is 16 bits even though a fragment is under 1 KiB: a uint8_t would
// cap fragments at 255 bytes and turn every full-size packet into six SDIO
// frames instead of two. The extra byte buys 4x fewer transactions.
#pragma pack(push, 1)
typedef struct {
    uint16_t packet_id;  // 1..65535, wraps; identifies the reassembly slot
    uint16_t total_len;  // whole ethernet frame, 14..1518
    uint16_t offset;     // where this fragment starts, in bytes
    uint16_t frag_len;   // this fragment's payload length, 1..(1024-9)
    uint8_t flags;       // PROTO_DATA_F_* below
} proto_data_hdr_t;
#pragma pack(pop)

#define PROTO_DATA_HDR_LEN 9

// Last fragment of a packet. The receiver can only hand a frame to lwIP once it
// has seen this one, so a lost tail is a lost packet - which is the right
// trade-off at this layer: the transport above (TCP) will retransmit, and a
// silent timeout here is cheaper than shipping a truncated frame upward.
#define PROTO_DATA_F_LAST 0x01
// Set when the sender had to drop the packet (no slot, queue full). Lets the
// receiver discard a half-assembled packet immediately instead of waiting for a
// timeout that can never be satisfied.
#define PROTO_DATA_F_ABORT 0x02

#define PROTO_DATA_MAX_ETH 1518
#define PROTO_DATA_MAX_FRAG (PROTO_MAX_PAYLOAD - PROTO_DATA_HDR_LEN)
// Number of packets that may be in flight at once. A station rarely has more
// than one or two fragmented packets outstanding (a 1500-byte frame is 2
// fragments); this is slack for reordering during a burst, not a queue.
#define PROTO_DATA_SLOTS 8
// A reassembly slot that has not seen a fragment for this long is thrown away.
// Chosen against the SDIO link's own 1.5 s degraded threshold: a packet cannot
// outlive the link that carried it and still be worth delivering.
#define PROTO_DATA_TIMEOUT_MS 1500

// --- sender -----------------------------------------------------------------

// Splits `frame` across `out` fragments and calls `emit` once per fragment.
// `emit` returns false when the fragment could not be handed to the transport,
// which aborts the rest of the packet (half a packet is useless).
//
// `packet_id` should advance per packet; the caller owns it so the value is
// visible in the coprocessor's counters.
typedef bool (*proto_data_emit_fn)(void* ctx, const proto_data_hdr_t* hdr, const uint8_t* bytes,
                                   size_t len);
size_t proto_data_fragment(uint16_t packet_id, const uint8_t* frame, size_t len,
                           proto_data_emit_fn emit, void* ctx);

// --- receiver ---------------------------------------------------------------

typedef struct {
    bool used;
    uint16_t packet_id;
    uint16_t total_len;
    uint16_t got;
    uint32_t last_ms;
    uint8_t buf[PROTO_DATA_MAX_ETH];
    // Which bytes have arrived, so a duplicate or an overlapping fragment
    // cannot inflate `got` into a premature "complete".
    uint32_t seen[(PROTO_DATA_MAX_ETH + 31) / 32];
} proto_data_slot_t;

typedef struct {
    proto_data_slot_t slots[PROTO_DATA_SLOTS];
    uint32_t packets_ok;
    uint32_t fragments_ok;
    uint32_t dropped_timeout;
    uint32_t dropped_abort;
    uint32_t dropped_bad;  // malformed header, overlapping or out-of-range fragment
    uint32_t dropped_dup;
} proto_data_reasm_t;

void proto_data_reasm_init(proto_data_reasm_t* r);

// Feeds one fragment. Returns true when this fragment completed a packet, in
// which case `out`/`out_len` point at the reassembled frame inside the slot
// storage - valid until the next call, so copy it if it has to outlive that.
bool proto_data_reasm_feed(proto_data_reasm_t* r, const proto_data_hdr_t* hdr, const uint8_t* bytes,
                           size_t len, uint32_t now_ms, const uint8_t** out, size_t* out_len);

// Drops slots that have gone quiet. Returns the number dropped.
size_t proto_data_reasm_expire(proto_data_reasm_t* r, uint32_t now_ms);

#ifdef __cplusplus
}  // extern "C"
#endif
