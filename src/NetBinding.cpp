#include "NetBinding.h"

#if defined(ESP_PLATFORM)

#include <Arduino.h>

#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>

bool netPinDefaultToAp() {
  esp_netif_t* const handle = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (handle == nullptr) return false;
  netif* const ap = static_cast<netif*>(esp_netif_get_netif_impl(handle));
  if (ap == nullptr || netif_default == ap) return false;
  LOCK_TCPIP_CORE();
  netif_set_default(ap);
  UNLOCK_TCPIP_CORE();
  return true;
}

#else

bool netPinDefaultToAp() { return false; }

#endif
