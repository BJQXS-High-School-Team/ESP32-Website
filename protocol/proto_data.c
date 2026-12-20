// Fragmentation and reassembly for the C5 data path. See proto_data.h for why
// this is a separate layer rather than a detail of either driver.

#include "proto_data.h"

#include <string.h>

static void slot_reset(proto_data_slot_t* slot) {
    slot->used = false;
    slot->packet_id = 0;
    slot->total_len = 0;
    slot->got = 0;
    slot->last_ms = 0;
    memset(slot->seen, 0, sizeof(slot->seen));
}

void proto_data_reasm_init(proto_data_reasm_t* r) {
    if (r == NULL) return;
    memset(r, 0, sizeof(*r));
    for (int i = 0; i < PROTO_DATA_SLOTS; ++i) slot_reset(&r->slots[i]);
}

// --- sender -----------------------------------------------------------------

size_t proto_data_fragment(uint16_t packet_id, const uint8_t* frame, size_t len,
                           proto_data_emit_fn emit, void* ctx) {
    if (frame == NULL || emit == NULL) return 0;
    if (len < 14 || len > PROTO_DATA_MAX_ETH) return 0;

    size_t offset = 0;
    size_t fragments = 0;

    while (offset < len) {
        size_t chunk = len - offset;
        // Only split packets that already need two fragments. Leave room for
        // both headers and CRC in two 512-byte CMD53 blocks. The peer accepts
        // arbitrary offsets; the wire limit for old senders stays unchanged.
        if (chunk > PROTO_DATA_MAX_FRAG)
            chunk = 1024 - PROTO_HEADER_LEN - PROTO_DATA_HDR_LEN - PROTO_CRC_LEN;

        proto_data_hdr_t hdr;
        hdr.packet_id = packet_id;
        hdr.total_len = (uint16_t)len;
        hdr.offset = (uint16_t)offset;
        hdr.frag_len = (uint16_t)chunk;
        hdr.flags = (offset + chunk >= len) ? PROTO_DATA_F_LAST : 0;

        if (!emit(ctx, &hdr, frame + offset, chunk)) {
            // Half a packet is worse than none: the receiver would hold a slot
            // open until the timeout and then throw the bytes away anyway.
            // Tell it, rather than letting it wait.
            proto_data_hdr_t abort_hdr = hdr;
            abort_hdr.flags |= PROTO_DATA_F_ABORT;
            abort_hdr.frag_len = 0;
            emit(ctx, &abort_hdr, NULL, 0);
            return 0;
        }

        offset += chunk;
        ++fragments;
    }

    return fragments;
}

// --- receiver ---------------------------------------------------------------

// Records that [from, from+len) arrived. Returns the number of bytes that were
// not already present, so the caller can keep an exact byte count without
// trusting the sender's headers.
static uint16_t mark_range(proto_data_slot_t* slot, uint16_t from, uint16_t len) {
    uint16_t fresh = 0;
    while (len) {
        const unsigned shift = from & 31u;
        unsigned count = 32u - shift;
        if (count > len) count = len;
        const uint32_t mask = (UINT32_MAX >> (32u - count)) << shift;
        uint32_t* word = &slot->seen[from >> 5];
        const uint32_t overlap = *word & mask;
        *word |= mask;
        fresh += count;
        // Normal in-order traffic never needs a popcount.
        if (overlap) fresh -= __builtin_popcount(overlap);
        from += count;
        len -= count;
    }
    return fresh;
}

static proto_data_slot_t* find_slot(proto_data_reasm_t* r, uint16_t packet_id) {
    for (int i = 0; i < PROTO_DATA_SLOTS; ++i) {
        if (r->slots[i].used && r->slots[i].packet_id == packet_id) return &r->slots[i];
    }
    return NULL;
}

static proto_data_slot_t* claim_slot(proto_data_reasm_t* r, uint16_t packet_id,
                                     uint16_t total_len, uint32_t now_ms) {
    // Prefer a free slot; otherwise take the oldest, which is the one most
    // likely to be a packet that will never complete.
    proto_data_slot_t* victim = NULL;
    for (int i = 0; i < PROTO_DATA_SLOTS; ++i) {
        if (!r->slots[i].used) {
            victim = &r->slots[i];
            break;
        }
    }
    if (victim == NULL) {
        victim = &r->slots[0];
        for (int i = 1; i < PROTO_DATA_SLOTS; ++i) {
            if (r->slots[i].last_ms < victim->last_ms) victim = &r->slots[i];
        }
        ++r->dropped_timeout;
    }

    slot_reset(victim);
    victim->used = true;
    victim->packet_id = packet_id;
    victim->total_len = total_len;
    victim->last_ms = now_ms;
    return victim;
}

bool proto_data_reasm_feed(proto_data_reasm_t* r, const proto_data_hdr_t* hdr, const uint8_t* bytes,
                           size_t len, uint32_t now_ms, const uint8_t** out, size_t* out_len) {
    if (r == NULL || hdr == NULL) return false;

    // An abort carries no bytes by design; it only exists to free the slot.
    if (hdr->flags & PROTO_DATA_F_ABORT) {
        proto_data_slot_t* aborted = find_slot(r, hdr->packet_id);
        if (aborted != NULL) {
            slot_reset(aborted);
            ++r->dropped_abort;
        }
        return false;
    }

    if (hdr->total_len < 14 || hdr->total_len > PROTO_DATA_MAX_ETH) {
        ++r->dropped_bad;
        return false;
    }
    if (hdr->frag_len == 0 || len != hdr->frag_len) {
        ++r->dropped_bad;
        return false;
    }
    if (bytes == NULL) {
        ++r->dropped_bad;
        return false;
    }
    if ((uint32_t)hdr->offset + (uint32_t)hdr->frag_len > hdr->total_len) {
        ++r->dropped_bad;
        return false;
    }
    // A packet id of zero is never valid: the sender starts at 1 so that 0 can
    // mean "no packet" in counters and traces.
    if (hdr->packet_id == 0) {
        ++r->dropped_bad;
        return false;
    }

    proto_data_slot_t* slot = find_slot(r, hdr->packet_id);
    if (slot != NULL && slot->total_len != hdr->total_len) {
        // Same id, different size: the sender's id counter wrapped while this
        // packet was in flight. The old fragments are unusable.
        slot_reset(slot);
        ++r->dropped_bad;
        slot = NULL;
    }
    if (slot == NULL) slot = claim_slot(r, hdr->packet_id, hdr->total_len, now_ms);

    slot->last_ms = now_ms;
    memcpy(slot->buf + hdr->offset, bytes, hdr->frag_len);
    slot->got = (uint16_t)(slot->got + mark_range(slot, hdr->offset, hdr->frag_len));
    ++r->fragments_ok;

    if (slot->got < slot->total_len) return false;

    // Complete. The frame stays in the slot until the caller's next feed, which
    // is what the header promises; the slot is freed here so it can be reused.
    if (out != NULL) *out = slot->buf;
    if (out_len != NULL) *out_len = slot->total_len;
    ++r->packets_ok;
    slot->used = false;
    return true;
}

size_t proto_data_reasm_expire(proto_data_reasm_t* r, uint32_t now_ms) {
    if (r == NULL) return 0;
    size_t dropped = 0;
    for (int i = 0; i < PROTO_DATA_SLOTS; ++i) {
        proto_data_slot_t* slot = &r->slots[i];
        if (!slot->used) continue;
        if ((uint32_t)(now_ms - slot->last_ms) < PROTO_DATA_TIMEOUT_MS) continue;
        slot_reset(slot);
        ++r->dropped_timeout;
        ++dropped;
    }
    return dropped;
}
