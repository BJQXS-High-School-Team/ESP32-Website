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

// Turns NAPT on or off for the private side. Must follow the station link: with
// no lease there is nothing to translate to, and NAPT is enabled on the private
// netif (that is the side the lwIP NAPT code treats as "inside"). Runs the
// change on the tcpip thread.
void uplink_netif_set_napt(bool on);

// The last setting handed to uplink_netif_set_napt(). The netif can come up
// after the station already has a lease, in which case the caller re-applies
// this instead of re-deriving it from the Wi-Fi state.
bool uplink_netif_napt_wanted(void);

// Inbound reachability: forwards tcp/80 arriving on the station interface to the
// S3's portal at 10.7.0.2:80, so the board is reachable by IP from the same
// Wi-Fi instead of only from its own access point. `sta_ip` is the lease the
// station holds, in network byte order (proto_ipinfo_t.ip); pass 0 on
// disconnect. Runs the table update on the tcpip thread and is a no-op until
// NAPT is on, because the portmap table only exists after ip_napt_init().
void uplink_netif_set_portmap(uint32_t sta_ip);

#ifdef __cplusplus
}
#endif
