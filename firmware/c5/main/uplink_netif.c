// Private-side netif for the S3: SDIO in, station interface out, with NAPT.
//
// The frame layout on the SDIO link stays ethernet-shaped because that is what
// the S3's lwIP netif already speaks (C5Netif in the S3 firmware). This side
// strips the 14-byte header on the way in and prepends one on the way out, so
// neither stack needs ARP: there is no MAC addressing on this wire at all, only
// two locally administered bytes of ceremony the S3's ethernet_input insists on.
#include "uplink_netif.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/ip4.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"

static const char* TAG = "c5net";

// The private subnet. A /30 is the smallest thing that gives two addresses and
// leaves nothing to accidentally route to: 10.7.0.1 is us, 10.7.0.2 is the S3,
// and 10.7.0.3 is the broadcast address of the range.
// Network order, i.e. the octets as they sit in memory: 0A 07 00 01 is
// 10.7.0.1. Written the dotted way (0x0A070001) it is 1.0.7.10 on the wire.
static const uint32_t kOurAddr = 0x0100070Au;  // 10.7.0.1
// Network order, like kOurAddr: the bytes on the wire are ff ff ff fc, so the
// little-endian word holding them is 0xFCFFFFFF. 0xFFFFFFFC would mean
// 252.255.255.255, which matches no address and makes ip4_route() return NULL
// for 10.7.0.2 - that is what turned every connect() into errno 113.
static const uint32_t kOurMask = 0xFCFFFFFFu;  // 255.255.255.252

#define UPLINK_MTU 1500
#define ETH_HDR_LEN 14

// The S3's netif hwaddr (src/C5Netif.cpp, kMac). ethernet_input drops frames
// whose destination is not the interface's own address, so the header we build
// has to name it.
static const uint8_t kS3Mac[6] = {0x02, 0xC5, 0x00, 0x00, 0x00, 0x01};
static const uint8_t kOurMac[6] = {0x02, 0xC5, 0x00, 0x00, 0x00, 0x02};

static struct netif s_netif;
static bool s_netif_up;
static uint32_t s_lease;

// Outbound scratch. Only the tcpip thread runs uplink_output(), and it runs one
// packet at a time, so one buffer is enough and a stack copy of 1514 bytes on a
// 3 KB tcpip stack is exactly what we must not do.
static uint8_t s_tx_frame[ETH_HDR_LEN + UPLINK_MTU];

// Defined in coproc_main.c: fragments an ethernet frame into PROTO_MSG_DATA
// frames and queues them for the S3. Returns immediately if the host has not
// handshaked yet.
void c5_send_uplink_frame(const uint8_t* frame, size_t len);

// lwip/lwip_napt.h is the public header for this: it declares
// ip_napt_enable_netif() and the portmap pair. The private one (ip4_napt.h) is
// "used from ip4.c" and its functions have no esp_netif wrapper we could use,
// because this netif deliberately is not an esp_netif: its wire is the SDIO
// link, and esp_netif's driver plumbing buys nothing here.
#include "lwip/lwip_napt.h"
// IP_PROTO_TCP: the protocol number the portmap table is keyed by.
#include "lwip/prot/ip.h"

// Frames that already carry their own ethernet header (ARP replies, and
// anything lwIP builds itself) leave through linkoutput, not through output.
// Without this hook lwIP would try to call a NULL pointer the moment the S3 asks
// "who has 10.7.0.1?" - and the S3 asks that before every single connection.
static err_t uplink_link_output(struct netif* netif, struct pbuf* p) {
  (void)netif;
  if (p == NULL) return ERR_ARG;
  if (p->tot_len > sizeof(s_tx_frame)) return ERR_MEM;
  if (pbuf_copy_partial(p, s_tx_frame, p->tot_len, 0) != p->tot_len) return ERR_BUF;
  // Fire and forget: the SDIO send path has its own queue and its own failure
  // counters (`proto_data_fragment`), and a dropped frame is retried by TCP.
  c5_send_uplink_frame(s_tx_frame, p->tot_len);
  return ERR_OK;
}

static err_t uplink_output(struct netif* netif, struct pbuf* p, const ip4_addr_t* ipaddr) {
  (void)ipaddr;
  if (p == NULL) return ERR_ARG;
  const size_t total = ETH_HDR_LEN + p->tot_len;
  if (ETH_HDR_LEN + p->tot_len > sizeof(s_tx_frame)) {
    return ERR_MEM;  // larger than the MTU this path advertises
  }

  memcpy(s_tx_frame, kS3Mac, 6);
  memcpy(s_tx_frame + 6, kOurMac, 6);
  s_tx_frame[12] = 0x08;
  s_tx_frame[13] = 0x00;
  if (pbuf_copy_partial(p, s_tx_frame + ETH_HDR_LEN, p->tot_len, 0) != p->tot_len) {
    return ERR_BUF;
  }
  (void)netif;

  c5_send_uplink_frame(s_tx_frame, total);
  return ERR_OK;
}

static void apply_cb(void* arg);

static err_t uplink_init(struct netif* netif) {
  netif->name[0] = 's';
  netif->name[1] = 'd';
  netif->mtu = UPLINK_MTU;
  netif->hwaddr_len = 6;
  memcpy(netif->hwaddr, kOurMac, 6);
  // Ethernet-addressed on purpose: the S3 frames its packets in ethernet and
  // hands us a 14-byte header that uplink_output() builds on the way back.
  //
  // NETIF_FLAG_ETHARP is required even though nothing here ever resolves an
  // address. ethernet_input() drops every IPv4 frame on a netif without it
  // (`if (!(netif->flags & NETIF_FLAG_ETHARP)) goto free_and_return;`), which on
  // 2026-12-11 looked exactly like "the S3 never answered the SYN": the C5
  // logged the 58-byte SYN-ACK arriving from the wire, then nothing. Outbound is
  // unaffected because netif_add() is given this driver and we assign
  // netif->output below, so lwIP calls uplink_output() and never consults ARP.
  netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHERNET | NETIF_FLAG_ETHARP;

  netif->output = uplink_output;
  netif->linkoutput = uplink_link_output;
  return ERR_OK;
}

static void add_netif_cb(void* arg) {
  (void)arg;
  ip4_addr_t ip;
  ip4_addr_t mask;
  ip4_addr_set_u32(&ip, kOurAddr);
  ip4_addr_set_u32(&mask, kOurMask);
  if (netif_add(&s_netif, &ip, &mask, NULL, NULL, uplink_init, tcpip_input) == NULL) {
    ESP_LOGE(TAG, "netif_add failed");
    return;
  }
  netif_set_up(&s_netif);
  netif_set_link_up(&s_netif);
  s_netif_up = true;
  // Replay whatever the caller asked for before this netif existed.
  apply_cb(NULL);
  // Say the numbers, not the story: a mask in the wrong byte order still
  // prints as "10.7.0.1/30" here while ip4_route() returns NULL for every
  // address on the far side (2026-12-10: kOurMask was 0xFFFFFFFC, i.e.
  // 252.255.255.255, and the proxy dialled into a void with errno 113).
  // W, not I: the log hook on this link forwards warnings and errors only,
  // so an info line here is a line nobody ever reads.
  ESP_LOGW(TAG, "sdio netif up: addr=%08lx mask=%08lx mtu %d",
           (unsigned long)kOurAddr, (unsigned long)kOurMask, UPLINK_MTU);
}

esp_err_t uplink_netif_start(void) {
  if (s_netif_up) return ESP_OK;
  // netif_add has to run on the tcpip thread; blocking here means the caller
  // knows the netif exists before the first packet can arrive.
  const err_t err = tcpip_callback_wait(add_netif_cb, NULL);
  if (err != ERR_OK || !s_netif_up) return ESP_FAIL;
  return ESP_OK;
}

bool uplink_netif_ready(void) { return s_netif_up; }

esp_err_t uplink_netif_input(const uint8_t* frame, size_t len) {
  if (!s_netif_up) return ESP_ERR_INVALID_STATE;
  if (frame == NULL || len < ETH_HDR_LEN) return ESP_ERR_INVALID_ARG;
  // The whole frame goes in, header and all: this netif is ethernet-addressed,
  // so tcpip_input() runs ethernet_input(), which answers ARP for 10.7.0.1 and
  // hands IPv4 to ip4_input() - the place where forwarding and NAPT live.
  //
  // The frame's destination MAC matters: ethernet_input() tags a broadcast
  // frame PBUF_FLAG_LLBCAST and ip4_canforward() then refuses to route it, so a
  // broadcast header silently kills every forwarded packet (2026-12-11, the S3
  // used to send ff:ff:ff:ff:ff:ff here).
  struct pbuf* p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
  if (p == NULL) {
    ESP_LOGW(TAG, "no pbuf for %u B", (unsigned)len);
    return ESP_ERR_NO_MEM;
  }
  if (pbuf_take(p, frame, len) != ERR_OK) {
    pbuf_free(p);
    return ESP_FAIL;
  }
  if (tcpip_input(p, &s_netif) != ERR_OK) {
    pbuf_free(p);
    return ESP_FAIL;
  }
  return ESP_OK;
}

// Serialize the DHCP lease, default route and translation state on lwIP.
// A full callback mailbox must not silently discard a disconnect.
static void apply_cb(void* arg) {
  if (arg) s_lease = *(const uint32_t*)arg;
  if (!s_netif_up) return;
  struct netif* sta = NULL;
  if (s_lease) {
    struct netif* nif;
    NETIF_FOREACH(nif) {
      if (nif != &s_netif && netif_is_up(nif) && netif_is_link_up(nif) &&
          ip4_addr_get_u32(netif_ip4_addr(nif)) == s_lease) {
        sta = nif;
        break;
      }
    }
  }
  if (sta && netif_default != sta) netif_set_default(sta);
  // The portmap table belongs to NAPT; never touch it after disabling NAPT.
  // Repeated ip_portmap_add on IDF 5.5 can create duplicate entries.
  static uint32_t mapped;
  if (!ip_napt_enable_netif(&s_netif, sta != NULL)) {
    ESP_LOGW(TAG, "NAPT update failed");
    return;
  }
  if (!sta) {
    mapped = 0;
    return;
  }
  if (mapped == s_lease) return;
  if (mapped) ip_portmap_remove(IP_PROTO_TCP, 80);
  mapped = 0;
  // The S3 validates the original client subnet, Host and Origin. Never
  // forward 443: it may be occupied by the AP-only capture service.
  if (ip_portmap_add(IP_PROTO_TCP, s_lease, 80, PP_HTONL(0x0a070002UL), 80)) {
    mapped = s_lease;
    ESP_LOGI(TAG, "LAN portal TCP/80 -> S3");
  } else ESP_LOGE(TAG, "LAN portal portmap failed");
}

void uplink_netif_set_lease(uint32_t addr) {
  if (tcpip_callback_wait(apply_cb, &addr) != ERR_OK) ESP_LOGE(TAG, "lease update failed");
}
