#include "ap_router.h"
#include "esp_log.h"
#include "lwip/def.h"
#include "sdkconfig.h"

namespace {
esp_netif_t* accessPoint;
uint32_t activeLease, advertisedPrimary, advertisedSecondary;
uint32_t apAddress, apMask;
bool enabled;
bool dnsIntercept = true;
constexpr uint32_t fallbackPrimary = 0x01010101; // host order: 1.1.1.1
constexpr uint32_t fallbackSecondary = 0x08080808; // 8.8.8.8

bool usableDns(uint32_t address) {
    const uint32_t host = lwip_ntohl(address);
    // A resolver on the AP subnet is sent directly over Wi-Fi by clients,
    // bypassing our uplink. It cannot be advertised even if the C5 can reach it.
    return host && (host >> 24) != 0 && (host >> 24) != 127 &&
           (host >> 24) < 224 && (host >> 16) != 0xa9fe &&
           (address & apMask) != (apAddress & apMask) &&
           (host & 0xfffffffc) != 0x0a070000;
}
esp_err_t setDns(esp_netif_dns_type_t type, uint32_t address) {
    esp_netif_dns_info_t dns{};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = address;
    return esp_netif_set_dns_info(accessPoint, type, &dns);
}
esp_err_t advertiseDns(uint32_t primary, uint32_t secondary) {
    if (!usableDns(primary)) primary = usableDns(secondary) ? secondary : lwip_htonl(fallbackPrimary);
    if (!usableDns(secondary) || secondary == primary)
        secondary = lwip_htonl(primary == lwip_htonl(fallbackSecondary) ? fallbackPrimary : fallbackSecondary);
    if (primary == advertisedPrimary && secondary == advertisedSecondary) return ESP_OK;
    esp_err_t err = setDns(ESP_NETIF_DNS_MAIN, primary);
    if (err == ESP_OK) err = setDns(ESP_NETIF_DNS_BACKUP, secondary);
    if (err == ESP_OK) {
        advertisedPrimary = primary;
        advertisedSecondary = secondary;
    }
    return err;
}
esp_err_t advertiseApDns() {
    if (advertisedPrimary == apAddress && advertisedSecondary == apAddress) return ESP_OK;
    esp_err_t err = setDns(ESP_NETIF_DNS_MAIN, apAddress);
    if (err == ESP_OK) err = setDns(ESP_NETIF_DNS_BACKUP, apAddress);
    if (err == ESP_OK) { advertisedPrimary = apAddress; advertisedSecondary = apAddress; }
    return err;
}
}

esp_err_t startApRouter(esp_netif_t* ap) {
    if (!ap || accessPoint) return ESP_ERR_INVALID_STATE;
    esp_netif_ip_info_t ip{};
    esp_err_t err = esp_netif_get_ip_info(ap, &ip);
    if (err != ESP_OK) return err;
    accessPoint = ap;
    apAddress = ip.ip.addr;
    apMask = ip.netmask.addr;
    esp_netif_dhcp_status_t status;
    err = esp_netif_dhcps_get_status(ap, &status);
    if (err != ESP_OK) return err;
    if (status == ESP_NETIF_DHCP_STARTED) {
        err = esp_netif_dhcps_stop(ap);
        if (err != ESP_OK) return err;
    }
    // IDF's lease option is in CONFIG_LWIP_DHCPS_LEASE_UNIT units, not seconds.
    // Short leases let already-connected clients pick up a changed C5 resolver.
    uint32_t leaseUnits = (120 + CONFIG_LWIP_DHCPS_LEASE_UNIT - 1) / CONFIG_LWIP_DHCPS_LEASE_UNIT;
    uint8_t offer = 1;
    err = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_IP_ADDRESS_LEASE_TIME, &leaseUnits, sizeof leaseUnits);
    if (err == ESP_OK) err = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &offer, sizeof offer);
    if (err == ESP_OK) err = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof offer);
    if (err == ESP_OK) err = advertiseApDns();
    if (err == ESP_OK && status == ESP_NETIF_DHCP_STARTED) err = esp_netif_dhcps_start(ap);
    return err;
}

void updateApRouter(uint32_t lease, uint32_t primary, uint32_t secondary) {
    if (!accessPoint) return;
    // Releasing the last NAPT interface also frees its mappings. Do this on
    // disconnect and lease replacement, but never on every steady-state poll.
    if (enabled && lease != activeLease) {
        if (esp_netif_napt_disable(accessPoint) != ESP_OK) {
            ESP_LOGW("ap-router", "failed to withdraw NAT; retrying");
            return;
        }
        enabled = false;
        activeLease = 0;
    }
    if (dnsIntercept) {
        if (advertiseApDns() != ESP_OK)
            ESP_LOGW("ap-router", "DHCP DNS update failed; retrying");
    } else if (lease && advertiseDns(primary, secondary) != ESP_OK)
        ESP_LOGW("ap-router", "DHCP DNS update failed; retrying");
    if (lease && !enabled) {
        const esp_err_t err = esp_netif_napt_enable(accessPoint);
        if (err != ESP_OK) {
            ESP_LOGW("ap-router", "NAT enable failed: %s", esp_err_to_name(err));
            return;
        }
        enabled = true;
        activeLease = lease;
        ESP_LOGI("ap-router", "AP internet forwarding enabled via C5");
    }
}

bool apRouterEnabled() { return enabled; }

void setApDnsIntercept(bool enabledDns) {
    dnsIntercept = enabledDns;
    if (!accessPoint) return;
    esp_err_t err = enabledDns ? advertiseApDns() : advertiseDns(0, 0);
    if (err != ESP_OK) ESP_LOGW("ap-router", "failed to switch DHCP DNS mode");
}
