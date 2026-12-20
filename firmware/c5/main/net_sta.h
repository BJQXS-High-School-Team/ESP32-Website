// Upstream station link owned by the C5. Scan, connect, reconnect, and the
// state machine the S3 observes.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "proto_codec.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*sta_event_cb_t)(void);

typedef struct {
    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t tx_dropped;
    uint32_t rx_dropped;
    uint32_t connect_attempts;
    uint32_t connect_failures;
} net_counters_t;

// Initialises netif + wifi in station mode only. No AP is started here: the S3
// owns the access point.
esp_err_t net_sta_init(sta_event_cb_t on_change);

// Blocking scan; each visible AP is handed to `sink` in scan order. Returns the
// number of entries delivered, or a negative esp_err_t on failure.
int net_sta_scan(esp_err_t (*sink)(const proto_scan_entry_t* entry, void* ctx), void* ctx);

// Starts association. Credentials are copied, so the caller's buffers are free
// immediately. Returns ESP_ERR_INVALID_ARG on a bad SSID length.
esp_err_t net_sta_connect(const char* ssid, size_t ssid_len, const char* pass, size_t pass_len);

// Rejoins the network saved by the last successful connect. Returns
// ESP_ERR_NOT_FOUND when nothing was ever saved, in which case the coprocessor
// stays off the air until the host sends a connect request.
esp_err_t net_sta_autostart(void);

// Tears the link down and stays down until the next connect.
esp_err_t net_sta_disconnect(void);

// Current state snapshot for the S3.
void net_sta_state(proto_sta_state_t* out);

// Fills in whatever DHCP handed us; zeroes when the link is down.
void net_sta_ipinfo(proto_ipinfo_t* out);

void net_sta_counters(net_counters_t* out);

#ifdef __cplusplus
}
#endif
