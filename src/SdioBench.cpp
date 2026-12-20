// Local diagnostic build only. The echo peer is the C5 end of the board's
// private /30, not a Wi-Fi host. No public HTTP endpoint or configurable target.
#include <esp_attr.h>
#include "Config.h"
#include "NativeText.h"
#include "link_service.h"
#include <atomic>
#include <errno.h>
#include <esp_timer.h>
#include <lwip/sockets.h>
#include "C5Link.h"
#include "C5Netif.h"
#include "SdioBenchCore.h"

namespace {
std::atomic<bool> running{false};
std::mutex resultMutex;
String samples;
int socketError=0;
using sdio_bench::BenchRun;
using sdio_bench::BenchSummary;

constexpr unsigned kWindow = 6;

// Static storage is deliberate: BenchRun is several KiB and must not sit on
// the diagnostic task's small stack. Only one benchmark task can run at once.
EXT_RAM_BSS_ATTR BenchRun run;
EXT_RAM_BSS_ATTR uint8_t txBuf[1480];
EXT_RAM_BSS_ATTR uint8_t rxBuf[1536];

uint64_t nowUs() {
  return uint64_t(esp_timer_get_time());
}

uint32_t delta(uint32_t after, uint32_t before) {
  return after >= before ? after - before : 0;
}

void printSummary(const BenchSummary& s, uint64_t elapsed, uint32_t recvErr,
                  uint64_t checksumTotalUs, uint64_t checksumMaxUs,
                  uint64_t verifyTotalUs, uint64_t verifyMaxUs,
                  const C5Netif::Stats& before, const C5Netif::Stats& after) {
  const uint64_t bytesOk = uint64_t(s.payload) * s.unique;
  const uint64_t kibPerSecond =
      elapsed ? (bytesOk * 1000000ULL / elapsed / 1024ULL) : 0ULL;
  const unsigned deadlineHit = elapsed >= sdio_bench::kDeadlineUs ? 1u : 0u;

  {
    char entry[384];
    snprintf(entry,sizeof entry,R"({"payload":%u,"window":%u,"sent":%u,"received":%u,"timeouts":%u,"corrupt":%u,"p50_us":%u,"p95_us":%u,"KiB_s":%llu,"elapsed_us":%llu,"tx_drop":%u,"rx_drop":%u})",
      unsigned(s.payload),unsigned(s.window),unsigned(s.sent_ok),unsigned(s.unique),unsigned(s.timeout),unsigned(s.corrupt),
      unsigned(s.rtt_p50_us),unsigned(s.rtt_p95_us),(unsigned long long)kibPerSecond,(unsigned long long)elapsed,
      unsigned(delta(after.tx_dropped,before.tx_dropped)),unsigned(delta(after.rx_dropped,before.rx_dropped)));
    std::lock_guard guard(resultMutex);
    if(!samples.isEmpty())samples+=',';
    samples+=entry;
  }
  // One summary line per payload. All legacy keys are retained with v2
  // semantics; accounting fields let tools reject inconsistent runs.
  printf(
      "[sdtest] v=2 tag=%u planned=%u bytes=%u window=%u attempts=%u sent=%u "
      "sent_ok=%u send_err=%u unique=%u replies=%u corrupt=%u timeout=%u "
      "inflight=%u unsent=%u duplicate=%u late=%u corrupt_late=%u other=%u "
      "recv_err=%u rtt_n=%u rtt_min_us=%u rtt_us=%u rtt_p50_us=%u "
      "rtt_p95_us=%u rtt_max_us=%u rtt_total_us=%llu bytes_ok=%llu "
      "KiB_s=%llu us=%llu timeout_us=%llu deadline_hit=%u "
      "cksum_us=%llu cksum_max_us=%llu verify_us=%llu verify_max_us=%llu "
      "tx_drop=%u rx_drop=%u reasm_timeout=%u\n",
      unsigned(s.tag), unsigned(s.planned), unsigned(s.payload), unsigned(s.window),
      unsigned(s.attempts), unsigned(s.attempts), unsigned(s.sent_ok),
      unsigned(s.send_fail), unsigned(s.unique), unsigned(s.unique),
      unsigned(s.corrupt), unsigned(s.timeout), unsigned(s.inflight),
      unsigned(s.unsent), unsigned(s.duplicate), unsigned(s.late),
      unsigned(s.corrupt_late), unsigned(s.other), unsigned(recvErr),
      unsigned(s.rtt_count), unsigned(s.rtt_min_us), unsigned(s.rtt_mean_us),
      unsigned(s.rtt_p50_us), unsigned(s.rtt_p95_us), unsigned(s.rtt_max_us),
      (unsigned long long)s.rtt_total_us, (unsigned long long)bytesOk,
      (unsigned long long)kibPerSecond, (unsigned long long)elapsed,
      (unsigned long long)sdio_bench::kSampleTimeoutUs, deadlineHit,
      (unsigned long long)checksumTotalUs, (unsigned long long)checksumMaxUs,
      (unsigned long long)verifyTotalUs, (unsigned long long)verifyMaxUs,
      unsigned(delta(after.tx_dropped, before.tx_dropped)),
      unsigned(delta(after.rx_dropped, before.rx_dropped)),
      unsigned(delta(after.reassembly_timeout, before.reassembly_timeout)));
}

void measure(int fd, unsigned payload, unsigned window) {
  const uint16_t tag = uint16_t(esp_random());
  run.reset(tag, payload, window);
  sockaddr_in peer{};
  peer.sin_family = AF_INET;
  peer.sin_addr.s_addr = inet_addr("10.7.0.1");
  const unsigned packetLength = payload + sdio_bench::kHeaderBytes;

  C5Netif::Stats before{}, after{};
  c5netifInstance().stats(&before);

  uint64_t checksumTotalUs = 0, checksumMaxUs = 0;
  uint64_t verifyTotalUs = 0, verifyMaxUs = 0;
  uint32_t recvErr = 0;
  const uint64_t start = nowUs();

  while (run.doneCount() < sdio_bench::kPlanned &&
         nowUs() - start < sdio_bench::kDeadlineUs) {
    // Attempts are bounded by the scenario deadline even while filling a window.
    while (run.doneCount() < sdio_bench::kPlanned && run.canStart()) {
      uint64_t now = nowUs();
      if (now - start >= sdio_bench::kDeadlineUs) break;
      run.expire(now);
      if (!run.canStart()) break;
      const unsigned seq = run.attempts();

      sdio_bench::prepareEchoRequestBody(txBuf, payload, tag, seq);
      const uint64_t checksumStart = nowUs();
      sdio_bench::writeEchoChecksum(txBuf, packetLength);
      const uint64_t checksumEnd = nowUs();
      const uint64_t checksumTaken = checksumEnd - checksumStart;
      checksumTotalUs += checksumTaken;
      if (checksumTaken > checksumMaxUs) checksumMaxUs = checksumTaken;

      // Preparation may have crossed the scenario cutoff; do not start a send
      // after it. The time already spent is real measured scenario overhead.
      if (nowUs() - start >= sdio_bench::kDeadlineUs) break;
      if (!run.beginAttempt(seq)) break;
      const uint64_t sendAt = nowUs();
      const int rc = sendto(fd, txBuf, int(packetLength), 0,
                            (sockaddr*)&peer, sizeof(peer));
      const uint64_t afterSend = nowUs();
      if (rc == int(packetLength)) {
        run.attemptSucceeded(seq, sendAt);
      } else {
        run.attemptFailed(seq);
      }
      now = afterSend;
      run.expire(now);
      if (now - start >= sdio_bench::kDeadlineUs) break;
    }

    if (run.doneCount() >= sdio_bench::kPlanned) break;
    if (nowUs() - start >= sdio_bench::kDeadlineUs) break;

    sockaddr_in src{};
    socklen_t length = sizeof(src);
    const int n = recvfrom(fd, rxBuf, sizeof(rxBuf), 0, (sockaddr*)&src, &length);
    const uint64_t arrival = nowUs();
    if (n >= 0) {
      // The scenario ends at the deadline: an in-flight sample is not retired
      // by a reply observed after the cutoff, and such a packet is not counted.
      if (arrival - start >= sdio_bench::kDeadlineUs) break;
      run.expire(arrival);
      const uint64_t verifyStart = nowUs();
      run.onPacket(rxBuf, n, arrival);
      const uint64_t verifyEnd = nowUs();
      const uint64_t verifyTaken = verifyEnd - verifyStart;
      verifyTotalUs += verifyTaken;
      if (verifyTaken > verifyMaxUs) verifyMaxUs = verifyTaken;
    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
      ++recvErr;
    }
    run.expire(nowUs());
  }

  const uint64_t finishAt = nowUs();
  const BenchSummary summary = run.finish(finishAt);
  const uint64_t elapsed = finishAt - start;
  c5netifInstance().stats(&after);
  printSummary(summary, elapsed, recvErr, checksumTotalUs, checksumMaxUs,
               verifyTotalUs, verifyMaxUs, before, after);
}

void bench(void*) {
  int fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = inet_addr("10.7.0.2");
  const timeval timeout{0, 15000};
  int ttl = 1;
  if (fd >= 0 && bind(fd, (sockaddr*)&local, sizeof(local)) == 0 &&
      setsockopt(fd, IPPROTO_IP, IP_TTL, &ttl, sizeof(ttl)) == 0 &&
      setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
      setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0) {
    {std::lock_guard lock(linkMutex);auto& link = C5Link::instance();
    printf("[sdtest] start khz=%d width=%d\n", link.sdioKhz(), link.sdioWidth());}
    measure(fd, 64, 1);
    measure(fd, 960, kWindow);
    measure(fd, 1460, kWindow);
    // Keep the original window=6 scenarios verbatim as the comparison baseline.
    // Deeper pipelining diagnoses latency/window limits; it is not a new claim
    // about raw SDIO speed and must be labelled separately in the UI/log.
    measure(fd, 960, 12);
    measure(fd, 1460, 12);
  } else {
    std::lock_guard guard(resultMutex);socketError=errno;
  }
  if (fd >= 0) close(fd);
  puts("[sdtest] end");
  running = false;
  vTaskDelete(nullptr);
}
}

bool startSdioBench(){
  std::unique_lock lock(linkMutex,std::try_to_lock);
  for(int i=0;!lock && i<40;++i){
    vTaskDelay(pdMS_TO_TICKS(2));
    if(lock.try_lock())break;
  }
  if(!lock || !C5Link::instance().ready() || !c5netifInstance().started() || running.exchange(true))return false;
  {std::lock_guard guard(resultMutex);samples.clear();socketError=0;}
  if(xTaskCreatePinnedToCore(bench,"sdbench",6144,nullptr,2,nullptr,1)==pdPASS)return true;
  running=false;return false;
}
String sdioBenchStatus(){
  std::lock_guard guard(resultMutex);
  return String(R"({"running":)")+(running?"true":"false")+R"(,"errno":)"+String(socketError)+R"(,"samples":[)"+samples+"]}";
}
