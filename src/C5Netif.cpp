// Fixed point-to-point Ethernet frames over SDIO, no ARP resolution.
#include "C5Netif.h"

#include <string.h>
#include <stdio.h>
#include <atomic>
#include "esp_attr.h"

#include "CaptureLog.h"
#include "C5Link.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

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

// Only pass ownership of a pbuf through the queue. Copying a full MTU
// twice under the FreeRTOS queue lock penalizes even a 54-byte TCP ACK.
std::atomic<TaskHandle_t> gPump{nullptr};
QueueHandle_t gRxQueue = nullptr;
TaskHandle_t gInputTask = nullptr;

uint8_t* txFrame();
// Same argument, one layer down: the fragment payload used to live on the
// tcpip thread's stack (1024 B out of a 2560 B stack) and overflowed it the
// first time a connection really went out the C5. Measured 2026-12-08.
uint8_t gFragPayload[PROTO_MAX_PAYLOAD];


// Counters live here rather than in the object so the static trampolines can
// reach them without a lookup. They are hit from the tcpip, input and link
// tasks, so every update is atomic and stats() takes an independent snapshot
// per field. A snapshot can straddle two instances of a concurrent transfer
// (the reader records the time gap); it must never be used to infer loss from
// that skew.
inline void countAdd(std::atomic<uint32_t>& counter, uint32_t n = 1) {
  counter.fetch_add(n, std::memory_order_relaxed);
}

inline uint32_t countLoad(const std::atomic<uint32_t>& counter) {
  return counter.load(std::memory_order_relaxed);
}

std::atomic<uint32_t> gTxFrames{0};
std::atomic<uint32_t> gRxFrames{0};
std::atomic<uint32_t> gTxBytes{0};
std::atomic<uint32_t> gRxBytes{0};
std::atomic<uint32_t> gTxDropped{0};
std::atomic<uint32_t> gRxDropped{0};
std::atomic<uint32_t> gReasmOk{0};
std::atomic<uint32_t> gReasmTimeout{0};

// Set once lwIP is ready to have packets injected. Before that the queue is
// dropped, because injecting into a netif that has not been brought up puts the
// frame on a path that silently discards it anyway.
std::atomic<bool> gCanInject{false};

// One entry in the RX queue. The pbuf travels between the link task and the
// input task; the generation ties it to the session that received it. end()
// bumps the generation, drains the queue, and the input task rejects any item
// whose generation no longer matches. That keeps an old pbuf out of the next
// session and gives every pbuf exactly one owner.
struct RxItem {
  struct pbuf* p;
  uint32_t generation;
};
std::atomic<uint32_t> gRxGeneration{0};
SemaphoreHandle_t gRxGate = nullptr;

// Serializes receive-side state changes (begin/end/poll expiry) with
// onFragment and the final generation check in inputTask. It is only held for
// short operations; lwIP input is posted, not run, inside tcpip_input().
class RxGateLock {
 public:
  explicit RxGateLock(SemaphoreHandle_t gate) : gate_(gate) {
    if (gate_ != nullptr && xSemaphoreTake(gate_, portMAX_DELAY) != pdTRUE) gate_ = nullptr;
  }
  ~RxGateLock() {
    if (gate_ != nullptr) xSemaphoreGive(gate_);
  }
  RxGateLock(const RxGateLock&) = delete;
  RxGateLock& operator=(const RxGateLock&) = delete;
  bool held() const { return gate_ != nullptr; }

 private:
  SemaphoreHandle_t gate_;
};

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
    countAdd(gTxDropped);
    return ERR_MEM;
  }

  // lwIP serializes the producer. The current head is unpublished until
  // output() has filled the metadata and advanced it with release ordering.
  uint8_t* frame = txFrame();
  if (!frame) { countAdd(gTxDropped); return ERR_MEM; }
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
    countAdd(gTxDropped);
    return ERR_BUF;
  }

  C5Netif& self = c5netifInstance();
  if (!self.output(frame, total)) {
    // output() owns the accounting for every refusal it makes (bad arguments
    // and a full ring). Counting again here made one ring-full refusal look
    // like two drops; a failure is attributed at exactly one layer.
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
  countAdd(gTxDropped);
  return ERR_IF;
}

// --- object ---------------------------------------------------------------

namespace {
// Defined next to the ring itself, further down: begin() needs it before the
// anonymous namespace that owns the ring is in scope.
bool txRingReady();
}  // namespace

bool C5Netif::begin(C5Link* link, CaptureLog* log) {
  if (started_.load(std::memory_order_acquire)) return true;
  if (link == nullptr) return false;
  link_ = link;
  log_ = log;
  proto_data_reasm_init(&reasm_);

  if (gRxQueue == nullptr) {
    gRxQueue = xQueueCreate(kRxQueueDepth, sizeof(RxItem));
    if (gRxQueue == nullptr) return false;
  }
  if (gRxGate == nullptr) {
    gRxGate = xSemaphoreCreateMutex();
    if (gRxGate == nullptr) return false;
  }

  // The netif itself has to live as long as lwIP's pointers do, so it is
  // allocated once and never freed: end() only tears the link down.
  auto* nif = static_cast<struct netif*>(calloc(1, sizeof(struct netif)));
  if (nif == nullptr) return false;

  ip4_addr_t ip = {};
  ip4_addr_t mask = {};
  ip4_addr_t gw = {};
  // Directly connected /30 for SDIO, independent of the upstream DHCP lease.
  IP4_ADDR(&ip, 10, 7, 0, 2);
  IP4_ADDR(&mask, 255, 255, 255, 252);
  IP4_ADDR(&gw, 10, 7, 0, 1);

  struct netif* added = nullptr;
  LOCK_TCPIP_CORE();
  added = netif_add(nif, &ip, &mask, &gw, nullptr, netifInit, tcpip_input);
  if (added != nullptr) netif_set_up(added);
  netif_set_default(nullptr);
  UNLOCK_TCPIP_CORE();
  if (added == nullptr) {
    free(nif);
    return false;
  }
  netif_ = added;
  // netif_add already installed the private address. Never queue a second
  // address write that can outlive a failed initialization.
  up_ip_ = ip4_addr_get_u32(&ip);
  up_mask_ = ip4_addr_get_u32(&mask);
  up_gw_ = ip4_addr_get_u32(&gw);

  if (gInputTask == nullptr) {
    // The input task exists because injecting from the SDIO poll task would put
    // lwIP's whole receive path (including any TCP wakeups) on the critical path
    // of the link's own housekeeping.
    if (xTaskCreate(inputTask, "c5netif", 4096, this, 7, &gInputTask) != pdPASS) {
      gInputTask = nullptr;
      LOCK_TCPIP_CORE();
      netif_set_down(added);
      netif_remove(added);
      UNLOCK_TCPIP_CORE();
      free(nif);
      netif_ = nullptr;
      return false;
    }
  }

  if (!txRingReady()) {
    LOCK_TCPIP_CORE();
    netif_set_down(added);
    netif_remove(added);
    UNLOCK_TCPIP_CORE();
    free(nif);
    netif_ = nullptr;
    return false;
  }

  // A begin starts a new receive generation. It is published under the RX
  // gate together with started_ so no fragment or input-task decision can
  // straddle the transition.
  {
    RxGateLock lock(gRxGate);
    gRxGeneration.fetch_add(1, std::memory_order_acq_rel);
    started_.store(true, std::memory_order_release);
    gCanInject.store(true, std::memory_order_release);
  }
  if (log_ != nullptr) {
    log_->add(CAP_HTTP, String("c5"), String("netif"), 0,
              String("uplink netif up, mtu ") + String(kMtu), 0);
  }
  return true;
}

void C5Netif::end() {
  if (gRxGate == nullptr) return;
  RxGateLock lock(gRxGate);
  if (!started_.load(std::memory_order_acquire)) return;
  // Stop accepting first, bump the generation so anything already in the
  // input task's hands is rejected, then drain and free queued pbufs. The
  // gate makes this transition indivisible with respect to onFragment and
  // inputTask's final generation check.
  gCanInject.store(false, std::memory_order_release);
  gRxGeneration.fetch_add(1, std::memory_order_acq_rel);
  started_.store(false, std::memory_order_release);
  if (netif_ != nullptr) {
    LOCK_TCPIP_CORE();
    netif_set_default(nullptr);
    dns_setserver(0, nullptr);
    dns_setserver(1, nullptr);
    last_lease_ = dns_from_c5_ = dns_secondary_ = route_checked_ms_ = 0;
    netif_set_down(static_cast<struct netif*>(netif_));
    UNLOCK_TCPIP_CORE();
  }
  if (gRxQueue != nullptr) {
    RxItem item{};
    while (xQueueReceive(gRxQueue, &item, 0) == pdTRUE) {
      if (item.p != nullptr) pbuf_free(item.p);
    }
  }
}

// Sender side, part one: park the frame. output() runs on the tcpip thread and
// the SDIO handle underneath C5Link is single-threaded, so the fragmenting and
// the CMD53 write both wait for drainTx() on the main loop. Dropping when the
// ring is full is deliberate: TCP retransmits, and holding the tcpip thread
// while SDIO catches up is how the stack runs out of pbufs.
namespace {
// A 64 KiB TCP send window can burst more than 44 full frames. Keep the
// queue in PSRAM so concurrent web transfers do not consume DMA memory.
#if CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY
constexpr size_t kTxSlots = 64;
#else
constexpr size_t kTxSlots = 24;
#endif
constexpr size_t kTxFrameMax = 1536;
struct TxFrame {
  uint16_t len;
  uint16_t packet_id;
  uint8_t data[kTxFrameMax];
};
TxFrame* gTxRing = nullptr;
std::atomic<uint8_t> gTxHead{0};  // written by the tcpip thread
std::atomic<uint8_t> gTxTail{0};  // written by the main loop
std::atomic<uint32_t> gTxQueued{0};
std::atomic<uint32_t> gTxRingDropped{0};
std::atomic<uint32_t> gTxSendFail{0};
std::atomic<uint32_t> gTxBatches{0},gTxDeferred{0},gTxQueuePeak{0};

uint8_t* txFrame() {
  return gTxRing ? gTxRing[gTxHead.load(std::memory_order_relaxed)].data : nullptr;
}

bool txRingReady() {
  if (gTxRing != nullptr) return true;
  const size_t bytes = kTxSlots * sizeof(TxFrame);
#if CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY
  EXT_RAM_BSS_ATTR static TxFrame slots[kTxSlots];
  gTxRing = slots;
  const char* where = "psram";
#else
  gTxRing = static_cast<TxFrame*>(
      heap_caps_calloc(kTxSlots, sizeof(TxFrame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  const char* where = "psram";
  if (gTxRing == nullptr) {
    gTxRing = static_cast<TxFrame*>(
        heap_caps_calloc(kTxSlots, sizeof(TxFrame), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    where = "internal";
  }
  if (gTxRing == nullptr) return false;
#endif
  printf("[c5net] tx ring %u slots, %u B from %s\n", (unsigned)kTxSlots,
                (unsigned)bytes, where);
  return true;
}
}  // namespace

bool C5Netif::output(const uint8_t* frame, size_t len) {
  if (gTxRing == nullptr || frame == nullptr || len == 0 || len > kTxFrameMax) {
    countAdd(gTxDropped);
    return false;
  }
  const uint8_t head = gTxHead.load(std::memory_order_relaxed);
  const uint8_t next = (uint8_t)((head + 1) % kTxSlots);
  if (next == gTxTail.load(std::memory_order_acquire)) {
    // One ring-full refusal has one attribution: tx_ring_full records why,
    // tx_dropped records the total. netifOutput() does not add another count
    // when this returns false.
    countAdd(gTxRingDropped);
    countAdd(gTxDropped);
    return false;
  }
  TxFrame& slot = gTxRing[head];
  slot.len = (uint16_t)len;
  slot.packet_id = takePacketId();
  if (slot.data != frame) memcpy(slot.data, frame, len);
  gTxHead.store(next, std::memory_order_release);
  countAdd(gTxQueued);
  const uint32_t depth=(next+kTxSlots-gTxTail.load(std::memory_order_acquire))%kTxSlots;
  uint32_t peak=gTxQueuePeak.load(std::memory_order_relaxed);
  while(depth>peak && !gTxQueuePeak.compare_exchange_weak(peak,depth,std::memory_order_relaxed)) {}
  // The tcpip thread queues the frame, but only the net task touches ESSL.
  if (TaskHandle_t task = gPump.load()) xTaskNotifyGive(task);
  return true;
}

bool C5Netif::txPending() const {
  return gTxTail.load(std::memory_order_acquire)!=gTxHead.load(std::memory_order_acquire);
}

void C5Netif::drainTx() {
  if (!started_.load(std::memory_order_acquire)) return;
  if(link_ && link_->ready() && link_->batchEnabled()) {
    DMA_ATTR static uint8_t batch[SDIO_BATCH_MAX];
    const uint32_t started=micros();
    do {
      uint8_t tail=gTxTail.load(std::memory_order_relaxed);
      const uint8_t head=gTxHead.load(std::memory_order_acquire);
      uint32_t frames=0,bytes=0;
      size_t used=0;
      while(tail!=head) {
        const TxFrame& slot=gTxRing[tail];
        size_t n=sdio_pack_data(batch+used,link_->batchLimit()-used,
                                slot.packet_id,slot.data,slot.len);
        if(!n) break;
        used+=n; ++frames; bytes+=slot.len;
        tail=(tail+1)%kTxSlots;
      }
      if(!used) return;
      const auto result=link_->sendDataBatch(batch,used);
      if(result==C5Link::BatchResult::Busy) {
        // No CMD53 write happened. Keep every frame queued and service RX;
        // the C5 receive task will replenish credits without a TCP retransmit.
        countAdd(gTxDeferred); return;
      }
      if(result==C5Link::BatchResult::Sent) {
        countAdd(gTxFrames,frames); countAdd(gTxBytes,bytes); countAdd(gTxBatches);
      } else { countAdd(gTxDropped,frames); countAdd(gTxSendFail,frames); }
      gTxTail.store(tail,std::memory_order_release);
      if(result==C5Link::BatchResult::Failed) return;
    } while(micros()-started<2000);
    return;
  }
  // A 1,500 B frame is three or four PROTO_MSG_DATA fragments, and each one is a
  // 5 ms CMD53 write at worst. Draining exactly one frame per poll therefore
  // cannot keep up with the tcpip thread: on 2026-12-11 the counters read
  // tx_frames 56 / tx_ring_full 38 / tx_send_fail 0 - every single drop was the
  // 6-slot ring filling up, and a ring-full drop costs a TCP retransmit. Spend a
  // short budget here instead, then hand the loop back so HTTP still runs.
  constexpr uint32_t kDrainBudgetUs = 18000;
  const uint32_t start = micros();
  for (;;) {
    const uint8_t tail = gTxTail.load(std::memory_order_relaxed);
    if (tail == gTxHead.load(std::memory_order_acquire)) return;
    if (micros() - start >= kDrainBudgetUs) return;
    // While the link is down every write would fail and the frame would be lost
    // for good; leaving it in the ring lets the next poll try again (and a ring
    // that stays full is visible as tx_ring_full, not as a silent hole).
    if (link_ == nullptr || !link_->ready()) return;
    const TxFrame& slot = gTxRing[tail];
    const uint32_t frameReserveUs=slot.len>PROTO_DATA_MAX_FRAG?10000:5000;
    if(micros()-start+frameReserveUs>kDrainBudgetUs)return;

    struct Ctx {
      C5Netif* self;
      uint16_t packet_id;
      uint32_t sent;
      uint32_t dropped;
      uint32_t started;
    } ctx = {this, slot.packet_id, 0, 0, start};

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
            // A CMD53 may wait 5 ms. Preserve the receive/heartbeat budget
            // even when retries or the fragment ABORT callback run.
            if (micros() - c->started > 13000) break;
            ok = c->self->sendFragmentPayload(payload, total);
            if (!ok && attempt < 2 && micros() - c->started < 12000) delay(1);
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
      // One failed frame increments each counter once, regardless of how many
      // fragments were retried or how many ABORT attempts were sent.
      countAdd(gTxDropped);
      countAdd(gTxSendFail);
      // One line a second: the counters in /api/status say "lots of drops" but
      // not why, and this is the only place that knows the fragment count.
      const uint32_t now = static_cast<uint32_t>(millis());
      static uint32_t s_last_ms = 0;
      if (now - s_last_ms >= 1000) {
        s_last_ms = now;
        printf("[c5net] tx fail len=%u frags=%u sent=%lu dropped=%lu link=%d\n",
                      (unsigned)slot.len, (unsigned)frags, (unsigned long)ctx.sent,
                      (unsigned long)ctx.dropped, link_ != nullptr && link_->ready() ? 1 : 0);
      }
    } else {
      countAdd(gTxFrames);
      countAdd(gTxBytes, (uint32_t)slot.len);
    }
    gTxTail.store((uint8_t)((tail + 1) % kTxSlots), std::memory_order_release);
    if (micros() - start >= kDrainBudgetUs) return;
  }
}

// Downlink entry point, called from C5Link::poll through the IpSink hook. The
// payload is one fragment: header then bytes.
bool C5Netif::onFragment(const uint8_t* payload, size_t len) {
  C5Netif& self = c5netifInstance();
  if (gRxGate == nullptr) return false;
  RxGateLock lock(gRxGate);
  if (!lock.held()) return false;
  if (!gCanInject.load(std::memory_order_acquire)) return false;
  if (payload == nullptr || len < PROTO_DATA_HDR_LEN) {
    countAdd(gRxDropped);
    return false;
  }
  // Capture the generation once. Every pbuf created from these fragments is
  // tagged with the session that accepted them, never with a later session
  // that happens to be active when the input task looks at the queue.
  const uint32_t generation = gRxGeneration.load(std::memory_order_acquire);

  proto_data_hdr_t hdr;
  memcpy(&hdr, payload, PROTO_DATA_HDR_LEN);

  const uint8_t* frame = nullptr;
  size_t frameLen = 0;
  // reasm_.dropped_timeout also moves when all reassembly slots are occupied;
  // mirror that delta into the atomic snapshot source.
  const uint32_t timeoutsBefore = self.reasm_.dropped_timeout;
  const bool complete = proto_data_reasm_feed(&self.reasm_, &hdr, payload + PROTO_DATA_HDR_LEN,
                                             len - PROTO_DATA_HDR_LEN,
                                             (uint32_t)millis(), &frame, &frameLen);
  const uint32_t timeoutDelta = self.reasm_.dropped_timeout - timeoutsBefore;
  if (timeoutDelta != 0) countAdd(gReasmTimeout, timeoutDelta);
  if (!complete) {
    // Not an error: most fragments are not the last one.
    if (hdr.flags & PROTO_DATA_F_ABORT) countAdd(gRxDropped);
    return true;
  }
  countAdd(gReasmOk);

  if (!gCanInject.load(std::memory_order_acquire) || gRxQueue == nullptr) {
    countAdd(gRxDropped);
    return false;
  }

  struct pbuf* p = pbuf_alloc(PBUF_RAW, frameLen, PBUF_POOL);
  if (p == nullptr) {
    countAdd(gRxDropped);
    return false;
  }
  if (pbuf_take(p, frame, frameLen) != ERR_OK) {
    pbuf_free(p);
    countAdd(gRxDropped);
    return false;
  }
  RxItem item{p, generation};
  if (xQueueSend(gRxQueue, &item, 0) != pdTRUE) {
    pbuf_free(p);
    countAdd(gRxDropped);
    return false;
  }
  return true;
}

// Called by the sole SDIO pump under linkMutex. Apply a changed lease on this
// poll, and only take the lwIP lock twice a second in steady state. The AP
// subnet stays directly connected even when no default route exists.
void C5Netif::refreshRoute() {
  if (!netif_) return;
  proto_ipinfo_t info{};
  if (!link_ || !link_->ready() || !link_->ipInfo(&info) || !info.ip) info = {};
  const uint32_t now = millis();
  const bool changed = info.ip != last_lease_ || info.dns_primary != dns_from_c5_ ||
                       info.dns_secondary != dns_secondary_;
  if (!changed && route_checked_ms_ && now - route_checked_ms_ < 500) return;
  auto* want = info.ip ? static_cast<struct netif*>(netif_) : nullptr;
  LOCK_TCPIP_CORE();
  if (netif_default != want) netif_set_default(want);
  if (changed || !route_checked_ms_) {
    ip_addr_t primary{}, secondary{};
    ip_addr_set_ip4_u32(&primary, info.dns_primary);
    ip_addr_set_ip4_u32(&secondary, info.dns_secondary);
    dns_setserver(0, &primary);
    dns_setserver(1, &secondary);
  }
  UNLOCK_TCPIP_CORE();
  last_lease_ = info.ip;
  dns_from_c5_ = info.dns_primary;
  dns_secondary_ = info.dns_secondary;
    route_checked_ms_ = now;
}

void C5Netif::claimDefaultRoute() {
  if (!netif_ || !link_ || !link_->ready()) return;
  proto_ipinfo_t info{};
  if (!link_->ipInfo(&info) || !info.ip) return;
  auto* want = static_cast<struct netif*>(netif_);
  LOCK_TCPIP_CORE();
  if (netif_default != want) netif_set_default(want);
  UNLOCK_TCPIP_CORE();
}

void C5Netif::waitForTraffic(uint32_t waitMs) {
  if (!gPump.load()) gPump.store(xTaskGetCurrentTaskHandle());
  // Even a continuously nonempty transmit queue must let the idle task run.
  static uint32_t lastYield = 0;
  if (millis() - lastYield >= 20) {
    vTaskDelay(1);
    lastYield = millis();
    if (waitMs <= 1) return;
    --waitMs;
  }
  ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(waitMs));
}

void C5Netif::poll() {
  if (!started_.load(std::memory_order_acquire)) return;
  // Half-assembled packets whose sender went silent hold slots forever
  // otherwise; one sweep per poll is cheap (8 slot timestamps).
  if (gRxGate != nullptr) {
    RxGateLock lock(gRxGate);
    if (!lock.held() || !started_.load(std::memory_order_acquire)) return;
    const size_t expired = proto_data_reasm_expire(&reasm_, (uint32_t)millis());
    if (expired > 0) countAdd(gReasmTimeout, (uint32_t)expired);
  }

  refreshRoute();
  drainTx();

  // The address on this netif is now a fixed private one (10.7.0.2/30), not the
  // lease the C5 holds. Since Phase 1.6's L3 step the C5 runs a private netif
  // for us (10.7.0.1) and NATs us out of its station interface, so adopting the
  // lease here would point our route at an address that is no longer ours: the
  // C5's own stack owns it.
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

bool C5Netif::deviceName(char* name, size_t cap) const {
  if (name == nullptr || cap < NETIF_NAMESIZE || !started_ || netif_ == nullptr) return false;
  const struct netif* const nif = static_cast<const struct netif*>(netif_);
  // lwIP's netif_find() parses the numeric suffix after the two name bytes.
  // Passing only "c5" returns ENODEV, so a source-address-only bind would
  // leave the socket to the kernel's default route (which can be the S3 STA).
  const int n = snprintf(name, cap, "%c%c%u", nif->name[0], nif->name[1],
                         static_cast<unsigned>(nif->num));
  return n > 0 && static_cast<size_t>(n) < cap;
}

bool C5Netif::isDefaultRoute() const {
  if (netif_ == nullptr) return false;
  const struct netif* const nif = static_cast<const struct netif*>(netif_);
  LOCK_TCPIP_CORE();
  const bool selected = netif_default == nif;
  UNLOCK_TCPIP_CORE();
  return selected;
}

void C5Netif::inputTask(void* arg) {
  (void)arg;
  for (;;) {
    RxItem item{};
    if (xQueueReceive(gRxQueue, &item, portMAX_DELAY) != pdTRUE) continue;
    struct pbuf* p = item.p;
    if (p == nullptr) continue;
    bool delivered = false;
    uint16_t len = 0;
    {
      RxGateLock lock(gRxGate);
      const bool current =
          lock.held() && gCanInject.load(std::memory_order_acquire) &&
          item.generation == gRxGeneration.load(std::memory_order_acquire);
      if (!current) {
        // Either reception stopped, or a later session has started. Free the
        // old pbuf right here; ownership never passes to lwIP.
        pbuf_free(p);
      } else {
        len = p->tot_len;  // ownership transfers at nif->input()
        C5Netif& self = c5netifInstance();
        struct netif* nif = static_cast<struct netif*>(self.netif_);
        // `input` is tcpip_input, not netif_input: it hands the frame to lwIP's
        // tcpip thread instead of running the IP stack on this task. Calling
        // netif_input here would mutate lwIP's state from a task the stack does
        // not know about, and the corruption would surface later as a random crash.
        if (nif == nullptr || nif->input == nullptr || nif->input(p, nif) != ERR_OK) {
          pbuf_free(p);
          countAdd(gRxDropped);
        } else {
          delivered = true;
        }
      }
    }
    if (delivered) {
      countAdd(gRxFrames);
      countAdd(gRxBytes, len);
    }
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
  // Each field is an independent atomic load. The snapshot is not a single
  // cross-field instant: the caller must take a later sample at a quiescent
  // point before checking an accounting equation, and must not infer loss
  // from a concurrent sample that straddles two updates.
  out->tx_frames = countLoad(gTxFrames);
  out->rx_frames = countLoad(gRxFrames);
  out->tx_bytes = countLoad(gTxBytes);
  out->rx_bytes = countLoad(gRxBytes);
  out->tx_dropped = countLoad(gTxDropped);
  out->tx_ring_full = countLoad(gTxRingDropped);
  out->tx_send_fail = countLoad(gTxSendFail);
  out->rx_dropped = countLoad(gRxDropped);
  out->reassembly_ok = countLoad(gReasmOk);
  out->reassembly_timeout = countLoad(gReasmTimeout);
  out->tx_batches=countLoad(gTxBatches);
  out->tx_deferred=countLoad(gTxDeferred);
  out->tx_queue_depth=(gTxHead.load(std::memory_order_acquire)+kTxSlots-
                       gTxTail.load(std::memory_order_acquire))%kTxSlots;
  out->tx_queue_peak=countLoad(gTxQueuePeak);
}
