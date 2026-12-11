// Listen on the C5's station address and pump every connection to the S3.
//
// The portmap route through lwIP's NAPT is still registered (uplink_netif.c)
// because it is the cheaper path once it works; this proxy is what actually
// answers today, and having both means a broken NAPT can no longer make the
// board unreachable. See port_forward.c for the reasoning and the counters.
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t port_forward_start(void);
// Filled in by the heartbeat line in coproc_main.c. "clients" climbing while
// "opened" climbs faster is the shape of a leaked forward task: each one owns
// 5,120 bytes of stack plus a socket (2026-12-12, chasing a 47 KB drop).
void port_forward_stats(int* clients, unsigned* opened, unsigned* up, unsigned* down);

#ifdef __cplusplus
}
#endif
