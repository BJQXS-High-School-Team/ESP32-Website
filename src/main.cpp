#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "AgentSession.h"
#include "AgentTools.h"
#include "C5Link.h"
#include "C5Netif.h"
#include "CaptureLog.h"
#include "ChatStore.h"
#include "EventBus.h"
#include "Config.h"
#include "ConfigPage.h"
#include "CaptureDns.h"
#include "HttpPortal.h"
#include "NetManager.h"
#include "AppMode.h"
#include "TlsMem.h"
#include "BootButton.h"
#include "NaptState.h"
#include "DuelRoom.h"
#include "ImageStore.h"
#include "Ota.h"
#include "PageStore.h"
#include "SessionStore.h"
#include "HarnessStore.h"
#include "SkillService.h"
#include "WorkspaceStore.h"
#include "KnowledgeStore.h"
#include "Cloud.h"
#include "CloudSync.h"
#include "SyncStore.h"
#include "WorkflowStore.h"
#include "AppManager.h"
#include "BackupStore.h"
#include "RelayGateway.h"
#include "SelfTest.h"
#include "SystemMonitor.h"
#include "StorageService.h"
#include "TlsPortal.h"
#include "TlsSniffer.h"
#include "UserService.h"
#include "UpstreamRouter.h"
#include "WebProxy.h"

#if CAPTURE_NAPT
#include "esp_netif.h"
#include "lwip/lwip_napt.h"
#endif

// ---------------------------------------------------------------------------
// IFLYTEK TRACE
//
// soft AP (192.168.4.1) -> wildcard DNS -> :443 ClientHello sniff -> self-signed
// TLS portal -> capture log -> browser console (there is no local display; the
// board is headless since V2.0 moved the panel off the BOM).
//
// The three network services live on core 0. NetManager owns the radio: the AP
// the clients join, plus an optional STA uplink configured from www.iflytek.com
// (which this device intercepts and serves as its own setup page).
// ---------------------------------------------------------------------------

namespace {

CaptureLog gLog;
DnsServer gDns;
HttpPortal gHttp;
TlsPortal gTls;
TlsSniffer gSniffer;

void taskDns(void*) {
  for (;;) {
    gDns.poll();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void taskHttp(void*) {
  for (;;) {
    gHttp.poll();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void taskTls(void*) {
  for (;;) {
    gSniffer.poll();
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

#if CAPTURE_NAPT
// lwIP is built with IP_FORWARD + IPV4_NAPT in the esp32-s3-napt env, so the AP
// subnet can be routed onto the uplink: clients browse for real and the board
// stops being a TCP relay. Only the iflytek names still land here.
// ESP-IDF 4.4 exposes NAPT straight from lwIP (esp_netif_napt_enable() is 5.x).
esp_netif_t* apNetif() {
  esp_netif_t* ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (ap != nullptr) {
    return ap;
  }
  // Arduino-as-component has been seen to key the soft AP netif differently, so
  // fall back to "the netif that owns the soft AP address".
  const IPAddress want = WiFi.softAPIP();
  esp_netif_t* it = nullptr;
  while ((it = esp_netif_next(it)) != nullptr) {
    esp_netif_ip_info_t info = {};
    if (esp_netif_get_ip_info(it, &info) == ESP_OK && info.ip.addr != 0 &&
        IPAddress(info.ip.addr) == want) {
      return it;
    }
  }
  return nullptr;
}

bool startNapt() {
  esp_netif_t* ap = apNetif();
  esp_netif_ip_info_t info = {};
  if (ap == nullptr || esp_netif_get_ip_info(ap, &info) != ESP_OK || info.ip.addr == 0) {
    return false;
  }
  const bool wasUp = NaptState::enabled();
  ip_napt_enable(info.ip.addr, 1);
  NaptState::setEnabled(true);
  if (!wasUp) {
    Serial.printf("[napt] routing %s/<mask %s> -> uplink is on (lwIP NAT, no relay)\n",
                  IPAddress(info.ip.addr).toString().c_str(),
                  IPAddress(info.netmask.addr).toString().c_str());
  }
  return true;
}
#endif

void taskNet(void*) {
#if CAPTURE_NAPT
  bool naptUp = false;
#endif
  uint32_t lastNetPoll = 0;
#if C5_UPLINK_ONLY
  uint32_t lastRadioReport = 0;
#endif
  for (;;) {
    const uint32_t now = millis();
#if C5LINK_ENABLED
    // The C5 link is polled on this task rather than one of its own: it is a
    // handful of register reads plus a state machine step every 20 ms, and this
    // task already owns the "talk to the radio" role. A separate task would add
    // a scheduling dependency without buying anything.
    C5Link::instance().poll();
    c5netifInstance().poll();
#endif
    // The radio housekeeping runs at its original 250 ms cadence; the faster
    // loop here exists only for the link.
    if (now - lastNetPoll >= 250) {
      lastNetPoll = now;
      gNet.poll();
#if C5_UPLINK_ONLY
      if (now - lastRadioReport >= 10000) {
        lastRadioReport = now;
        http_stats_t stats{};
        gHttp.stats(&stats);
        Serial.printf("[radio] S3 mode=%s AP clients=%u C5 uplink=%s HTTP requests=%lu p95=%lu ms\n",
                      WiFi.getMode() == WIFI_AP ? "AP" : WiFi.getMode() == WIFI_AP_STA ? "AP+STA" : "other",
                      static_cast<unsigned>(WiFi.softAPgetStationNum()), gNet.uplinkUp() ? "up" : "down",
                      static_cast<unsigned long>(stats.requests),
                      static_cast<unsigned long>(http_stats_percentile(&stats, 95)));
      }
#endif
#if CAPTURE_NAPT
      // Enabling NAPT early is fine, but the uplink may only come up later (the
      // user picks a network on /setup) — re-arm it once the STA is really up.
      if (!naptUp && gNet.staConnected() && startNapt()) {
        naptUp = true;
      }
#endif
    }
    vTaskDelay(pdMS_TO_TICKS(C5LINK_POLL_MS));
  }
}

// 定时同步跑在自己的任务上：一轮要开一条 TLS 会话、二十几秒里一直在读写 flash，
// 挂在 net 任务上会把上行链路和 C5 的轮询一起冻住。优先级压到 1（比 net 低），
// 真正要紧的活儿永远抢在它前面。
void taskCloud(void*) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(5000));
    CloudSync::poll();
    // 同步之外的时间，那条 TLS 会话一直占着四十多 KB 内部堆，把 agent 的
    // 45 KB 准入线挤掉（实测 free 13380 / min 308）。这里每 5 秒问一次它闲不闲。
    Cloud::idle();
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1200);  // native USB CDC needs a moment to enumerate after reset
  Serial.println();
  Serial.println("[boot] IFLYTEK TRACE - ESP32-S3 DNS hijack console");

  gLog.begin();
  gChat.begin();
  PageStore::begin();
  ImageStore::begin();
  AgentSession::begin();
  DuelRoom::begin();
  // The event bus comes up before anything that might publish to it. Its whole
  // job is to replace the per-page polling timers with one SSE stream, so a
  // publisher that fires before the bus exists is an event nobody can hear.
  if (!EventBus::begin()) {
    Serial.println("[events] bus unavailable - pages fall back to polling");
  }
  // The proxy's prefetch worker lives in its own task so the portal never waits
  // for a background fetch.
  WebProxy::begin();
  // The agent tools read the same log/net the portals use.
  AgentTools::begin(&gLog, &gNet);

  // ------------------------------- radio -----------------------------------
  // The run mode first: it decides the AP subnet and whether the DNS answers
  // wildcards at all. Reading it after the radio would mean starting the AP on
  // one subnet and then pretending it was the other.
  // mbedTLS 的分配器要在任何 TLS 连接之前换掉（见 include/TlsMem.h）。
  TlsMem::install();
  AppMode::begin();
  BootButton::begin();
  gNet.begin();
  Serial.printf("[ap] dhcp hands out dns=%s (default), portal %s/setup\n",
                WiFi.softAPIP().toString().c_str(), AppMode::origin().c_str());

#if CAPTURE_NAPT
  if (!startNapt()) {
    Serial.println("[napt] AP netif not ready yet - routing arms with the first uplink");
  }
#endif

  setenv("TZ", "CST-8", 1);
  tzset();

  // Storage comes up before anything that would want to persist something.
  // A dead partition is not fatal: the board serves the portal and reports the
  // filesystem as unavailable. Preserve it for offline recovery.
  if (!StorageService::instance().begin(&gLog)) {
    Serial.println("[storage] littlefs unavailable - running without persistence");
  }
  // The chat room replays its persisted tail into the ring. It has to happen
  // after the filesystem is up, which is why it is here and not next to
  // gChat.begin() above: that call only allocates the ring's mutex.
  // With no filesystem this is a no-op and the room is RAM-only, as it was.
  gChat.restore();
  // Pages the agent published in an earlier boot come back the same way. This
  // runs after storage for the usual reason, and it is not lazy on purpose: a
  // page that is on flash but not in a slot would be listed nowhere, so the
  // restore either puts it in memory or says in the log why it could not.
  PageStore::restore();
  // Accounts load after the filesystem for the same reason, and before the
  // portals for a stronger one: the HTTP layer refuses everything until it can
  // tell who is asking. With no filesystem this starts in "no accounts" mode,
  // which the portal treats as an open device rather than a broken login.
  UserService::begin(&gLog);
  // Conversations belong to an account, so this only creates the lock: which
  // index to load depends on who logs in, and at boot nobody has.
  SessionStore::begin(&gLog);
  // Phase 3.4: the agent checkpoint. Reading the files here, before any account
  // has logged in, is what lets the first page load say "上次运行在第 3 步断了"
  // instead of showing a spinner for a task that no longer exists.
  if (!HarnessStore::begin(&gLog)) {
    Serial.println("[harness] no filesystem - checkpoints stay in RAM");
  }
  // Skills are compiled in, so this only loads the one byte that says which of
  // them the operator left on. Safe before any account exists: the catalog is
  // the same for everybody, and the mask is not per-account (GOAL.md §12 asks
  // for agent/workspace scoping, which needs the workspace layer of Phase 4).
  SkillService::begin(&gLog);
  // Phase 5.2: the workspace index. Reading it here does not touch the files yet
  // -- reload() happens on first use -- so a board with an unreadable index still
  // boots and can say so, instead of failing before the portal exists.
  if (!KnowledgeStore::begin(&gLog)) {
    Serial.println("[kb] no mutex - the knowledge base stays off");
  }
  if (!WorkspaceStore::begin(&gLog)) {
    Serial.println("[ws] no filesystem - workspaces stay in RAM");
  }
  // Phase 6.2: the sync table. It only reads storage on demand, so a board whose
  // sync state is unreadable still boots and says so on GET /api/sync.
  if (!SyncStore::begin(&gLog)) {
    Serial.println("[sync] no filesystem - the sync table stays in RAM");
  }
  // Phase 6.8: the board's half of the cloud. begin() only remembers the log
  // pointer - the token lives in Secrets.h and is checked per request.
  CloudSync::begin(&gLog);
  // 云端请求来自两个任务（HTTP 与 cloud 任务），共用一条 TLS 连接，所以在这里
  // 建那把互斥锁：此刻只有 init 任务在跑，惰性创建则会各建各的。
  Cloud::begin();

  // Phase 6.3: the workflow table. Loading it is one storage read; the runs
  // themselves only start from loop(), so a slow schedule cannot delay the boot.
  WorkflowStore::begin(&gLog);
  // 应用管理只是统计与错误记录：起不来就少一页，不该拦住别的启动。
  AppManager::begin(&gLog);
  if (!BackupStore::begin(&gLog)) {
    Serial.println("[backup] no filesystem - nothing to back up");
  }

#if C5LINK_ENABLED
  // The C5 is the second SoC: its own radio, its own stack, and this SDIO bus in
  // between. Bringing it up before the portals means a failure shows up in the
  // capture log the browser will read, instead of only on a serial console
  // nobody is attached to.
#if C5LINK_AUTOSTART
  C5Link::instance().begin(&gLog);
#else
  Serial.println("[c5] autostart off - GET /api/c5/probe to try the link");
#endif
  // The data plane registers its own netif and routes downlink fragments into
  // lwIP. It starts even when the link has not handshaked yet: the netif's
  // output path refuses packets until the link is READY, which turns a missing
  // coprocessor into a degraded uplink instead of a boot failure.
  if (c5netifInstance().begin(&C5Link::instance(), &gLog)) {
    C5Link::instance().onIpPacket(&C5Netif::onFragment);
  } else {
    Serial.println("[c5] uplink netif unavailable - AP clients stay offline");
  }
#endif
  // Phase 1.6: the egress chooser needs both halves, and it has to be armed even
  // when the C5 is absent - its whole job is to say "go out through the S3
  // instead" in that case.
  UpstreamRouter::instance().begin(&C5Link::instance(), &c5netifInstance(), &gLog);

  // ------------------------------ services ---------------------------------
  gHttp.begin(&gLog, &gNet, String(AP_SSID));
#if !LOCAL_HTTP_DIAG
  gDns.begin(&gLog);
  if (CAPTURE_TLS_PORTAL) {
    if (!gTls.begin(&gLog, &gNet, String(AP_SSID))) {
      Serial.println("[tls] portal unavailable, SNI sniffing only");
    }
  }
  gSniffer.begin(&gLog, &gHttp, &gTls);
  RelayGateway::begin(&gLog);
#endif
  // Sampling starts after the radio and the TLS portal exist, because the
  // monitor reads both every second. A failure here leaves /monitor empty and
  // changes nothing else.
  if (!SystemMonitor::begin(&gNet, &gTls)) {
    Serial.println("[monitor] sampler unavailable - /monitor will stay empty");
  }

#if !LOCAL_HTTP_DIAG
  xTaskCreatePinnedToCore(taskDns, "dns", 6144, nullptr, 4, nullptr, 0);
  xTaskCreatePinnedToCore(taskTls, "tls", 20480, nullptr, 3, nullptr, 0);
#endif
  // The HTTP task also runs the /api/ai TLS client, so it needs mbedtls' stack.
  xTaskCreatePinnedToCore(taskHttp, "http", 20480, nullptr, 3, nullptr, 0);
  // 8192, not 6144: this task also drains the C5 link, and once the link came
  // up the poll depth through the SDIO backend outgrew a 6 KB stack (the board
  // reset every minute or so with no panic message, which is what a stack
  // overflow looks like when the reset wins the race with the console).
  xTaskCreatePinnedToCore(taskNet, "net", 8192, nullptr, 2, nullptr, 0);
  // 定时同步（Phase 6.8c）：默认关，/api/cloud/auto 打开后才真的干活。
  xTaskCreatePinnedToCore(taskCloud, "cloud", 12288, nullptr, 1, nullptr, 0);

  selfTestStart();

  Serial.println("[boot] ready - join the AP and open any site");
}

void loop() {
  // Allow the NVS restore response to reach the browser before rebooting.
  if (Ota::rebootDue()) {
    Serial.println("[ota] rebooting into the freshly written slot");
    vTaskDelay(pdMS_TO_TICKS(200));
    ESP.restart();
  }
  // Phase 6.3: the only place a schedule is allowed to start. tick() returns
  // immediately unless something is due and no run owns the agent loop, so the
  // 10 ms loop below stays a 10 ms loop.
  WorkflowStore::tick();
  // Two lines of GPIO reading; the long press fires from inside here.
  BootButton::poll();
  // Deferred restart / wipe, so /api/mode can answer before the board reboots.
  AppMode::poll();
  vTaskDelay(pdMS_TO_TICKS(10));
}
