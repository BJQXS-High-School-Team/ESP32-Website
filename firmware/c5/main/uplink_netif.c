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
static bool s_napt_wanted;
static bool s_napt_on;
// The address the portmap entries were last registered for, and the S3's
// address on this wire. Both are network order, like kOurAddr above.
static uint32_t s_portmap_addr;
static const uint32_t kHostAddr = 0x0200070Au;  // 10.7.0.2

// The only port the S3 serves that a browser outside this board needs: its
// portal (include/Config.h HTTP_PORT). Everything the board does - pages,
// /api/*, published apps under /a/ - hangs off that one listener.
#define UPLINK_FORWARD_PORT 80
// Packet-level port mapping for the board's own HTTP port looks right and
// cannot work: the DNATed SYN is delivered to the S3 with a 10.7.0.x source,
// and the S3's reply to the LAN address leaves through its own station with
// 192.168.1.53 as the source, so the client drops a SYN-ACK it never asked
// for and times out. `port_forward.c` does the same job in userspace, one
// socket per connection, and keeps the reply path symmetric. Flip this to 1
// only to reproduce the asymmetric case.
#define UPLINK_PORTMAP_INBOUND 0

// Outbound scratch. Only the tcpip thread runs uplink_output(), and it runs one
// packet at a time, so one buffer is enough and a stack copy of 1514 bytes on a
// 3 KB tcpip stack is exactly what we must not do.
static uint8_t s_tx_frame[ETH_HDR_LEN + UPLINK_MTU];
static unsigned s_seen;
static unsigned s_sent;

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
  if (s_sent < 12) {
    ++s_sent;
    ESP_LOGI(TAG, "out #%u %u B type 0x%02x%02x", s_sent, (unsigned)p->tot_len,
             s_tx_frame[12], s_tx_frame[13]);
  }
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
  static unsigned s_out_seen;
  if (++s_out_seen <= 8) {
    ESP_LOGI(TAG, "out #%u %u B", (unsigned)s_out_seen, (unsigned)total);
  }
  return ERR_OK;
}

static void apply_cb(void* arg);

static err_t uplink_init(struct netif* netif) {
  netif->name[0] = 's';
  netif->name[1] = 'd';
  netif->mtu = UPLINK_MTU;
  netif->hwaddr_len = 6;
  memcpy(netif->hwaddr, kOurMac, 6);
  // Ethernet-addressed on purpose: the S3 needs an ARP answer for 10.7.0.1
  // before it will send anything, and it frames its packets in ethernet. With
  // these flags tcpip_input() runs ethernet_input(), which handles ARP for us
  // and hands the IP payload to ip4_input(). (Without them lwIP would ask the
  // S3 for ARP on a wire that has no addresses, and every send would end in
  // EHOSTUNREACH.)
  // ETHERNET, but deliberately *not* ETHARP. lwIP's outgoing path only asks
  // ethernet_output() to resolve a neighbour when the ARP flag is set, and the
  // S3 side has no ARP at all (its netif sends every frame to the broadcast MAC
  // with a hand-built header). With ETHARP here the first reply we generated -
  // a TCP RST to 10.7.0.2 - needed an ARP entry for a host that never answers
  // ARP, so it was dropped with ERR_RTE and the S3 saw timeouts instead of
  // replies. ETHERNET alone still routes ip_input() to us on the way in and
  // netif->output() on the way out, which is the whole contract of this wire.
  // ETHARP is not about asking questions here: ethernet_input() refuses to
  // hand an IPv4 frame to ip4_input() unless this flag is set (it drops it on
  // the floor without a word). Outbound still frames straight to the S3 MAC
  // through uplink_output(), so nothing ever needs to be resolved.
  // No NETIF_FLAG_ETHARP: there is no ARP peer on this wire (the S3 answers
  // nothing on the fake ethernet header), so lwIP must call output() straight
  // away. With the flag set, the first send to 10.7.0.2 stalled in ARP and came
  // back as errno 113 (EHOSTUNREACH) - that is why the forwarder timed out.
  netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHERNET;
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
  tcpip_callback_with_block(apply_cb, NULL, 0);
  // Say the numbers, not the story: a mask in the wrong byte order still
  // prints as "10.7.0.1/30" here while ip4_route() returns NULL for every
  // address on the far side (2026-12-10: kOurMask was 0xFFFFFFFC, i.e.
  // 252.255.255.255, and the proxy dialled into a void with errno 113).
  // W, not I: the log hook on this link forwards warnings and errors only,
  // so an info line here is a line nobody ever reads.
  ESP_LOGW(TAG, "sdio netif up: addr=%08lx mask=%08lx mtu %d",
           (unsigned long)kOurAddr, (unsigned long)kOurMask, UPLINK_MTU);
  ip4_addr_t probe;
  ip4_addr_set_u32(&probe, kHostAddr);
  ESP_LOGW(TAG, "route to host: %s", ip4_route(&probe) != NULL ? "yes" : "NO");
}

esp_err_t uplink_netif_start(void) {
  if (s_netif_up) return ESP_OK;
  // netif_add has to run on the tcpip thread; blocking here means the caller
  // knows the netif exists before the first packet can arrive.
  const err_t err = tcpip_callback_with_block(add_netif_cb, NULL, 1);
  if (err != ERR_OK || !s_netif_up) return ESP_FAIL;
  return ESP_OK;
}

bool uplink_netif_ready(void) { return s_netif_up; }

esp_err_t uplink_netif_input(const uint8_t* frame, size_t len) {
  if (!s_netif_up) return ESP_ERR_INVALID_STATE;
  if (frame == NULL || len < ETH_HDR_LEN) return ESP_ERR_INVALID_ARG;
  if (s_seen < 12) {
    ++s_seen;
    ESP_LOGI(TAG, "in #%u %u B type 0x%02x%02x", (unsigned)s_seen, (unsigned)len, frame[12], frame[13]);
    if (s_seen == 1) {
      const struct netif* d = netif_default;
      ESP_LOGI(TAG, "default netif %c%c%s", d ? (char)d->name[0] : '-', d ? (char)d->name[1] : '-',
               d == &s_netif ? " (this link!)" : "");
    }
  }

  // The whole frame goes in, header and all: this netif is ethernet-addressed,
  // so tcpip_input() runs ethernet_input(), which answers ARP for 10.7.0.1 and
  // hands IPv4 to ip4_input() - the place where forwarding and NAPT live.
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

// One place that turns "the station has a lease and wants NAT" into lwIP
// state. It used to be two callbacks - enable NAPT, add the portmap - and the
// order decided whether the entry existed at all: the add ran before
// ip_napt_init() had built the table and silently did nothing. Both setters now
// post this same callback, and it is the only line in the log.
static void apply_cb(void* arg) {
  (void)arg;
  if (!s_netif_up) return;
  const int rc = ip_napt_enable_netif(&s_netif, s_napt_wanted ? 1 : 0);
  // ip_napt_enable() returns 1 on success and 0 on failure - it is not an err_t.
  s_napt_on = s_napt_wanted && rc != 0;
  int added = -1;
  if (s_napt_on && s_portmap_addr != 0 && UPLINK_PORTMAP_INBOUND) {
    added = ip_portmap_add(IP_PROTO_TCP, s_portmap_addr, UPLINK_FORWARD_PORT, kHostAddr,
                           UPLINK_FORWARD_PORT)
                ? 1
                : 0;
  }
  const uint8_t* a = (const uint8_t*)&s_portmap_addr;
  // This line is the only one that reliably reaches the S3: it runs when the
  // station gets a lease, i.e. after the SDIO log channel exists. Anything
  // logged while the app boots (netif_add, uplink_init) is written before
  // there is anywhere to send it, which is why the numbers belong here.
  ip4_addr_t host;
  ip4_addr_set_u32(&host, kHostAddr);
  struct netif* via = ip4_route(&host);
  ESP_LOGW(TAG, "apply napt=%d rc=%d live=%d addr=%u.%u.%u.%u add=%d mask=%08lx route=%s",
           s_napt_wanted ? 1 : 0, rc, s_napt_on ? 1 : 0, a[0], a[1], a[2], a[3], added,
           (unsigned long)kOurMask, via != NULL ? "yes" : "NO");
}

void uplink_netif_set_napt(bool on) {
  // Remember the wish even when the netif is not up yet: the station can get a
  // lease before this netif exists and the caller would otherwise have to poll.
  s_napt_wanted = on;
  if (!s_netif_up) return;
  tcpip_callback_with_block(apply_cb, NULL, 0);
}
bool uplink_netif_napt_wanted(void) { return s_napt_wanted; }

void uplink_netif_set_portmap(uint32_t sta_ip) {
  if (sta_ip == s_portmap_addr) return;
  s_portmap_addr = sta_ip;
  if (!s_netif_up) return;  // apply_cb replays this once the netif is up
  tcpip_callback_with_block(apply_cb, NULL, 0);
}
