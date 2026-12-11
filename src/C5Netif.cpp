// The S3 data plane netif. See include/C5Netif.h for the topology.
//
// One deviation from the textbook netif, and it is deliberate: the far side is
// not ethernet, it is another SoC's station radio, so there is no ARP layer to
// borrow and no neighbours to discover. That is why the interface is declared
// as a "no ARP" netif (NETIF_FLAG_ETHARP is not set): an AP client's packet is
// addressed to the C5's link-layer address over WiFi, and the C5 re-emits it
// with its own station MAC. From lwIP's point of view this interface is a point
// to point link with an MTU of 1500, which is exactly what it is.

#include "C5Netif.h"

#include <string.h>

#include "CaptureLog.h"
#include "C5Link.h"

extern "C" {
#include "lwip/def.h"
#include "lwip/dns.h"
#include "lwip/etharp.h"
#include "lwip/ip.h"
#include "lwip/mem.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcpip.h"
}

namespace {

// The queue between the SDIO poll task and lwIP. Frames go in whole, so a slot
// costs the MTU plus its length - 6 slots is ~9 KB of PSRAM, and it exists so a
// burst of downlink traffic does not have to be injected from inside the SDIO
// pump (which would hold the link's own poll loop hostage).
struct RxSlot {
  uint16_t len;
  uint8_t data[1518];
};

QueueHandle_t gRxQueue = nullptr;
TaskHandle_t gInputTask = nullptr;

// The one contiguous frame buffer the transmit path builds. It lives here, not
// on the caller's stack, because the caller is the lwIP tcpip thread (2.5 KB of
// stack) and a full 1518-byte frame does not fit there with the rest of the call
// chain. Only the tcpip thread ever runs netifOutput(), so one buffer is enough.
uint8_t gTxFrame[1518];
// Same argument, one layer down: the fragment payload used to live on the
// tcpip thread's stack (1024 B out of a 2560 B stack) and overflowed it the
// first time a connection really went out the C5. Measured 2026-12-08.
uint8_t gFragPayload[PROTO_MAX_PAYLOAD];
inline uint8_t* txFrame() { return gTxFrame; }

// Counters live here rather than in the object so the static trampolines can
// reach them without a lookup. The instance owns the snapshot for /api/status.
uint32_t gTxFrames = 0;
uint32_t gRxFrames = 0;
uint32_t gTxBytes = 0;
uint32_t gRxBytes = 0;
uint32_t gTxDropped = 0;
uint32_t gRxDropped = 0;

// Set once lwIP is ready to have packets injected. Before that the queue is
// dropped, because injecting into a netif that has not been brought up puts the
// frame on a path that silently discards it anyway.
volatile bool gCanInject = false;

}  // namespace

C5Netif& c5netifInstance() {
  static C5Netif instance;
  return instance;
}

// --- lwIP callbacks ---------------------------------------------------------

err_t C5Netif::netifInit(struct netif* nif) {
  nif->name[0] = 'c';
  nif->name[1] = '5';
  nif->output = netifOutput;
  nif->linkoutput = linkOutput;
  nif->mtu = kMtu;
  // NETIF_FLAG_ETHERNET, not NETIF_FLAG_ETHARP. Both flags tell lwIP "there is a
  // 14-byte ethernet header in front of the IP packet", which is true - the C5
  // puts a real one on the wire and hands one back. Only ETHARP additionally
  // makes lwIP install `etharp_output` as the output function and expect
  // neighbours to resolve; there are none here, so `output` stays ours.
  // NETIF_FLAG_UP is not set here: netif_set_up does that and keeps the flag and
  // the internal state in step.
  // NETIF_FLAG_ETHARP has to be set even though nothing ever resolves: in this
  // lwIP, ethernet_input() drops every IPv4 frame on a netif without it
  // (`if (!(netif->flags & NETIF_FLAG_ETHARP)) goto free_and_return;`), which
  // looks exactly like "the uplink never answered". Outbound stays ours because
  // netifOutput() is assigned above and lwIP calls netif->output() blindly.
  nif->flags = NETIF_FLAG_LINK_UP | NETIF_FLAG_ETHERNET | NETIF_FLAG_ETHARP;
  nif->hwaddr_len = 6;
  // A MAC that cannot collide with a real station: locally administered bit set,
  // and the last bytes spell the uplink it belongs to. Nothing routes on this
  // address - the C5 puts its own on the wire - it exists so lwIP has something
  // to print and so a capture makes it obvious which hop a frame came from.
  static const uint8_t kMac[6] = {0x02, 0xC5, 0x00, 0x00, 0x00, 0x01};
  memcpy(nif->hwaddr, kMac, sizeof(kMac));
  return ERR_OK;
}

// IP output. lwIP hands us a pbuf chain that still carries the whole IP packet;
// the L2 header is what this function adds, and there is nobody to ARP for, so
// it builds the ethernet header directly.
err_t C5Netif::netifOutput(struct netif* nif, struct pbuf* p, const ip4_addr_t* ipaddr) {
  (void)ipaddr;
  if (p == nullptr) return ERR_ARG;

  // 14-byte ethernet header in front of the IP packet, in one contiguous buffer.
  // pbuf chains cannot be modified in place cheaply, and the fragmenter wants a
  // contiguous frame anyway, so this is the one copy the path makes.
  static constexpr size_t kHdrLen = 14;
  const size_t total = kHdrLen + p->tot_len;
  if (total > 1518) {
    ++gTxDropped;
    return ERR_MEM;
  }

  // A member buffer, not a stack buffer. This runs on the lwIP tcpip thread,
  // whose stack is CONFIG_LWIP_TCPIP_TASK_STACK_SIZE = 2560 bytes on the
  // Arduino 4.4.7 build: a 1518-byte frame there leaves ~1 KB for the whole
  // call chain below it, and the overflow showed up as far away as
  // "assert failed: xQueueSemaphoreTake (pxQueue->uxItemSize == 0)" inside
  // pbuf_free, several frames deep in the SNTP/DNS path. One tcpip thread means
  // one output at a time, so one buffer is enough; a heap allocation per packet
  // would fragment a board that runs for weeks.
  uint8_t* frame = txFrame();
  // Broadcast, because this interface has no ARP and the header needs *some*
  // destination. Both choices were measured on 2026-12-08 and both failed to
  // reach a host on the same /24: an invented unicast (02:C5:00:00:00:02) and
  // this broadcast, with the C5 stamping its own station MAC as the source.
  // The C5's own log says the frame was handed to the radio (`58 B handed to
  // the radio`), so the loss is past that point: the frame is L2-forwarded out
  // of a station interface, and an AP will not deliver a station's frame
  // addressed to somebody else.
  //
  // 2026-12-11: the L3 answer exists now (ROADMAP Phase 1.6) and the header is
  // no longer cosmetic - firmware/c5/main/uplink_netif.c runs ip4_input() on
  // these frames. So the destination has to be the C5's own netif address
  // (kOurMac there), not a broadcast: ethernet_input() tags every broadcast
  // frame PBUF_FLAG_LLBCAST, and ip4_canforward() refuses those before NAPT is
  // ever consulted. The packet then vanishes with no counter moving and no
  // ICMP back, which is what made this look like a routing problem for a day.
  static const uint8_t kDst[6] = {0x02, 0xC5, 0x00, 0x00, 0x00, 0x02};
  memcpy(frame, kDst, 6);
  memcpy(frame + 6, nif->hwaddr, 6);
  // 0x0800: IPv4. IPv6 would be 0x86DD, but this interface only ever carries
  // what the AP clients route, and the portal's whole job is IPv4.
  frame[12] = 0x08;
  frame[13] = 0x00;

  const u16_t copied = pbuf_copy_partial(p, frame + kHdrLen, p->tot_len, 0);
  if (copied != p->tot_len) {
    ++gTxDropped;
    return ERR_BUF;
  }

  C5Netif& self = c5netifInstance();
  if (!self.output(frame, total)) {
    ++gTxDropped;
    return ERR_IF;
  }
  return ERR_OK;
}

// linkoutput is unused: this interface has no ARP, so lwIP always calls output.
// It is still defined because netif requires a non-null pointer in some builds.
err_t C5Netif::linkOutput(struct netif* nif, struct pbuf* p) {
  (void)nif;
  (void)p;
  // netif requires a non-null linkoutput even though a no-ARP interface never
  // calls it; reaching here means somebody added NETIF_FLAG_ETHARP and the
  // output path is now wrong.
  ++gTxDropped;
  return ERR_IF;
}

// --- object ---------------------------------------------------------------

namespace {
// Defined next to the ring itself, further down: begin() needs it before the
// anonymous namespace that owns the ring is in scope.
bool txRingReady();
}  // namespace

bool C5Netif::begin(C5Link* link, CaptureLog* log) {
  if (started_) return true;
  if (link == nullptr) return false;
  link_ = link;
  log_ = log;
  proto_data_reasm_init(&reasm_);

  if (gRxQueue == nullptr) {
    gRxQueue = xQueueCreate(kRxQueueDepth, sizeof(RxSlot));
    if (gRxQueue == nullptr) return false;
  }

  // The netif itself has to live as long as lwIP's pointers do, so it is
  // allocated once and never freed: end() only tears the link down.
  auto* nif = static_cast<struct netif*>(calloc(1, sizeof(struct netif)));
  if (nif == nullptr) return false;

  ip4_addr_t ip = {};
  ip4_addr_t mask = {};
  ip4_addr_t gw = {};
  // The private side of the C5: it owns 10.7.0.1 and NATs us out of its 5 GHz
  // station interface. A /30 leaves exactly one usable neighbour, which is the
  // point - nothing else may ever be routed through this link except through
  // UpstreamRouter's binding.
  IP4_ADDR(&ip, 10, 7, 0, 2);
  IP4_ADDR(&mask, 255, 255, 255, 252);
  IP4_ADDR(&gw, 10, 7, 0, 1);

  struct netif* added = netif_add(nif, &ip, &mask, &gw, nullptr, netifInit, tcpip_input);
  if (added == nullptr) {
    free(nif);
    return false;
  }
  // With UPLINK_VIA_C5 the coprocessor IS the uplink: the S3 keeps its station
  // down, so this netif has to be the default route, otherwise NTP, the DNS
  // forwarder and every outbound socket have nowhere to go. Before that switch
  // this was deliberately NOT the default - the board still had its own station
  // and the C5 was one egress among several (see UpstreamRouter).
  netif_set_up(added);
  // Remembered, not assumed: this is the only place that knows what lwIP used
  // before us. refreshRoute() swaps between the two when the lease comes or goes.
  prev_default_ = netif_default;
  if (UPLINK_VIA_C5) {
    LOCK_TCPIP_CORE();
    netif_set_default(added);
    UNLOCK_TCPIP_CORE();
    default_is_c5_ = true;
  }
  netif_ = added;
  // Publish the address the router binds to. It is fixed, not negotiated: the
  // C5 hands us 10.7.0.1 as the next hop and translates whatever we send, so
  // there is nothing to learn from the air any more.
  setUplinkAddr(ip4_addr_get_u32(&ip), ip4_addr_get_u32(&mask), ip4_addr_get_u32(&gw));

  if (gInputTask == nullptr) {
    // The input task exists because injecting from the SDIO poll task would put
    // lwIP's whole receive path (including any TCP wakeups) on the critical path
    // of the link's own housekeeping.
    if (xTaskCreate(inputTask, "c5netif", 4096, this, 4, &gInputTask) != pdPASS) {
      gInputTask = nullptr;
      netif_remove(added);
      free(nif);
      netif_ = nullptr;
      return false;
    }
  }

  if (!txRingReady()) {
    netif_set_down(added);
    netif_remove(added);
    free(nif);
    netif_ = nullptr;
    return false;
  }

  gCanInject = true;
  started_ = true;
  if (log_ != nullptr) {
    log_->add(CAP_HTTP, String("c5"), String("netif"), 0,
              String("uplink netif up, mtu ") + String(kMtu), 0);
  }
  return true;
}

void C5Netif::end() {
  if (!started_) return;
  gCanInject = false;
  if (netif_ != nullptr) {
    netif_set_down(static_cast<struct netif*>(netif_));
  }
  started_ = false;
}

// Sender side, part one: park the frame. output() runs on the tcpip thread and
// the SDIO handle underneath C5Link is single-threaded, so the fragmenting and
// the CMD53 write both wait for drainTx() on the main loop. Dropping when the
// ring is full is deliberate: TCP retransmits, and holding the tcpip thread
// while SDIO catches up is how the stack runs out of pbufs.
namespace {
// 2026-12-11: 6 slots of internal RAM could not absorb a TLS handshake. With the
// C5 as the only uplink the counters read tx_frames 131 / tx_ring_full 73, i.e.
// more than a third of the frames were dropped and retransmitted. The ring is
// staging memory, not fast memory - PSRAM holds 24 slots for 36 KB and the only
// cost is a memcpy in the tcpip thread.
constexpr size_t kTxSlots = 24;
constexpr size_t kTxFrameMax = 1536;
struct TxFrame {
  uint16_t len;
  uint16_t packet_id;
  uint8_t data[kTxFrameMax];
};
TxFrame* gTxRing = nullptr;
volatile uint8_t gTxHead = 0;  // written by the tcpip thread
volatile uint8_t gTxTail = 0;  // written by the main loop
uint32_t gTxQueued = 0;
uint32_t gTxRingDropped = 0;
uint32_t gTxSendFail = 0;

// Staging memory, not fast memory: 24 slots cost 36 KB and nobody wants that out
// of the internal heap the TLS handshake needs.
bool txRingReady() {
  if (gTxRing != nullptr) return true;
  const size_t bytes = kTxSlots * sizeof(TxFrame);
  gTxRing = static_cast<TxFrame*>(
      heap_caps_calloc(kTxSlots, sizeof(TxFrame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  const char* where = "psram";
  if (gTxRing == nullptr) {
    gTxRing = static_cast<TxFrame*>(
        heap_caps_calloc(kTxSlots, sizeof(TxFrame), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    where = "internal";
  }
  if (gTxRing == nullptr) return false;
  Serial.printf("[c5net] tx ring %u slots, %u B from %s\n", (unsigned)kTxSlots,
                (unsigned)bytes, where);
  return true;
}
}  // namespace

bool C5Netif::output(const uint8_t* frame, size_t len) {
  if (gTxRing == nullptr || frame == nullptr || len == 0 || len > kTxFrameMax) {
    ++gTxDropped;
    return false;
  }
  const uint8_t head = gTxHead;
  const uint8_t next = (uint8_t)((head + 1) % kTxSlots);
  if (next == gTxTail) {
    ++gTxRingDropped;
    ++gTxDropped;
    return false;
  }
  TxFrame& slot = gTxRing[head];
  slot.len = (uint16_t)len;
  slot.packet_id = takePacketId();
  memcpy(slot.data, frame, len);
  gTxHead = next;
  ++gTxQueued;
  return true;
}

void C5Netif::drainTx() {
  if (!started_) return;
  // A 1,500 B frame is three or four PROTO_MSG_DATA fragments, and each one is a
  // 5 ms CMD53 write at worst. Draining exactly one frame per poll therefore
  // cannot keep up with the tcpip thread: on 2026-12-11 the counters read
  // tx_frames 56 / tx_ring_full 38 / tx_send_fail 0 - every single drop was the
  // 6-slot ring filling up, and a ring-full drop costs a TCP retransmit. Spend a
  // short budget here instead, then hand the loop back so HTTP still runs.
  constexpr uint32_t kDrainBudgetMs = 18;
  const uint32_t start = static_cast<uint32_t>(millis());
  for (;;) {
    const uint8_t tail = gTxTail;
    if (tail == gTxHead) return;
    // While the link is down every write would fail and the frame would be lost
    // for good; leaving it in the ring lets the next poll try again (and a ring
    // that stays full is visible as tx_ring_full, not as a silent hole).
    if (link_ == nullptr || !link_->ready()) return;
    const TxFrame& slot = gTxRing[tail];

    struct Ctx {
      C5Netif* self;
      uint16_t packet_id;
      uint32_t sent;
      uint32_t dropped;
    } ctx = {this, slot.packet_id, 0, 0};

    const size_t frags = proto_data_fragment(
        ctx.packet_id, slot.data, slot.len,
        [](void* raw, const proto_data_hdr_t* hdr, const uint8_t* bytes, size_t n) -> bool {
          auto* c = static_cast<Ctx*>(raw);
          uint8_t* payload = gFragPayload;
          const size_t total = PROTO_DATA_HDR_LEN + n;
          if (total > sizeof(gFragPayload)) return false;
          memcpy(payload, hdr, PROTO_DATA_HDR_LEN);
          if (n > 0) memcpy(payload + PROTO_DATA_HDR_LEN, bytes, n);
          // A refused CMD53 is usually the peer's window, not a dead bus: try
          // twice more before giving up on the fragment.
          bool ok = false;
          for (int attempt = 0; attempt < 3 && !ok; ++attempt) {
            ok = c->self->sendFragmentPayload(payload, total);
            if (!ok) delay(1);
          }
          if (!ok) {
            ++c->dropped;
            return false;
          }
          ++c->sent;
          return true;
        },
        &ctx);

    if (frags == 0 || ctx.dropped > 0) {
      ++gTxDropped;
      ++gTxSendFail;
      // One line a second: the counters in /api/status say "lots of drops" but
      // not why, and this is the only place that knows the fragment count.
      const uint32_t now = static_cast<uint32_t>(millis());
      static uint32_t s_last_ms = 0;
      if (now - s_last_ms >= 1000) {
        s_last_ms = now;
        Serial.printf("[c5net] tx fail len=%u frags=%u sent=%lu dropped=%lu link=%d\n",
                      (unsigned)slot.len, (unsigned)frags, (unsigned long)ctx.sent,
                      (unsigned long)ctx.dropped, link_ != nullptr && link_->ready() ? 1 : 0);
      }
    } else {
      ++gTxFrames;
      gTxBytes += (uint32_t)slot.len;
    }
    gTxTail = (uint8_t)((tail + 1) % kTxSlots);
    if (static_cast<uint32_t>(millis()) - start >= kDrainBudgetMs) return;
  }
}

// Downlink entry point, called from C5Link::poll through the IpSink hook. The
// payload is one fragment: header then bytes.
bool C5Netif::onFragment(const uint8_t* payload, size_t len) {
  C5Netif& self = c5netifInstance();
  if (!self.started_) return false;
  if (payload == nullptr || len < PROTO_DATA_HDR_LEN) {
    ++gRxDropped;
    return false;
  }

  proto_data_hdr_t hdr;
  memcpy(&hdr, payload, PROTO_DATA_HDR_LEN);

  const uint8_t* frame = nullptr;
  size_t frameLen = 0;
  const bool complete = proto_data_reasm_feed(&self.reasm_, &hdr, payload + PROTO_DATA_HDR_LEN,
                                             len - PROTO_DATA_HDR_LEN,
                                             (uint32_t)millis(), &frame, &frameLen);
  if (!complete) {
    // Not an error: most fragments are not the last one.
    if (hdr.flags & PROTO_DATA_F_ABORT) ++gRxDropped;
    return true;
  }

  if (!gCanInject || gRxQueue == nullptr) {
    ++gRxDropped;
    return false;
  }

  RxSlot slot;
  if (frameLen > sizeof(slot.data)) {
    ++gRxDropped;
    return false;
  }
  slot.len = (uint16_t)frameLen;
  memcpy(slot.data, frame, frameLen);

  if (xQueueSend(gRxQueue, &slot, 0) != pdTRUE) {
    // Consumer is behind. Dropping is correct here: TCP retransmits, and
    // blocking the SDIO pump to avoid the drop would stall the whole link.
    ++gRxDropped;
    return false;
  }
  return true;
}

// 谁承载流量谁提供解析器 —— 但只在**解析器是空的时候**才填。
//
// 2026-12-11 的两次实测把这件事钉住了：`UPLINK_VIA_C5 1` 时这块芯片没有任何
// DHCP 租约，lwIP 的解析器一直是空的，每个域名都在 0.0 s 失败而直连 IP 好好的
// （`/api/c5/fetch?url=http://223.5.5.5/` 0.2 s 成功，同一工具连域名空消息）；
// 把 C5 租约里的解析器装进去就好了。反过来，DHCP 已经装好解析器时再去覆盖它，
// 会把本来能用的东西弄坏 —— 所以判据是"空不空"，不是"谁在承载流量"。
// 放在 #if 之外：这条逻辑和上行开关无关，C5 有租约就可以借它的解析器。
void C5Netif::fillResolver() {
  if (link_ == nullptr || !link_->ready()) return;
  const ip_addr_t* existing = dns_getserver(0);
  if (existing != nullptr && !ip_addr_isany(existing)) return;  // 已经有了，别动
  proto_ipinfo_t info{};
  if (!link_->ipInfo(&info) || info.ip == 0 || info.dns_primary == 0) return;
  const uint32_t p = ntohl(info.dns_primary);
  ip_addr_t primary;
  IP_ADDR4(&primary, (p >> 24) & 0xFFu, (p >> 16) & 0xFFu, (p >> 8) & 0xFFu, p & 0xFFu);
  dns_setserver(0, &primary);
  Serial.printf("[c5net] resolver was empty, borrowed the C5's: %u.%u.%u.%u", 
                (unsigned)((p >> 24) & 0xFFu), (unsigned)((p >> 16) & 0xFFu),
                (unsigned)((p >> 8) & 0xFFu), (unsigned)(p & 0xFFu));
  if (info.dns_secondary != 0) {
    const uint32_t q = ntohl(info.dns_secondary);
    ip_addr_t secondary;
    IP_ADDR4(&secondary, (q >> 24) & 0xFFu, (q >> 16) & 0xFFu, (q >> 8) & 0xFFu, q & 0xFFu);
    dns_setserver(1, &secondary);
    Serial.printf(" / %u.%u.%u.%u", (unsigned)((q >> 24) & 0xFFu),
                  (unsigned)((q >> 16) & 0xFFu), (unsigned)((q >> 8) & 0xFFu),
                  (unsigned)(q & 0xFFu));
  }
  Serial.println();
  dns_from_c5_ = info.dns_primary;
}

void C5Netif::refreshRoute() {
#if UPLINK_VIA_C5
  if (netif_ == nullptr) return;
  const uint32_t now = static_cast<uint32_t>(millis());
  if (route_checked_ms_ != 0 && now - route_checked_ms_ < 500) return;
  route_checked_ms_ = now == 0 ? 1 : now;
  // A lease is the test, not "the SDIO link is up": the C5 keeps answering on
  // SDIO long after its Wi-Fi association died, and that was the state which
  // blackholed the board's own replies on 2026-12-10 (healthz and ping both
  // timed out, only a reset helped).
  proto_ipinfo_t info{};
  const bool up = link_ != nullptr && link_->ready() && link_->ipInfo(&info) && info.ip != 0;
  // 解析器的空位由 fillResolver() 补上（它不受 UPLINK_VIA_C5 影响，见那个函数）。
  // Compare against lwIP's own idea of the default, not against our last
  // decision: esp_netif_start() on the AP calls netif_set_default() itself, and
  // believing our own flag left the board routing 223.5.5.5 into an interface
  // with no gateway (ERR_RTE, errno 113) while the C5 sat there with a lease.
  struct netif* const c5 = static_cast<struct netif*>(netif_);
  const bool is_c5 = netif_default == c5;
  if (default_is_c5_ && !is_c5 && up) {
    Serial.println("[c5net] default route was taken away, taking it back");
  }
  if (is_c5 != up) {
    struct netif* want = up ? c5 : static_cast<struct netif*>(prev_default_);
    if (want == nullptr) want = c5;
    LOCK_TCPIP_CORE();
    netif_set_default(want);
    UNLOCK_TCPIP_CORE();
    default_is_c5_ = up;
    Serial.printf("[c5net] default route -> %s\n",
                  up ? "the C5 (it has a lease)" : "this chip (the C5 has none)");
  }
#endif
}

void C5Netif::poll() {
  if (!started_) return;
  // Half-assembled packets whose sender went silent hold slots forever
  // otherwise; one sweep per poll is cheap (8 slot timestamps).
  const size_t expired = proto_data_reasm_expire(&reasm_, (uint32_t)millis());
  if (expired > 0) {
    stats_.reassembly_timeout += (uint32_t)expired;
  }

  fillResolver();
  refreshRoute();
  drainTx();

  // The address on this netif is now a fixed private one (10.7.0.2/30), not the
  // lease the C5 holds. Since Phase 1.6's L3 step the C5 runs a private netif
  // for us (10.7.0.1) and NATs us out of its station interface, so adopting the
  // lease here would point our route at an address that is no longer ours: the
  // C5's own stack owns it.
}

void C5Netif::setUplinkAddr(uint32_t ip, uint32_t mask, uint32_t gw) {
  // The link to the C5 is an ordinary ethernet segment as far as lwIP is
  // concerned: the C5 runs a netif of its own (10.7.0.1) that answers ARP and
  // NATs us out of its station interface, so the mask and the gateway are kept
  // as given. ip4_route() only treats a netif as "the way out" when it *is*
  // netif_default, so a non-zero gateway here cannot swallow the board's own
  // traffic; UpstreamRouter swaps the default for the duration of one request.
  up_ip_ = ip;
  up_mask_ = mask;
  up_gw_ = gw;
  if (netif_ == nullptr) return;
  if (ip == applied_ip_ && mask == applied_mask_ && gw == applied_gw_) return;

  // netif_set_addr belongs to the tcpip thread: it walks the interface list and
  // can wake sockets. poll() runs on the link task, so the change is handed over
  // instead of applied here.
  struct Fix {
    struct netif* nif;
    ip4_addr_t ip;
    ip4_addr_t mask;
    ip4_addr_t gw;
  };
  auto* fix = static_cast<Fix*>(mem_malloc(sizeof(Fix)));
  if (fix == nullptr) return;
  fix->nif = static_cast<struct netif*>(netif_);
  ip4_addr_set_u32(&fix->ip, ip);
  ip4_addr_set_u32(&fix->mask, mask);
  ip4_addr_set_u32(&fix->gw, gw);
  applied_ip_ = ip;
  applied_mask_ = mask;
  applied_gw_ = gw;
  if (tcpip_callback(
          [](void* arg) {
            auto* f = static_cast<Fix*>(arg);
            netif_set_addr(f->nif, &f->ip, &f->mask, &f->gw);
            mem_free(f);
          },
          fix) != ERR_OK) {
    mem_free(fix);
    applied_ip_ = 0;
    applied_mask_ = 0;
    applied_gw_ = 0;
    return;
  }
  if (log_ != nullptr) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&ip);
    // Big-endian on the wire, so the first byte is the first octet.
    log_->add(CAP_HTTP, String("c5"), String("netif"), 0,
              String("uplink addr ") + String(b[0]) + "." + String(b[1]) + "." + String(b[2]) +
                  "." + String(b[3]),
              0);
  }
}

bool C5Netif::uplinkAddr(uint32_t* ip, uint32_t* mask, uint32_t* gw) const {
  if (up_ip_ == 0) return false;
  if (ip != nullptr) *ip = up_ip_;
  if (mask != nullptr) *mask = up_mask_;
  if (gw != nullptr) *gw = up_gw_;
  return true;
}

bool C5Netif::localAddr(uint32_t* addr) const {
  if (netif_ == nullptr) return false;
  const struct netif* const nif = static_cast<const struct netif*>(netif_);
  const uint32_t v = ip4_addr_get_u32(netif_ip4_addr(nif));
  if (v == 0) return false;
  if (addr != nullptr) *addr = v;
  return true;
}

bool C5Netif::isDefaultRoute() const {
  if (netif_ == nullptr) return false;
  const struct netif* const nif = static_cast<const struct netif*>(netif_);
  return netif_default == nif;
}

void C5Netif::inputTask(void* arg) {
  (void)arg;
  RxSlot slot;
  for (;;) {
    if (xQueueReceive(gRxQueue, &slot, portMAX_DELAY) != pdTRUE) continue;
    if (!gCanInject) continue;

    // lwIP input takes ownership of the pbuf, so this allocation has to succeed
    // or the frame is gone. PBUF_RAW because there is no L2 layer to inspect -
    // the frame already carries an ethernet header built by the C5.
    struct pbuf* p = pbuf_alloc(PBUF_RAW, slot.len, PBUF_POOL);
    if (p == nullptr) {
      ++gRxDropped;
      continue;
    }
    if (pbuf_take(p, slot.data, slot.len) != ERR_OK) {
      pbuf_free(p);
      ++gRxDropped;
      continue;
    }
    C5Netif& self = c5netifInstance();
    struct netif* nif = static_cast<struct netif*>(self.netif_);
    // `input` is tcpip_input, not netif_input: it hands the frame to lwIP's
    // tcpip thread instead of running the IP stack on this task. Calling
    // netif_input here would mutate lwIP's state from a task the stack does not
    // know about, and the corruption would surface later as a random crash.
    if (nif == nullptr || nif->input == nullptr || nif->input(p, nif) != ERR_OK) {
      pbuf_free(p);
      ++gRxDropped;
      continue;
    }
    ++gRxFrames;
    gRxBytes += slot.len;
  }
}

bool C5Netif::sendFragmentPayload(const uint8_t* payload, size_t len) {
  return link_ != nullptr && link_->sendData(payload, len);
}

uint16_t C5Netif::takePacketId() {
  const uint16_t id = next_packet_id_;
  ++next_packet_id_;
  if (next_packet_id_ == 0) next_packet_id_ = 1;
  return id;
}

void C5Netif::stats(Stats* out) const {
  if (out == nullptr) return;
  // Folded at read time rather than updated live: the counters above are hit on
  // several tasks and taking a lock on the packet path costs more than the
  // slight skew in a status page nobody acts on within milliseconds.
  out->tx_frames = gTxFrames;
  out->rx_frames = gRxFrames;
  out->tx_bytes = gTxBytes;
  out->rx_bytes = gRxBytes;
  out->tx_dropped = gTxDropped;
  out->tx_ring_full = gTxRingDropped;
  out->tx_send_fail = gTxSendFail;
  out->rx_dropped = gRxDropped;
  out->reassembly_ok = reasm_.packets_ok;
  out->reassembly_timeout = reasm_.dropped_timeout;
}
