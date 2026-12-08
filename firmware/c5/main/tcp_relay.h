// A tiny TCP relay for the S3: "connect to 10.7.0.1:1080, name a destination,
// then it is just a pipe".
//
// Why a relay instead of forwarding packets: forwarding needs the S3's lwIP to
// pick this netif for an address that is not on 10.7.0.0/30, and that build has
// no source-address routing (no LWIP_HOOK_IP4_ROUTE_SRC), so the only lever was
// netif_default - which the S3 needs for its own LAN. A relay keeps every packet
// on the direct subnet: the S3 dials 10.7.0.1, which always matches, and this
// side does the dialing with its own stack (the one that already has a lease,
// ARP and DNS). The far end therefore sees the C5's station address, which is
// exactly the point of "go out through the coprocessor".
#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Starts the listener task. Safe to call once, after the SDIO netif is up.
esp_err_t tcp_relay_start(void);

bool tcp_relay_ready(void);
