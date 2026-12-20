#include "proto_codec.h"

#include <string.h>

// Wire contract shared with the C5 firmware: these are not build-time tunables,
// they are facts about the two binaries that must agree byte for byte, so the
// structs are static-asserted here instead of being trusted.
PROTO_STATIC_ASSERT(sizeof(proto_ack_t) == 4, "proto_ack_t drifted");
PROTO_STATIC_ASSERT(sizeof(proto_sta_state_t) == 44, "proto_sta_state_t drifted");
PROTO_STATIC_ASSERT(sizeof(proto_scan_entry_t) == 42, "proto_scan_entry_t drifted");
PROTO_STATIC_ASSERT(sizeof(proto_connect_req_t) == 104, "proto_connect_req_t drifted");
PROTO_STATIC_ASSERT(sizeof(proto_ipinfo_t) == 20, "proto_ipinfo_t drifted");
PROTO_STATIC_ASSERT(sizeof(proto_link_stats_t) == 32, "proto_link_stats_t drifted");
PROTO_STATIC_ASSERT(PROTO_MAX_FRAME == 1034, "PROTO_MAX_FRAME drifted");

uint16_t proto_crc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        // Fold a full byte of CCITT-FALSE (0x1021) without a lookup table.
        uint8_t x = (uint8_t)((crc >> 8) ^ data[i]);
        x ^= x >> 4;
        crc = (uint16_t)((crc << 8) ^ (x << 12) ^ (x << 5) ^ x);
    }
    return crc;
}

void proto_write_u16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

uint16_t proto_read_u16(const uint8_t* p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

size_t proto_encodev(uint8_t* out,size_t out_cap,uint8_t type,uint16_t seq,
                     const void* first,size_t first_len,const void* second,size_t second_len) {
    if(first_len>PROTO_MAX_PAYLOAD || second_len>PROTO_MAX_PAYLOAD-first_len ||
       (first_len && !first) || (second_len && !second) || !out) return 0;
    const size_t payload_len=first_len+second_len;
    const size_t total=PROTO_HEADER_LEN+payload_len+PROTO_CRC_LEN;
    if(total>out_cap) return 0;
    proto_write_u16(out,PROTO_MAGIC); out[2]=PROTO_VERSION; out[3]=type;
    proto_write_u16(out+4,seq); proto_write_u16(out+6,(uint16_t)payload_len);
    if(first_len) memcpy(out+PROTO_HEADER_LEN,first,first_len);
    if(second_len) memcpy(out+PROTO_HEADER_LEN+first_len,second,second_len);
    proto_write_u16(out+PROTO_HEADER_LEN+payload_len,proto_crc16(out,PROTO_HEADER_LEN+payload_len));
    return total;
}
size_t proto_encode(uint8_t* out,size_t out_cap,uint8_t type,uint16_t seq,
                    const void* payload,size_t payload_len) {
    return proto_encodev(out,out_cap,type,seq,payload,payload_len,NULL,0);
}

bool proto_decode(const uint8_t* frame, size_t len, uint8_t* type, uint16_t* seq,
                  const uint8_t** payload, size_t* payload_len) {
    if (len < PROTO_HEADER_LEN + PROTO_CRC_LEN) return false;
    if (proto_read_u16(frame) != PROTO_MAGIC) return false;
    if (frame[2] != PROTO_VERSION) return false;

    const size_t plen = proto_read_u16(frame + 6);
    if (plen > PROTO_MAX_PAYLOAD) return false;
    if (PROTO_HEADER_LEN + plen + PROTO_CRC_LEN != len) return false;

    const uint16_t want = proto_read_u16(frame + PROTO_HEADER_LEN + plen);
    if (proto_crc16(frame, PROTO_HEADER_LEN + plen) != want) return false;

    if (type) *type = frame[3];
    if (seq) *seq = proto_read_u16(frame + 4);
    if (payload) *payload = frame + PROTO_HEADER_LEN;
    if (payload_len) *payload_len = plen;
    return true;
}
