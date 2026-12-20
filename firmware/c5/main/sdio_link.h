// SDIO link layer on the C5 side: owns the sdio_slave driver, turns ESSL-style
// packet boundaries into protocol frames, and gives the rest of the firmware a
// byte-stream-safe send and a frame-arrival queue.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "proto_codec.h"

#ifdef __cplusplus
extern "C" {
#endif

// One received frame, copied out of the driver buffer so the DMA buffer can be
// recycled immediately even if the consumer is slow.
typedef struct {
    uint16_t seq;
    uint8_t type;
    uint16_t len;
    uint8_t data[PROTO_MAX_FRAME];
} link_frame_t;

typedef struct {
    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t tx_dropped;
    uint32_t rx_dropped;
    uint32_t bad_frames;
} link_counters_t;

// Brings up the sdio_slave driver with the fixed pin set and starts the receive
// task. Returns ESP_OK, or the first error from any stage.
esp_err_t link_init(void);

// Encodes a frame from `scratch` and copies it into a DMA-owned slot before
// queueing, so the caller's buffer is free the moment this returns. `scratch`
// must hold PROTO_MAX_FRAME bytes. `wait_ms` bounds the block when the driver's
// send queue is full.
esp_err_t link_send_msg(uint8_t* scratch, size_t scratch_cap, uint8_t type, uint16_t seq,
                        const void* payload, size_t payload_len, uint32_t wait_ms);

// Frame queue for the dispatcher task. Frames are dropped (and counted) when
// the consumer cannot keep up, rather than blocking the SDIO callback.
QueueHandle_t link_rx_queue(void);

// Copies the live counters out atomically enough for a status query.
void link_get_counters(link_counters_t* out);

// True once the host has completed a HELLO handshake since the last reset.
bool link_host_ready(void);
bool link_batch_enabled(void);
esp_err_t link_send_ethernet(const uint8_t* frame,size_t len,uint16_t packet_id);
void link_set_host_ready(bool ready);

#ifdef __cplusplus
}
#endif
