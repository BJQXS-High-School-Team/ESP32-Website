#pragma once
#include <cstdint>
#include "esp_netif.h"

// Call before Wi-Fi starts. Keeps the existing AP address and credentials.
esp_err_t startApRouter(esp_netif_t* ap);
// Called only by the SDIO pump, after C5Netif has updated the default route.
// All IPv4 arguments are in network byte order. A zero lease withdraws NAT.
void updateApRouter(uint32_t lease, uint32_t primary, uint32_t secondary);
bool apRouterEnabled();
// While the built-in resolver is running, tell DHCP clients to send DNS to
// this board instead of a public resolver. Passing false restores learned DNS.
void setApDnsIntercept(bool enabled);
