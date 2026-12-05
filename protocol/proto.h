# Shared wire protocol between the ESP32-S3 (SDIO host, application master)
# and the ESP32-C5 (SDIO slave, network coprocessor).
#
# The protocol lives on top of the ESP Serial Slave Link (ESSL) framing, which
# already carries packet boundaries and the 8 general purpose interrupts. Every
# frame therefore only needs its own type/id in front of the payload.
#
# Frame layout (all multi-byte fields little endian, the S3 is Xtensa LE and the
# C5 is RISC-V LE, so no byte swapping is ever required):
#
#   offset  size  field
#   0       2     magic        0xE5D1
#   2       1     version      PROTO_VERSION
#   3       1     type         proto_msg_type_t
#   4       2     seq          request/response correlation id
#   6       2     payload_len  bytes following the header
#   8       n     payload
#   8+n     2     crc16        CRC-16/CCITT-FALSE over bytes [0, 8+n)
#
# The header is 8 bytes and the CRC 2 bytes, so the minimum frame is 10 bytes.
# Payloads are padded by the transport to a 4-byte multiple before they reach
# ESSL, which keeps every ESSL transaction on the fast path (a length that is
# not a multiple of four costs two transactions on the wire).

[preamble]

#define PROTO_MAGIC        0xE5D1
#define PROTO_VERSION      1
#define PROTO_HEADER_LEN   8
#define PROTO_CRC_LEN      2
#define PROTO_MAX_PAYLOAD  1024
#define PROTO_MAX_FRAME    (PROTO_HEADER_LEN + PROTO_MAX_PAYLOAD + PROTO_CRC_LEN)

# Control frames must never queue behind bulk data, so the host always leaves
# this many slots in the ESSL send queue free for them.
#define PROTO_CTRL_RESERVED_SLOTS 2

[enum proto_msg_type_t]
# --- link management (C5 -> S3 and S3 -> C5) ---
PROTO_MSG_HELLO        = 0x01   # version/capability handshake, both directions
PROTO_MSG_HEARTBEAT    = 0x02   # liveness probe, payload empty
PROTO_MSG_HEARTBEAT_ACK= 0x03
PROTO_MSG_RESET_NOTICE = 0x04   # C5 -> S3: I just booted, drop stale state

# --- C5 -> S3 asynchronous events ---
PROTO_MSG_EVT_STATE    = 0x10   # STA state changed, payload proto_sta_state_t
PROTO_MSG_EVT_SCAN     = 0x11   # one scan entry, payload proto_scan_entry_t
PROTO_MSG_EVT_LOG      = 0x12   # log line, payload is UTF-8 text, no NUL

# --- S3 -> C5 commands ---
PROTO_MSG_CMD_SCAN     = 0x20   # start a scan, payload proto_scan_req_t optional
PROTO_MSG_CMD_CONNECT  = 0x21   # payload proto_connect_req_t
PROTO_MSG_CMD_DISCONNECT = 0x22 # payload empty
PROTO_MSG_CMD_STATE    = 0x23   # query, reply is proto_sta_state_t
PROTO_MSG_CMD_IPINFO   = 0x24   # query, reply is proto_ipinfo_t
PROTO_MSG_CMD_STATS    = 0x25   # query, reply is proto_link_stats_t

# --- data path ---
PROTO_MSG_DATA         = 0x30   # raw ethernet frame, both directions

# --- generic replies ---
PROTO_MSG_ACK          = 0x40   # seq echoes the command, payload proto_ack_t

[preamble]

typedef enum {
    PROTO_OK             = 0,
    PROTO_ERR_INVAL      = 1,
    PROTO_ERR_NOMEM      = 2,
    PROTO_ERR_BUSY       = 3,
    PROTO_ERR_TIMEOUT    = 4,
    PROTO_ERR_NOTREADY   = 5,
    PROTO_ERR_UNSUPPORTED= 6,
    PROTO_ERR_INTERNAL   = 7,
} proto_status_t;

typedef enum {
    PROTO_STA_IDLE       = 0,
    PROTO_STA_CONNECTING = 1,
    PROTO_STA_CONNECTED  = 2,
    PROTO_STA_FAILED     = 3,
    PROTO_STA_DISCONNECTED = 4,
} proto_sta_state_t;

typedef struct __attribute__((packed)) {
    uint8_t  status;        # proto_status_t
    uint8_t  reserved;
    uint16_t detail;
} proto_ack_t;              # 4 bytes

typedef struct __attribute__((packed)) {
    uint8_t  state;         # proto_sta_state_t
    int8_t   rssi;          # dBm, 0 when not connected
    uint8_t  channel;
    uint8_t  band;          # 0 = 2.4 GHz, 1 = 5 GHz
    uint8_t  ssid_len;
    uint8_t  bssid[6];
    char     ssid[33];      # not NUL terminated if ssid_len == 32
} proto_sta_state_t;        # 44 bytes

typedef struct __attribute__((packed)) {
    int8_t   rssi;
    uint8_t  channel;
    uint8_t  band;
    uint8_t  authmode;      # wifi_auth_mode_t
    uint8_t  ssid_len;
    uint8_t  reserved[3];
    char     ssid[33];
} proto_scan_entry_t;       # 42 bytes

typedef struct __attribute__((packed)) {
    uint8_t  ssid_len;
    uint8_t  pass_len;
    uint8_t  flags;         # bit0: keep existing credentials on failure
    uint8_t  reserved;
    char     ssid[33];
    char     pass[65];
} proto_connect_req_t;      # 100 bytes

typedef struct __attribute__((packed)) {
    uint32_t ip;            # network byte order, 0 when absent
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns_primary;
    uint32_t dns_secondary;
} proto_ipinfo_t;           # 20 bytes

typedef struct __attribute__((packed)) {
    uint32_t tx_frames;     # frames handed to the radio
    uint32_t rx_frames;     # frames taken from the radio
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t tx_dropped;    # queue full / no memory
    uint32_t rx_dropped;
    uint32_t link_errors;   # SDIO side failures
    uint16_t rtt_us;        # last heartbeat round trip
    uint16_t reserved;
} proto_link_stats_t;       # 32 bytes
