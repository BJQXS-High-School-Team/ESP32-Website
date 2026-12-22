#include <lwip/ip4_addr.h>
#pragma once

// The S3 half of the data plane: an lwIP netif whose far side is the C5's
// station radio, reached over SDIO.
//
// The topology, because it is easy to get backwards:
//
//   AP clients --(2.4 GHz, softAP)--> S3 lwIP --(this netif)--> SDIO --> C5 -->
//   802.11 station --> upstream router --> internet
//
// The S3 keeps running the soft AP and its own lwIP; there is no ethernet netif
// in between, so this class registers one itself. Packets lwIP routes toward the
// uplink land in `output`, get fragmented, and ride PROTO_MSG_DATA to the C5.
// Frames the C5 pulls off its radio come back in fragments, get reassembled, and
// are injected as if they had arrived on this netif.
//
// Deliberately no sockets, no TLS, no knowledge of anything above IP: it moves
// bytes and counts them.
#include "NativeText.h"
#include <atomic>

#include "proto_data.h"

class C5Link;
class CaptureLog;

// lwIP's own types, included rather than forward declared: err_t is a plain
// typedef (not a struct), and the trampolines below need the real signatures to
// match or the netif refuses them at compile time.
extern "C" {
#include "lwip/err.h"
#include "lwip/pbuf.h"
}

struct netif;

class C5Netif {
 public:
  // Registers the netif with lwIP and starts handing its output to `link`.
  // Returns false if lwIP refused the netif, which only happens when the
  // interface table is full.
  bool begin(C5Link* link, CaptureLog* log);
  void end();

  // Called from the link's poll task. Two jobs: inject whatever the C5 pushed
  // down, and expire half-assembled packets whose sender went quiet.
  void poll();
  // Drains the frames output() parked for this task. TX cannot run on the
  // tcpip thread: the SDIO handle is single-threaded and C5Link::poll()
  // already drives it from the main loop.
  void drainTx();
  void waitForTraffic(uint32_t waitMs);
  bool txPending() const;
  // Only a live C5 lease may install a default route.
  void refreshRoute();
  // Station DHCP must not steal the system default route from the C5 NAPT
  // data plane. STA sockets remain bound to their own source address.
  void claimDefaultRoute();


  bool started() const { return started_.load(std::memory_order_acquire); }

  // Downlink entry point, wired to C5Link::onIpPacket. Runs on whatever task
  // drains the SDIO queue, so it only copies and queues.
  static bool onFragment(const uint8_t* payload, size_t len);

  // Counters for /api/status. Names mirror the direction as seen from the AP
  // client: "tx" leaves through the C5's radio, "rx" arrives from it.
  struct Stats {
    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t tx_dropped;  // refused by the link or too large for the MTU
    uint32_t tx_ring_full;   // the 6-slot ring was still full: the main loop never got to it
    uint32_t tx_send_fail;    // drainTx ran, but a PROTO_MSG_DATA fragment would not go out
    uint32_t rx_dropped;  // malformed fragment, or reassembly refused it
    uint32_t reassembly_ok;
    uint32_t reassembly_timeout;
    uint32_t tx_batches;
    uint32_t tx_deferred;
    uint32_t tx_queue_depth;
    uint32_t tx_queue_peak;
  };
  void stats(Stats* out) const;

  uint16_t mtu() const { return kMtu; }

  // The uplink's own address as the C5 reported it (its DHCP lease), kept in
  // network byte order. This is what makes the interface routable: a connection
  // bound to this address is the only one lwIP can be sure leaves through the C5.
  // This netif's own IPv4 address (10.7.0.2), network byte order. A socket that
  // has to leave through the C5 must name it before connect(): with an
  // unspecified source lwIP's ip4_route_src() hook finds nothing and
  // tcp_connect() bails out with ERR_RTE without sending a frame.
  bool localAddr(uint32_t* addr) const;
  // The name lwIP's SO_BINDTODEVICE/netif_find() actually expects. lwIP
  // formats interface names as two characters plus netif->num (for example
  // "c53"), not just the two-character prefix registered by netifInit.
  bool deviceName(char* name, size_t cap) const;
  // True while lwIP would send an off-subnet packet out this netif.
  bool isDefaultRoute() const;
  bool uplinkAddr(uint32_t* ip, uint32_t* mask, uint32_t* gw) const;

 private:
  // 1500 is the ethernet MTU and what every AP client will negotiate; the extra
  // 18 bytes of L2 header make up the 1518-byte frames the reassembler accepts.
  static constexpr uint16_t kMtu = 1500;

  // Depth of the queue between the SDIO poll task and the lwIP input thread.
  // Deep enough to absorb a burst of a couple of full-size packets, shallow
  // enough that a stalled consumer drops instead of growing the heap.
  static constexpr uint32_t kRxQueueDepth = 6;

  std::atomic<bool> started_{false};
  void* netif_ = nullptr;  // struct netif*, held as void* to keep lwIP out of the header
  uint32_t last_lease_ = 0;
  uint32_t route_checked_ms_ = 0;
  // Resolver learned from the coprocessor's lease, and the value we last
  // programmed into lwIP (0 = never). With the uplink on the C5 there is no
  // DHCP on this chip to hand us one.
  uint32_t dns_from_c5_ = 0, dns_secondary_ = 0;
  // What the C5's lease said, and what we last handed to lwIP. Kept apart so
  // poll() only pays for netif_set_addr when the answer actually changed.
  uint32_t up_ip_ = 0;
  uint32_t up_mask_ = 0;
  uint32_t up_gw_ = 0;
  C5Link* link_ = nullptr;
  CaptureLog* log_ = nullptr;
  proto_data_reasm_t reasm_{};
  uint16_t next_packet_id_ = 1;
  mutable Stats stats_{};

 public:
  // The fragmenter's callback needs the link and the packet id; a plain public
  // entry point keeps the lambda in the .cpp from needing friendship.
  bool sendFragmentPayload(const uint8_t* payload, size_t len);

  bool output(const uint8_t* frame, size_t len);
  void pump();
  uint16_t takePacketId();

  // Static trampolines: lwIP is C and takes function pointers.
  static err_t netifOutput(struct netif* nif, struct pbuf* p, const ip4_addr_t* ipaddr);
  static err_t netifInit(struct netif* nif);
  static err_t linkOutput(struct netif* nif, struct pbuf* p);
  // Drains the receive queue into lwIP. Owns its own task because injecting on
  // the SDIO pump would put lwIP's receive path on the link's critical path.
  static void inputTask(void* arg);
  friend C5Netif& c5netifInstance();
};

// The firmware has exactly one uplink; lwIP's callbacks are C function pointers
// with no context argument, so a singleton is not a shortcut here - it is the
// only way to reach the object.
C5Netif& c5netifInstance();
