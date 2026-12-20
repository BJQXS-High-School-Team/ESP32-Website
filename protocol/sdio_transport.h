// Optional SDIO batching. The version-1 protocol frames remain unchanged.
#pragma once
#include "proto_data.h"
#ifdef __cplusplus
extern "C" {
#endif
#define SDIO_CAPS_BYTES 8
#define SDIO_CAPS_REG 0
#define SDIO_HOST_BATCH_REG 8
#define SDIO_HOST_BATCH_ENABLE 0xB1
#define SDIO_FEATURE_BATCH 1
// CMD52 handshake before opening a fresh ESSL context. Resets SDIO only,
// not the C5 CPU, network credentials or Wi-Fi connection.
#define SDIO_FEATURE_RESYNC 4
#define SDIO_SYNC_REG 9
#define SDIO_SYNC_REQUEST 0xA6
#define SDIO_SYNC_ACK 0x59
// The peer can expose several queued DMA slots in one host read.
#define SDIO_FEATURE_STREAM 2
#define SDIO_BATCH_MAX 8192
#define SDIO_DATA_PACKET_MAX 1560

typedef struct { uint16_t rx_buffer_size; uint8_t rx_buffers; uint8_t features; } sdio_caps_t;
void sdio_caps_encode(uint8_t out[SDIO_CAPS_BYTES], const sdio_caps_t* caps);
bool sdio_caps_decode(const uint8_t in[SDIO_CAPS_BYTES], sdio_caps_t* caps);
// Leaves at least two DMA RX credits available for control messages.
size_t sdio_batch_limit(const sdio_caps_t* caps);

// Callback validates the complete protocol frame, returning false on bad CRC.
// A valid frame refused by a downstream queue must still return true.
typedef bool (*sdio_frame_fn)(void*, const uint8_t*, size_t);
typedef struct {
    uint8_t frame[PROTO_MAX_FRAME];
    size_t used;
    uint32_t rejected;
} sdio_stream_t;
void sdio_stream_reset(sdio_stream_t* stream);
size_t sdio_stream_feed(sdio_stream_t* stream, const uint8_t* data, size_t len,
                        sdio_frame_fn deliver, void* context);
// Packs existing DATA fragments, padded individually to four bytes. A 1518 B
// Ethernet frame fits one 1560 B SDIO transaction, without changing the MTU.
size_t sdio_pack_data(uint8_t* out, size_t cap, uint16_t packet_id,
                      const uint8_t* frame, size_t len);
#ifdef __cplusplus
}
#endif
