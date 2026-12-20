// The C5's private side: a netif whose "wire" is the SDIO link to the S3.
//
// Why it exists: the S3 has no radio of its own on this path. Until now it sent
// hand-built ethernet frames out of C5's station interface, and an access point
// will not deliver a station's frame to somebody else - three destination
// addresses were measured on 2026-12-08 and all three were dropped (see
// docs/SDIO-DATAPATH-LEGACY notes in docs/SDIO-DATAPATH-DEBUG.md section 13).
// The missing layer was L3: a netif that receives IP packets from the S3, with
// IP forwarding and NAPT so the C5's own stack writes the ethernet header and
// translates the address.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Creates the netif (10.7.0.1/30, raw IP, no ARP) and marks it up. Safe to call
// once from app_main; returns ESP_ERR_INVALID_STATE on a second call.
esp_err_t uplink_netif_start(void);

// True once the netif is up and can accept packets.
bool uplink_netif_ready(void);

// S3 -> network. `frame` is one complete ethernet frame as the S3 builds it; the
// 14-byte header is stripped and the IP packet is handed to our own stack, which
// forwards it out of the station interface under NAPT. Called from the dispatch
// task, so it may block briefly on a pbuf allocation.
esp_err_t uplink_netif_input(const uint8_t* frame, size_t len);

// Pass the DHCP address in network order. Zero withdraws outbound NAPT.
void uplink_netif_set_lease(uint32_t addr);

#ifdef __cplusplus
}
#endif
