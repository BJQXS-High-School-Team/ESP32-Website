#pragma once

// The S3 half of the SDIO link to the ESP32-C5.
//
// Two layers live behind this header so they can be read and tested separately:
//
//   C5Link     (src/C5Link.cpp)            - the wire: SDMMC host, the ESP
//                                            serial slave link packet layer, the
//                                            reset line. Moves opaque byte
//                                            strings; does not know what a scan
//                                            result is.
//   c5link_core (protocol/c5link_core.c)   - the policy: handshake, heartbeat,
//                                            degradation, backoff, reset. Pure
//                                            C, no Arduino, unit tested on a PC
//                                            with a fake clock.
//
// Callers (NetManager, the monitor page, the Phase 1.4 IP netif) see events and
// send commands; they never touch an SDMMC register, which is what GOAL.md §4.4
// requires.
#include "NativeText.h"
#include <atomic>

#include "c5link_core.h"
#include "proto_codec.h"
#include "sdio_transport.h"

class CaptureLog;

// Pins. The C5 half is fixed in silicon (soc/esp32c5/include/soc/sdio_slave_pins.h:
// CLK 9, CMD 10, D0 8, D1 7, D2 14, D3 13); the S3 half is not, because
// soc/esp32s3/include/soc/sdmmc_pins.h says the S3 routes SDMMC through the GPIO
// matrix ("kept for compatibility only"), so any six free pads will do.
//
// THE DEFAULTS BELOW ARE NOT THE FINISHED BOARD. The board in the repo
// (hardware/ESP32S3C5-48x42.epro, assembled 2026-12-12) carries the DOIT
// ESPC5-12E-H4 pad order, whose S3 side is CLK 12 / CMD 11 / D0 13 / D1 14 /
// D2 9 / D3 10 -- one digit apart from these defaults on *every* line, which is
// why it looks plausible and fails completely: CMD lands on the board's CLK pad
// and vice versa, so CMD5 never gets an answer and every clock rung dies with
// sdmmc_init_ocr 0x107 while the C5 happily prints "slave up". The PCB
// environments in platformio.ini override all six with -D PIN_SDIO_*; these
// 11/12/10/9/13/14 defaults are kept for the WT0132C5 carrier and for the host
// tests, which never touch a real bus.
//
// History: they were once the slot-1 IOMUX defaults (14/15/2/4/12/13), then the
// WT0132C5 order, and neither matched this board.
#ifndef PIN_SDIO_CLK
#define PIN_SDIO_CLK 11
#endif
#ifndef PIN_SDIO_CMD
#define PIN_SDIO_CMD 12
#endif
#ifndef PIN_SDIO_D0
#define PIN_SDIO_D0 10
#endif
#ifndef PIN_SDIO_D1
#define PIN_SDIO_D1 9
#endif
#ifndef PIN_SDIO_D2
#define PIN_SDIO_D2 13
#endif
#ifndef PIN_SDIO_D3
#define PIN_SDIO_D3 14
#endif
// Active-high reset of the C5. A negative value means "no reset line wired", in
// which case a dead coprocessor can only be recovered by a power cycle - the
// state machine still works, it just cannot fix it.
#ifndef PIN_C5_RESET
#define PIN_C5_RESET 42
#endif
// The slave's per-packet receive buffer (sdio_link.c LINK_RECV_BUF_SIZE). The
// host needs it to split large sends into packets the slave can accept.
#ifndef C5_SDIO_RECV_BUF
#define C5_SDIO_RECV_BUF 128
#endif

class C5Link {
 public:
  // Why begin() failed, so a missing coprocessor is a diagnosable state instead
  // of a silent no-op.
  enum BeginResult : uint8_t {
    kOk = 0,
    kAlreadyStarted,
    kHostInitFailed,
    kCardInitFailed,
    kEsslInitFailed,
    kNoResetPin,
  };

  // Releases the C5 from reset and brings up the SDMMC host. Safe to call
  // again after a failure: poll() retries every 5 s on its own.
  void begin(CaptureLog* log);
  // Drains the receive queue, then advances the state machine. Call it from one
  // dedicated task; it is cheap but not reentrant.
  void poll();
  // 备份导出/恢复期间把链路安静下来：SDMMC 传输入是关缓存跑的，一次 flash 读
  // 等不到窗口就会被任务看门狗抓走（2026-12-08 实测 abort 落在
  // `fs_size (src/StorageService.cpp:111)`）。quiet(true) 只是让 poll() 不再
  // 碰总线；从机那边的发送缓冲会自然堆着，恢复之后照常读走。
  void quiet(bool on);
  void end();

  // Caller holds linkMutex, as for the other link snapshots. Time includes
  // driver/scheduler overhead, NOT just physical wire occupancy.
  struct IoStats {
    uint32_t rx_calls=0, rx_empty=0, tx_calls=0, tx_busy=0;
    uint64_t rx_bytes=0, tx_bytes=0, rx_us=0, tx_us=0;
  };
  IoStats ioStats() const { return io_; }
  bool peerStream() const { return peer_stream_; }
  bool started() const { return started_; }
  BeginResult lastResult() const { return last_result_; }
  c5link_state_t state() const { return c5link_state(&core_); }
  const char* stateName() const { return c5link_state_name(state()); }
  // started_ 也算进来：没有主机控制器就没有链路，状态机里残留的 READY 不算数。
  bool ready() const { return started_ && c5link_is_ready(&core_); }
  bool degraded() const { return state() == C5LINK_DEGRADED; }

  // Commands. All return false when the link is not READY, so callers can fall
  // back to the local radio instead of waiting on a dead bus.
  bool scan();
  bool connect(const char* ssid, size_t ssid_len, const char* pass, size_t pass_len);
  // Rejoin the uplink using the credentials the C5 already stored. False when the
  // link is not READY.
  bool reconnect();
  bool disconnect();
  bool requestState();
  bool requestIpInfo();
  bool requestStats();

  // Raw uplink for the data plane. payload is one PROTO_MSG_DATA body - the
  // fragment header plus its bytes - and must fit one frame; fragmenting a
  // packet is C5Netif's job, because it is the layer that knows the MTU.
  bool sendData(const uint8_t* payload, size_t len);
  enum class BatchResult { Sent, Busy, Failed };
  BatchResult sendDataBatch(const uint8_t* data,size_t len);
  bool batchEnabled() const { return batch_limit_ >= SDIO_DATA_PACKET_MAX; }
  size_t batchLimit() const { return batch_limit_; }
  uint16_t peerRxBuffer() const { return peer_rx_buffer_; }
  bool receivePending() const { return receive_pending_; }
  // Downlink hook: the core emits C5LINK_EV_DATA and the packet is handed to
  // this callback. Return false to drop it (counted as a drop).
  using IpSink = bool (*)(const uint8_t* packet, size_t len);
  void onIpPacket(IpSink sink) { ip_sink_ = sink; }

  // Latest snapshots. The C5 answers asynchronously, so these return whatever
  // arrived last plus a flag saying whether anything ever did.
  bool staState(proto_sta_state_t* out) const;
  bool remoteHeap(uint32_t* bytes) const;
  bool ipInfo(proto_ipinfo_t* out) const;
  bool remoteStats(proto_link_stats_t* out) const;

  // 最近一次扫描的结果。扫描是"发出去就不管"的命令，结果一条一条异步回来
  // （C5LINK_EV_SCAN_ENTRY），所以这里留一份快照，让 HTTP 侧能一次读完。
  // 16 条封顶：一块板子上跑的人看的是"附近有没有 5 GHz"，不是做频谱分析。
  static const int kScanMax = 16;
  void clearScan() { scan_count_ = 0; }
  int scanEntries(proto_scan_entry_t* out, int max) const;
  uint32_t scanAtMs() const { return scan_at_ms_; }
  const char* scanState() const;
  uint16_t scanSeq() const { return scan_seq_; }
  bool scanPartial() const { return scan_partial_; }
  uint8_t scanError() const { return scan_error_; }
  int scanCount() const { return scan_count_; }
  void localStats(proto_link_stats_t* out) const { c5link_counters(&core_, out); }
  uint8_t peerVersion() const { return core_.peer_version; }
  bool versionOk() const { return core_.version_ok; }
  uint32_t resets() const { return resets_; }
  // The clock and width that actually latched a card, 0 until one did. On jumper
  // wires this is a measurement, not a constant: /api/status reports it so the
  // next person knows what this particular lash-up can do.
  int sdioKhz() const { return sdio_khz_; }
  int sdioWidth() const { return sdio_width_; }
  uint32_t downlinkDropped() const { return downlink_dropped_; }
  uint16_t rttUs() const { return core_.rtt_us; }

  // A deliberate reconnect (the user changed the uplink): renegotiate from
  // scratch without counting it as a link failure.
  void retrySoon(){next_retry_ms_=nowMs();}
  void restart() { c5link_restart(&core_, nowMs()); }

  // --- plumbing for the static callbacks -------------------------------------
  static C5Link& instance();
  int rawSend(const uint8_t* frame, size_t len);
  void rawReset();
  void handleEvent(const c5link_event_t* ev);

 private:
  friend void c5linkBridgeState(void*, c5link_state_t, c5link_state_t);
  friend void c5linkBridgeEvent(void*, const c5link_event_t*);
  friend int c5linkBridgeSend(void*, const uint8_t*, size_t);
  friend void c5linkBridgeReset(void*);

  static uint32_t nowMs();

  bool started_ = false;
  // 计数而不是布尔：SyncStore::exportBundle 里还会调 scanLocked()，内层退出时
  // 不能把外层的静默一起撤掉（2026-12-08 实测外层导出因此被重新打断）。
  std::atomic<int> quiet_depth_{0};
    // The controller is not free just because the link is down: a probe that
    // failed half way still holds it, and sdmmc_host_init() then answers
    // ESP_ERR_INVALID_STATE forever. Everything that takes the host must be
    // able to give it back, so the state lives here instead of in the call stack.
    bool host_inited_ = false;
  BeginResult last_result_ = kOk;
  c5link_t core_{};
  CaptureLog* log_ = nullptr;
  IpSink ip_sink_ = nullptr;
  // Held as void* so this header does not drag the SDMMC/ESSL headers into
  // every translation unit that only wants to ask "is the uplink up?".
  void* essl_ = nullptr;
  void* card_ = nullptr;
  IoStats io_{};
  bool peer_stream_ = false;
  sdio_stream_t rx_stream_{};
  size_t batch_limit_ = 0;
  uint16_t peer_rx_buffer_ = C5_SDIO_RECV_BUF;
  bool receive_pending_ = false;
  uint32_t resets_ = 0;
  uint32_t downlink_dropped_ = 0;
  uint32_t next_retry_ms_ = 0;
  // Grows with every failed ladder so an unwired bus stops monopolising the
  // SDMMC controller (and the watchdog window) every five seconds.
  uint32_t retry_ms_ = 60000;
  // Consecutive failed ladders. After kLadderTries the retry timer stops: an
  // absent coprocessor is a wiring question, and each attempt risks a reboot.
  uint8_t ladder_fails_ = 0;
  // Consecutive failed reads on a link that came up. Card init can succeed while
  // function-1 access still times out (a slave that is not serving packets), and
  // each failed read costs ~120 ms inside the SDIO driver, so the drain loop has to
  // be able to give up rather than spin on a link that will never answer.
  uint16_t recv_fails_ = 0;
  volatile bool probing_ = false;
  int sdio_khz_ = 0;
  int sdio_width_ = 0;
  bool fallback_to_1bit_ = false;
  // 40 MHz is above what this link was born on (20 MHz), so it is on probation:
  // the ladder may pick it, but one young death at that clock drops the rest of
  // the boot to the rung below (see the drop paths in poll()/rawReset()). A clock
  // that enumerates and then dies under load must not be re-chosen on every retry.
  uint32_t link_up_ms_ = 0;
  bool high_speed_vetoed_ = false;  // 40 MHz proven bad: skip it until reboot
  // Start at a value no BeginResult can equal, so the very first failure is
  // always logged; every identical retry after it is counted, not printed.
  int logged_result_ = -1;
  uint32_t quiet_retries_ = 0;

  uint32_t remote_heap_bytes_ = 0;
  uint32_t remote_heap_ms_ = 0;
  bool sta_state_seen_ = false;
  bool ipinfo_seen_ = false;
  uint32_t lease_seen_ms_ = 0;
  // Lease poll cadence. The C5 never volunteers one: only CMD_IPINFO makes it
  // answer, and until it does, the portal has no way to recognise http://<lease>/.
  uint32_t ipinfo_ms_ = 0;
  bool stats_seen_ = false;
  proto_sta_state_t sta_state_{};
  proto_ipinfo_t ipinfo_{};
  proto_link_stats_t remote_stats_{};
  proto_scan_entry_t scan_[kScanMax] = {};
  int scan_count_ = 0;
  uint32_t scan_at_ms_ = 0;
  enum ScanState : uint8_t { kScanIdle, kScanRunning, kScanDone, kScanFailed };
  ScanState scan_state_ = kScanIdle;
  uint32_t scan_started_ms_ = 0;
  uint16_t scan_seq_ = 0;
  bool scan_ack_seen_ = false;
  uint8_t scan_error_ = 0;
  bool scan_partial_ = false;

  void logLine(const char* fmt, ...);
  // climb=true 时不接受第一级成功：每过一级就拆掉重来，爬到第一级失败为止，
  // 最后再用剩下的最好那一级把链路建起来（用户 1M 起逐级上调的要求）。
  // leaveDown=true 只量不建：4-bit 的爬梯（probe?mode=climb4）跑完就把总线让出来，
  // 不用"最高能通的那一级再开一次"那套逻辑——4-bit 目前每一级都站不住，
  // 留着链路只会让下一次 probe 从半死状态开始。
  BeginResult tryStart(int firstRung = 0, bool climb = false, bool leaveDown = false);
  // climb 时每一级的结果（0 = 成功），给 probe 的 JSON 用。最多 8 级。
  int rung_khz_[8] = {};
  int rung_width_[8] = {};
  int rung_err_[8] = {};
  // 同一级上的"写"结果（CMD53 写 12 字节进发送窗口）。读通写不通是 4-bit 的
  // 全部症状，所以每一级都要把两个方向分开记：0 = 写也通，-1 = 枚举没过。
  int rung_write_[8] = {};
  // 两个功能 1 寄存器的读结果：0x44 令牌计数（发送前必读）、0x60 PKT_LEN。
  // 4-bit 下 send 失败时，要能一眼看出是"写坏了"还是"读计数器就坏了"。
  int rung_rd44_[8] = {};
  int rung_rd60_[8] = {};
  // 0 = 1-bit 爬梯（默认），1 = 4-bit 爬梯。只影响 climb 模式选哪张表。
  int climb_style_ = 0;
  int last_rd44_ = 0;
  int last_rd60_ = 0;
  int rung_count_ = 0;
  // 打开 SDIO function 1（CCCR FN_ENABLE 的 bit1 + FBR 块大小）。枚举和
  // essl_sdio_init_dev() 都不碰这一步，缺了它第一条 CMD53 就回 0x107。
  bool openFunction1(void* card);
  String senseBus(const char* mode = "up");
  bool rawSendEncoded(uint8_t type, const void* payload, size_t payload_len);
};
