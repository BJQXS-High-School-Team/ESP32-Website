// Wire framing shared by the S3 host firmware (Arduino/PlatformIO) and the C5
// coprocessor firmware (ESP-IDF). Plain C, no dependencies beyond <stdint.h> so
// it compiles unchanged in both build systems.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROTO_MAGIC        0xE5D1
#define PROTO_VERSION      1
#define PROTO_HEADER_LEN   8
#define PROTO_CRC_LEN      2
#define PROTO_MAX_PAYLOAD  1024
#define PROTO_MAX_FRAME    (PROTO_HEADER_LEN + PROTO_MAX_PAYLOAD + PROTO_CRC_LEN)

// Historical note, not a rule this firmware follows: control frames must never
// queue behind bulk data, and the ORIGINAL design reserved this many slots in the
// host's ESSL send queue for them. The downlink no longer goes through ESSL (it
// uses slot_acquire() on a FreeRTOS queue in firmware/c5/main/sdio_link.c), so
// nothing enforces this number today. Kept so the protocol document has something
// to point at; do not treat it as a live quota.
#define PROTO_CTRL_RESERVED_SLOTS 2

// Link management.
#define PROTO_MSG_HELLO         0x01
#define PROTO_MSG_HEARTBEAT     0x02
#define PROTO_MSG_HEARTBEAT_ACK 0x03
#define PROTO_MSG_RESET_NOTICE  0x04

// C5 -> S3 asynchronous events.
#define PROTO_MSG_EVT_STATE     0x10
#define PROTO_MSG_EVT_SCAN      0x11
#define PROTO_MSG_EVT_LOG       0x12
// BOOT button on the coprocessor. One byte of payload: 0 = short press (switch
// the run mode), 1 = long press (erase everything). It is a message of its own
// rather than a log line because the log forwarder only relays warnings and
// errors (firmware/c5/main/coproc_main.c), and a button press is neither.
#define PROTO_MSG_EVT_BTN       0x13

// S3 -> C5 commands.
#define PROTO_MSG_CMD_SCAN      0x20
#define PROTO_MSG_CMD_CONNECT   0x21
#define PROTO_MSG_CMD_DISCONNECT 0x22
#define PROTO_MSG_CMD_STATE     0x23
#define PROTO_MSG_CMD_IPINFO    0x24
#define PROTO_MSG_CMD_STATS     0x25

// Data path.
#define PROTO_MSG_DATA          0x30

// Generic reply.
#define PROTO_MSG_ACK           0x40

typedef enum {
    PROTO_OK = 0,
    PROTO_ERR_INVAL = 1,
    PROTO_ERR_NOMEM = 2,
    PROTO_ERR_BUSY = 3,
    PROTO_ERR_TIMEOUT = 4,
    PROTO_ERR_NOTREADY = 5,
    PROTO_ERR_UNSUPPORTED = 6,
    PROTO_ERR_INTERNAL = 7,
    // The one refusal that retrying cannot fix: the two ends do not share a
    // protocol version. Only a HELLO ACK should ever carry it, and the link
    // parks in DEGRADED instead of resetting the coprocessor forever.
    PROTO_ERR_VERSION = 8,
} proto_status_t;

// Station phase. The enumerator names carry a `PHASE_` prefix on purpose: the
// snapshot struct below is `proto_sta_state_t`, and in C (where the C5 builds)
// typedef names and enumerator constants live in the same namespace, so a bare
// `PROTO_STA_IDLE` next to a struct called `proto_sta_state_t` used to collide
// the moment a field or macro was added. Prefixed names keep them distinct.
typedef enum {
    PROTO_STA_PHASE_IDLE = 0,
    PROTO_STA_PHASE_CONNECTING = 1,
    PROTO_STA_PHASE_CONNECTED = 2,
    PROTO_STA_PHASE_FAILED = 3,
} proto_sta_phase_t;

#pragma pack(push, 1)
typedef struct {
    uint8_t status;
    uint8_t reserved;
    uint16_t detail;
} proto_ack_t;

// Note the naming: the STA *phase* enum above is proto_sta_phase_t and this
// snapshot struct is proto_sta_state_t. Before this rename both were called
// proto_sta_state_t and the header did not compile at all (C typedefs share one
// namespace), which is why the wire codec had never been built.
typedef struct {
    uint8_t state;  // proto_sta_phase_t
    int8_t rssi;
    uint8_t channel;
    uint8_t band;  // 0 = 2.4 GHz, 1 = 5 GHz
    uint8_t ssid_len;
    uint8_t bssid[6];
    char ssid[33];
} proto_sta_state_t;

// CMD_STATE replies may append free internal bytes (little endian). Old
// firmware sends just the prefix, which is also the EVT_STATE wire format.
#define PROTO_STA_HEAP_BYTES 4

typedef struct {
    int8_t rssi;
    uint8_t channel;
    uint8_t band;
    uint8_t authmode;
    uint8_t ssid_len;
    uint8_t reserved[4];  // pad to 9 so the SSID starts on a 4-byte boundary
    char ssid[33];
} proto_scan_entry_t;  // 42 bytes

// Credential limits. Every side that touches CMD_CONNECT checks the same three
// numbers, so a bad pair fails with a sentence instead of an errno from the
// radio: the SSID is 1..32 bytes, the passphrase is either empty (open network)
// or 8..63 bytes, and a 64-character hex PSK does not fit the wire field.
#define PROTO_SSID_MAX 32
#define PROTO_PASS_MIN 8
#define PROTO_PASS_MAX 63

typedef struct {
    uint8_t ssid_len;
    uint8_t pass_len;
    uint8_t flags;  // bit0: keep existing credentials on failure
    uint8_t reserved;
    char ssid[33];
    char pass[PROTO_PASS_MAX];  // no terminator: pass_len says where it ends
    uint8_t reserved2[4];
} proto_connect_req_t;  // 104 bytes

typedef struct {
    uint32_t ip;  // network byte order, 0 when absent
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns_primary;
    uint32_t dns_secondary;
} proto_ipinfo_t;

typedef struct {
    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t tx_dropped;
    uint32_t rx_dropped;
    uint32_t link_errors;
    uint16_t rtt_us;
    uint16_t reserved;
} proto_link_stats_t;
#pragma pack(pop)

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, no final xor.
uint16_t proto_crc16(const uint8_t* data, size_t len);
// Frame header accessors. Written and read little endian by hand so the wire
// format does not depend on the compiler's struct padding.
// PROTO_STATIC_ASSERT works on both toolchains: C11 _Static_assert on the C5
// (ESP-IDF, gcc) and static_assert on the S3 side (C++), where the plain
// _Static_assert keyword is not available in this GCC 8 dialect.
#ifdef __cplusplus
#define PROTO_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define PROTO_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif
void proto_write_u16(uint8_t* p, uint16_t v);
uint16_t proto_read_u16(const uint8_t* p);

// Serialise a frame into `out`. Returns total frame length, or 0 when the
// payload does not fit.
size_t proto_encode(uint8_t* out, size_t out_cap, uint8_t type, uint16_t seq, const void* payload,
                    size_t payload_len);

// Validate and lay out an incoming frame. Returns true on success and fills the
// header fields plus a pointer to the payload inside `frame`.
// Two-part payload encoder avoids a fragment scratch copy on the TCP/IP task.
size_t proto_encodev(uint8_t* out,size_t out_cap,uint8_t type,uint16_t seq,
                     const void* first,size_t first_len,const void* second,size_t second_len);
bool proto_decode(const uint8_t* frame, size_t len, uint8_t* type, uint16_t* seq,
                  const uint8_t** payload, size_t* payload_len);

#ifdef __cplusplus
}  // extern "C"
#endif
