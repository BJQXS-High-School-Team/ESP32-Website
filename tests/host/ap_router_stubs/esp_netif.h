#pragma once
#include <cstdint>
using esp_err_t = int;
constexpr int ESP_OK=0, ESP_FAIL=-1, ESP_ERR_INVALID_STATE=0x103, ESP_IPADDR_TYPE_V4=0;
struct esp_netif_t { int id; };
struct esp_ip4_addr_t { uint32_t addr; };
struct esp_netif_ip_info_t { esp_ip4_addr_t ip,netmask,gw; };
struct esp_netif_dns_info_t { struct { int type; union { esp_ip4_addr_t ip4; } u_addr; } ip; };
enum esp_netif_dns_type_t { ESP_NETIF_DNS_MAIN, ESP_NETIF_DNS_BACKUP };
enum esp_netif_dhcp_status_t { ESP_NETIF_DHCP_INIT, ESP_NETIF_DHCP_STARTED, ESP_NETIF_DHCP_STOPPED };
enum { ESP_NETIF_OP_SET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, ESP_NETIF_DOMAIN_NAME_SERVER };
esp_err_t esp_netif_get_ip_info(esp_netif_t*,esp_netif_ip_info_t*);
esp_err_t esp_netif_dhcps_get_status(esp_netif_t*,esp_netif_dhcp_status_t*);
esp_err_t esp_netif_dhcps_stop(esp_netif_t*);
esp_err_t esp_netif_dhcps_start(esp_netif_t*);
esp_err_t esp_netif_dhcps_option(esp_netif_t*,int,int,void*,uint32_t);
esp_err_t esp_netif_set_dns_info(esp_netif_t*,esp_netif_dns_type_t,esp_netif_dns_info_t*);
esp_err_t esp_netif_napt_enable(esp_netif_t*);
esp_err_t esp_netif_napt_disable(esp_netif_t*);
inline const char* esp_err_to_name(int){return "mock error";}
