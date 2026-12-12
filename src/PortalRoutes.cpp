#include <esp_system.h>
#include "PortalRoutes.h"
#include "TlsMem.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <errno.h>

#include <WiFi.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>

#include "Config.h"
#include "AppMode.h"
#include "url_core.h"
#include "proto_codec.h"  // PROTO_SSID_MAX / PROTO_PASS_MIN / PROTO_PASS_MAX
#if C5LINK_ENABLED
#include "C5Link.h"
#include "C5Netif.h"
#endif
#include "AiKey.h"
#include "AiProvider.h"
#include "AiClient.h"
#include "AiPage.h"
#include "BuiltinGames.h"

namespace {

// One word per reset reason. `esp_reset_reason()` is asked once, at the first
// /api/status after boot; it does not change during the run.
const char* resetReasonName(esp_reset_reason_t why) {
  switch (why) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    default: return "unknown";
  }
}

}  // namespace
#include "ChatPage.h"
#include "ChatStore.h"
#include "ImageStore.h"
#include "Cloud.h"
#include "CloudPage.h"
#include "ConfigPage.h"
#include "NaptState.h"
#include "PortalCerts.h"
#include "AgentPage.h"
#include "AgentSession.h"
#include "DuelRoom.h"
#include "OtaPage.h"
#include "Ota.h"
#include "PageStore.h"
#include "PortalPages.h"
#include "RelayGateway.h"
#include "StorageService.h"
#include "EventBus.h"
#include "EventServer.h"
// /api/status reports the portal's own request timings; the portal instance is
// private to main.cpp, so it is reached through HttpPortal::active().
#include "HttpPortal.h"
#include "AccountsPage.h"
#include "LoginPage.h"
#include "MonitorPage.h"
#include "SystemMonitor.h"
#include "HarnessStore.h"
#include "SessionStore.h"
#include "SkillService.h"
#include "SkillsPage.h"
#include "UiKit.h"
#include "UiRuntime.h"
#include "StudioPage.h"
#include "WorkflowsPage.h"
#include "AppsPage.h"
#include "BackupPage.h"
#include "AppManager.h"
#include "appmgr_core.h"
#include "WorkspaceStore.h"
#include "KnowledgeStore.h"
#include "KnowledgePage.h"
#include "DesktopPage.h"
#include "CloudSync.h"
#include "SyncStore.h"
#include "BackupStore.h"
#include "backup_core.h"
#include "WorkflowStore.h"
#include "workflow_core.h"
#include "appdata_core.h"
#include "UserService.h"
#include "UpstreamRouter.h"
#include "WebProxy.h"

namespace {

void setJson(PortalRoutes::Response& out, const String& json) {
  out.contentType = "application/json";
  out.body = json;
}

String jsonString(const String& text) {
  String out;
  out.reserve(text.length() + 4);
  for (size_t i = 0; i < text.length(); ++i) {
    const char c = text[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += F("\\n");
    } else if (c == '\r') {
      out += F("\\r");
    } else if (c == '\t') {
      out += F("\\t");
    } else if (static_cast<unsigned char>(c) < 0x20) {
      // Anything else below 0x20 has to survive as an escape, not as a space:
      // a file read back through here goes straight into the editor textarea,
      // and "line one line two" is a different file than "line one\nline two".
      char buf[8];
      snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
      out += buf;
    } else {
      out += c;
    }
  }
  return out;
}

// One request from the monitor page: the latest sample, the min/max of the
// window per field, and series only for the fields the page actually draws.
// `?series=a,b,c` names them; unknown names are skipped rather than failing the
// request, because a page that asks for a metric from a newer firmware should
// still get the rest.
String monitorJson(const String& query) {
  monitor_sample_t now;
  SystemMonitor::latest(&now);

  String want;
  const int at = query.indexOf("series=");
  if (at >= 0) {
    want = query.substring(at + 7);
    const int amp = want.indexOf('&');
    if (amp >= 0) {
      want = want.substring(0, amp);
    }
  }

  String json;
  json.reserve(1400);
  json += F("{\"period_ms\":");
  json += String((unsigned long)MONITOR_PERIOD_MS);
  json += F(",\"window\":");
  json += String((unsigned)monitor_count(SystemMonitor::ring()));
  json += F(",\"now\":{");
  for (int i = 0; i < MON_FIELD_COUNT; ++i) {
    if (i != 0) {
      json += ',';
    }
    json += '"';
    json += monitor_field_name((monitor_field_t)i);
    json += F("\":");
    json += String((long)(int32_t)monitor_field(&now, (monitor_field_t)i));
  }
  json += F("},\"range\":{");
  for (int i = 0; i < MON_FIELD_COUNT; ++i) {
    if (i != 0) {
      json += ',';
    }
    int32_t lo = 0, hi = 0, avg = 0;
    json += '"';
    json += monitor_field_name((monitor_field_t)i);
    json += F("\":[");
    if (monitor_range(SystemMonitor::ring(), (monitor_field_t)i, &lo, &hi, &avg) > 0) {
      json += String((long)lo);
      json += ',';
      json += String((long)hi);
      json += ',';
      json += String((long)avg);
    } else {
      json += F("null,null,null");
    }
    json += ']';
  }
  json += '}';

  if (want.length() > 0) {
    int32_t values[MONITOR_SAMPLES];
    json += F(",\"series\":{");
    bool firstField = true;
    int from = 0;
    while (from <= (int)want.length()) {
      int comma = want.indexOf(',', from);
      if (comma < 0) {
        comma = want.length();
      }
      const String name = want.substring(from, comma);
      from = comma + 1;
      monitor_field_t field = MON_FIELD_COUNT;
      for (int i = 0; i < MON_FIELD_COUNT; ++i) {
        if (name == monitor_field_name((monitor_field_t)i)) {
          field = (monitor_field_t)i;
          break;
        }
      }
      if (field == MON_FIELD_COUNT) {
        continue;
      }
      const size_t n = monitor_series(SystemMonitor::ring(), field, values, MONITOR_SAMPLES);
      if (!firstField) {
        json += ',';
      }
      firstField = false;
      json += '"';
      json += name;
      json += F("\":[");
      for (size_t k = 0; k < n; ++k) {
        if (k != 0) {
          json += ',';
        }
        json += String((long)values[k]);
      }
      json += ']';
    }
    json += '}';
  }

  json += F(",\"live\":{\"streams\":");
  json += String((unsigned)EventServer::activeStreams());
  json += F(",\"conns\":");
  http_stats_t hs{};
  if (HttpPortal* portal = HttpPortal::active()) {
    portal->stats(&hs);
  } else {
    http_stats_reset(&hs);
  }
  json += String((unsigned)hs.live);
  json += F("}}");
  return json;
}

String statusJson(NetManager* net, CaptureLog* log, const String& apIp, const String& apSsid) {
  const CaptureStats stats = log != nullptr ? log->stats() : CaptureStats{};
  String json;
  // Big enough for the whole document including the c5link and storage blocks:
  // one allocation up front beats a dozen reallocs fragmenting the heap the
  // portals share.
  json.reserve(1600);
  json += F("{\"firmware\":\"IFLYTEK TRACE\",\"uptime\":");
  json += String(static_cast<unsigned long>(millis() / 1000));
  // 运行模式：页面上的链接指向哪个 origin、AP 在哪一段，都由它决定。
  json += F(",\"mode\":{\"name\":\"");
  json += AppMode::name();
  json += F("\",\"cn\":\"");
  json += jsonString(String(AppMode::cn()));
  json += F("\",\"apIpC\":");
  json += String(static_cast<unsigned>(app_mode_ap_octet(AppMode::mode())));
  json += F(",\"origin\":\"");
  json += jsonString(AppMode::origin());
  json += F("\"}");
  json += F(",\"ap\":{\"ssid\":\"");
  json += jsonString(net != nullptr && net->apSsid().length() > 0 ? net->apSsid() : apSsid);
  json += F("\",\"ip\":\"");
  json += apIp;
  json += F("\",\"channel\":");
  json += String(static_cast<unsigned>(net != nullptr ? net->apChannel() : AP_CHANNEL));
  json += F(",\"clients\":");
  json += String(static_cast<unsigned>(WiFi.softAPgetStationNum()));
  // 关掉或藏起来的两个开关：页面拿它们画复选框，巡检拿它们核对生效。
  json += F(",\"on\":");
  json += (net != nullptr && net->apOn()) ? F("true") : F("false");
  json += F(",\"hidden\":");
  json += (net != nullptr && net->apHidden()) ? F("true") : F("false");
  // "off" is the wish, "on" what the radio is actually doing: they differ
  // exactly while the uplink is too poor to be trusted as the only door.
  json += F(",\"off\":");
  json += (net != nullptr && net->apOffWanted()) ? F("true") : F("false");
  json += F("},\"access\":\"");
  // 热点关着的时候该从哪进：C5 的站号（它把 tcp/80 转给 S3）或本机 STA。
  json += (net != nullptr) ? net->accessAddress() : String();
  json += F("\",\"sta\":{\"state\":\"");
  json += net != nullptr ? net->staStateText() : "idle";
  json += F("\",\"connected\":");
  const bool linked = net != nullptr && net->staConnected();
  json += linked ? F("true") : F("false");
  json += F(",\"ssid\":\"");
  json += linked ? jsonString(net->staSsid()) : String();
  json += F("\",\"ip\":\"");
  json += linked ? net->staIp() : String();
  json += F("\",\"rssi\":");
  json += String(linked ? net->staRssi() : 0);
  // Which link carries the internet: the station, the C5's lease, or nothing.
  // Pages show one uplink badge and do not care which of the two it is.
  json += F(",\"uplink\":\"");
  if (net != nullptr && net->uplinkUp()) {
    json += linked ? F("sta") : F("c5");
  } else {
    json += F("none");
  }
  json += '"';
  json += F(",\"saved\":\"");
  json += net != nullptr ? jsonString(net->savedSsid()) : String();
  json += F("\"},\"heap\":{\"free\":");
  json += String(static_cast<unsigned long>(ESP.getFreeHeap()));
  json += F(",\"min\":");
  json += String(static_cast<unsigned long>(ESP.getMinFreeHeap()));
  json += F(",\"block\":");
  json += String(static_cast<unsigned long>(ESP.getMaxAllocHeap()));
  // The proxy keeps its cache in PSRAM; seeing the free side makes a "why did
  // that image not get cached" question answerable from /api/status alone.
  json += F(",\"psram\":");
  json += String(static_cast<unsigned long>(ESP.getFreePsram()));
  // mbedTLS 的缓冲现在从 PSRAM 拿（include/TlsMem.h）：峰值和失败次数留在这里，
  // 下一次"TLS 起不来"可以先看这两个数字，而不是先接串口。
  const TlsMem::Stats tlsMem = TlsMem::stats();
  json += F(",\"tls_live\":");
  json += String(static_cast<unsigned long>(tlsMem.live));
  json += F(",\"tls_peak\":");
  json += String(static_cast<unsigned long>(tlsMem.peakBytes));
  json += F(",\"tls_fail\":");
  json += String(static_cast<unsigned long>(tlsMem.failures));
  json += F("},\"captures\":{\"dns\":");
  json += String(static_cast<unsigned>(stats.dns));
  json += F(",\"tls\":");
  json += String(static_cast<unsigned>(stats.tls));
  json += F(",\"http\":");
  json += String(static_cast<unsigned>(stats.http));
  json += F(",\"dot\":");
  json += String(static_cast<unsigned>(stats.dot));
  json += F(",\"relay\":");
  json += String(static_cast<unsigned>(stats.relay));
  json += F(",\"bytes\":");
  json += String(static_cast<unsigned long>(stats.bytes));
  json += F("},\"pass\":{\"active\":");
  json += String(static_cast<unsigned>(RelayGateway::activeCount()));
  json += F(",\"sessions\":");
  json += String(static_cast<unsigned>(RelayGateway::sessionCount()));
  json += F(",\"bytes\":");
  json += String(static_cast<unsigned long>(RelayGateway::byteCount()));
  json += F(",\"denied\":");
  json += String(static_cast<unsigned>(RelayGateway::deniedCount()));
  json += F(",\"enabled\":");
  json += CAPTURE_PASS_THROUGH ? F("true") : F("false");
  json += F(",\"napt\":");
  json += NaptState::enabled() ? F("true") : F("false");
  json += F("},\"ai\":{\"model\":\"");
  json += jsonString(String(AI_MODEL_DEFAULT));
  json += F("\",\"key\":\"");
  json += AiKey::masked();
  json += F("\",\"ready\":");
  json += AiKey::present() ? F("true") : F("false");
  json += F(",\"source\":\"");
  json += AiKey::source();
  json += F("\",\"providers\":");
  json += AiProvider::listJson();
  json += F(",\"base\":");
  json += AiProvider::baseUrlJson();
  json += F("},\"cloud\":{\"host\":\"");
  json += jsonString(String(CLOUD_HOST));
  json += F("\",\"ready\":");
  json += Cloud::configured() ? F("true") : F("false");
  json += '}';
#if C5LINK_ENABLED
  // The C5 half of the uplink. Two sources sit behind one shape: localStats()
  // is what THIS side queued and counted, remoteStats() is the C5's own report
  // (only present once a STATS event has arrived, which a link that never
  // handshook will not have). The local half is the one that is always
  // meaningful, so it is what the counters below are built from; the peer's
  // report rides along separately instead of being merged into the same
  // numbers, which would silently mix two counters that start at different
  // reboots.
  //
  // crc_errors is proto_link_stats_t::link_errors: the struct is the wire
  // layout, so the name there is the generic one and the local meaning is the
  // CRC/bad-frame count the core keeps.
  C5Link& c5 = C5Link::instance();
  proto_link_stats_t local{};
  c5.localStats(&local);
  proto_link_stats_t peer{};
  const bool peerSeen = c5.remoteStats(&peer);
  json += F(",\"c5link\":{\"started\":");
  json += c5.started() ? F("true") : F("false");
  json += F(",\"state\":\"");
  json += c5.stateName();
  json += F("\",\"ready\":");
  json += c5.ready() ? F("true") : F("false");
  json += F(",\"degraded\":");
  json += c5.degraded() ? F("true") : F("false");
  json += F(",\"resets\":");
  json += String(static_cast<unsigned long>(c5.resets()));
  json += F(",\"rtt_us\":");
  json += String(static_cast<unsigned>(c5.rttUs()));
  json += F(",\"peer_version\":");
  json += String(static_cast<unsigned>(c5.peerVersion()));
  json += F(",\"version_ok\":");
  json += c5.versionOk() ? F("true") : F("false");
  proto_sta_state_t c5Sta{};
  proto_ipinfo_t c5Ip{};
  const bool c5StaSeen = c5.ready() && c5.staState(&c5Sta);
  const bool c5Connected = c5StaSeen && c5Sta.state == PROTO_STA_PHASE_CONNECTED &&
                           c5.ipInfo(&c5Ip) && c5Ip.ip != 0;
  json += F(",\"wifi\":{\"phase\":");
  json += String(c5StaSeen ? static_cast<int>(c5Sta.state) : -1);
  json += F(",\"connected\":");
  json += c5Connected ? F("true") : F("false");
  json += F(",\"ssid\":\"");
  if (c5StaSeen) {
    c5Sta.ssid[sizeof(c5Sta.ssid) - 1] = '\0';
    json += jsonString(String(c5Sta.ssid));
  }
  json += F("\",\"ip\":\"");
  if (c5Connected) json += IPAddress(c5Ip.ip).toString();
  json += F("\",\"rssi\":");
  json += String(c5StaSeen ? static_cast<int>(c5Sta.rssi) : 0);
  json += F(",\"band\":\"");
  if (c5Connected) json += c5Sta.band == 1 ? F("5") : F("2.4");
  json += F("\"}");
  json += F(",\"tx_frames\":");
  json += String(static_cast<unsigned long>(local.tx_frames));
  json += F(",\"rx_frames\":");
  json += String(static_cast<unsigned long>(local.rx_frames));
  json += F(",\"tx_bytes\":");
  json += String(static_cast<unsigned long>(local.tx_bytes));
  json += F(",\"rx_bytes\":");
  json += String(static_cast<unsigned long>(local.rx_bytes));
  json += F(",\"tx_dropped\":");
  json += String(static_cast<unsigned long>(local.tx_dropped));
  json += F(",\"rx_dropped\":");
  json += String(static_cast<unsigned long>(local.rx_dropped));
  json += F(",\"crc_errors\":");
  json += String(static_cast<unsigned long>(local.link_errors));
  json += F(",\"downlink_dropped\":");
  json += String(static_cast<unsigned long>(c5.downlinkDropped()));
  json += F(",\"peer_report\":");
  if (!peerSeen) {
    json += F("null");
  } else {
    json += F("{\"tx_frames\":");
    json += String(static_cast<unsigned long>(peer.tx_frames));
    json += F(",\"rx_frames\":");
    json += String(static_cast<unsigned long>(peer.rx_frames));
    json += F(",\"tx_bytes\":");
    json += String(static_cast<unsigned long>(peer.tx_bytes));
    json += F(",\"rx_bytes\":");
    json += String(static_cast<unsigned long>(peer.rx_bytes));
    json += F(",\"tx_dropped\":");
    json += String(static_cast<unsigned long>(peer.tx_dropped));
    json += F(",\"rx_dropped\":");
    json += String(static_cast<unsigned long>(peer.rx_dropped));
    json += F(",\"link_errors\":");
    json += String(static_cast<unsigned long>(peer.link_errors));
    json += F(",\"rtt_us\":");
    json += String(static_cast<unsigned>(peer.rtt_us));
    json += '}';
  }
  json += '}';
  // The uplink netif's own counters. Without this the downlink (SDIO -> lwIP)
  // is visible through c5link and the uplink (lwIP -> SDIO) is not, which is
  // exactly the direction that was silently losing frames on 2026-12-08.
  {
    C5Netif::Stats st{};
    c5netifInstance().stats(&st);
    json += F(",\"c5netif\":{\"up\":");
    json += c5netifInstance().started() ? F("true") : F("false");
    json += F(",\"tx_frames\":");
    json += String(static_cast<unsigned long>(st.tx_frames));
    json += F(",\"tx_dropped\":");
    json += String(static_cast<unsigned long>(st.tx_dropped));
    json += F(",\"tx_ring_full\":");
    json += String(static_cast<unsigned long>(st.tx_ring_full));
    json += F(",\"tx_send_fail\":");
    json += String(static_cast<unsigned long>(st.tx_send_fail));
    json += F(",\"rx_frames\":");
    json += String(static_cast<unsigned long>(st.rx_frames));
    json += F(",\"rx_dropped\":");
    json += String(static_cast<unsigned long>(st.rx_dropped));
    json += F(",\"reassembly_ok\":");
    json += String(static_cast<unsigned long>(st.reassembly_ok));
    json += F(",\"reassembly_timeout\":");
    json += String(static_cast<unsigned long>(st.reassembly_timeout));
    json += '}';
  }
#endif  // C5LINK_ENABLED
  // Why this boot happened. A panic shows up as "panic" here even when the log
  // ring has already rolled over, which is the usual case: the interesting
  // thing about a crash is that it happened seconds ago, not that its text
  // survived.
  {
    const esp_reset_reason_t why = esp_reset_reason();
    json += F(",\"reset\":{\"code\":");
    json += String(static_cast<int>(why));
    json += F(",\"why\":\"");
    json += resetReasonName(why);
    json += F("\"}");
  }
  // The filesystem, as the board sees it. available/mounted are two different
  // questions: available is "this build has storage at all" (false in the napt
  // env, see StorageService.h), mounted is "it came up on this boot". A board
  // with a bad partition reports available=true mounted=false, which is the
  // difference between a broken image and a broken flash.
  {
    StorageService& store = StorageService::instance();
    json += F(",\"storage\":{\"available\":");
    json += store.available() ? F("true") : F("false");
    json += F(",\"mounted\":");
    json += store.mounted() ? F("true") : F("false");
    json += F(",\"total\":");
    json += String(static_cast<unsigned long>(store.totalBytes()));
    json += F(",\"used\":");
    json += String(static_cast<unsigned long>(store.usedBytes()));
    json += F(",\"free\":");
    json += String(static_cast<unsigned long>(store.freeBytes()));
    json += '}';
  }
  // Pages the agent published, and whether they survive a reboot. `persistent`
  // is the same question StorageService answers, asked from the caller's side.
  {
    json += F(",\"pages\":{\"persistent\":");
    json += PageStore::persistent() ? F("true") : F("false");
    json += F(",\"bytes\":");
    json += String(static_cast<unsigned long>(PageStore::usedBytes()));
    json += '}';
  }
  // AI run admission, so the monitor page can show a queue building up before
  // the browser does. running/waiting come from the scheduler's own counters and
  // cannot disagree with what takeTicket() sees.
  {
    json += F(",\"sched\":{\"running\":");
    json += String(AiClient::runCount());
    json += F(",\"waiting\":");
    json += String(AiClient::runQueueDepth());
    json += '}';
  }
  // The event bus, so a stuck tab is visible from another one. `evicted` climbing
  // means a page is not keeping up; `overflow` means a seventh tab was refused.
  {
    EventBus::Stats ev{};
    EventBus::stats(&ev);
    json += F(",\"events\":{\"streams\":");
    json += String(EventServer::activeStreams());
    json += F(",\"published\":");
    json += String(static_cast<unsigned long>(ev.published));
    json += F(",\"evicted\":");
    json += String(static_cast<unsigned long>(ev.evicted));
    json += F(",\"overflow\":");
    json += String(static_cast<unsigned long>(ev.sub_overflow));
    json += F(",\"subscriber_drops\":");
    json += String(static_cast<unsigned>(ev.dropped_by_subscriber));
    json += '}';
  }
  // Request timing for the portal itself. p95 over the last 64 requests is the
  // number that answers "does this board feel slow", which a mean cannot: one
  // 900 ms outlier in twenty requests moves the mean and leaves p95 alone.
  {
    http_stats_t hs;
    HttpPortal* hp = HttpPortal::active();
    if (hp != nullptr) {
      hp->stats(&hs);
    } else {
      http_stats_reset(&hs);
    }
    json += F(",\"http\":{\"conns\":");
    json += String(static_cast<unsigned long>(hs.conns));
    json += F(",\"requests\":");
    json += String(static_cast<unsigned long>(hs.requests));
    json += F(",\"reused\":");
    json += String(static_cast<unsigned long>(hs.reused));
    json += F(",\"errors\":");
    json += String(static_cast<unsigned long>(hs.errors));
    json += F(",\"window\":");
    json += String(static_cast<unsigned>(hs.count));
    json += F(",\"p50\":");
    json += String(static_cast<unsigned long>(http_stats_percentile(&hs, 50)));
    json += F(",\"p95\":");
    json += String(static_cast<unsigned long>(http_stats_percentile(&hs, 95)));
    json += F(",\"max\":");
    json += String(static_cast<unsigned long>(hs.max_ms));
    json += '}';
  }
  json += '}';
  return json;
}

}  // namespace

namespace PortalRoutes {

// Reads one string member out of a small JSON object. Deliberately not a parser:
// the only bodies this is used on are the login and user forms, whose shape this
// board writes itself, and a real parser is a lot of code to add for two fields.
// Anything it does not understand comes back empty, which the callers treat as
// "no value supplied" and refuse.
String jsonField(const String& body, const char* key);
// Numbers are not strings: jsonField() above returns empty for {"at":480}, and
// a schedule that silently became midnight is worse than a 400, because nothing
// ever tells the user it is not what they asked for.
long jsonNumber(const String& body, const char* key, long fallback);
// 有小数点的数字（费用上限是元，0.5 不是一个整数）。同上：裸数字和带引号的
// 字符串都认，认不出来回 fallback —— 调用方用负的 fallback 区分"没写"和"看不懂"。
double jsonDecimal(const String& body, const char* key, double fallback);
// Booleans have the same problem as numbers, plus a worse failure mode: the old
// code sniffed the literal `"reset":true`, so a client that pretty-prints
// `{"reset": true}` (Python's json.dumps does exactly that) took the other
// branch without any error being reported. JSON allows whitespace around the
// colon; so does this.
bool jsonFlag(const String& body, const char* key, bool fallback);
String formValue(const String& body, const char* key);
String bodyValue(const String& body, const char* key);
String pickValue(const String& body, const char* first, const char* second);

String jsonQuote(const String& text) { return String(char(34)) + jsonString(text) + char(34); }

// A body can arrive as JSON (/api/* from the page's fetch) or as a form post
// (the older inputs). Accepting both here keeps each route from repeating the
// same two-line fallback, and keeps one place wrong if the shape ever changes.
// 同一个东西有两个叫法时，先认第一个，空了再认第二个。"空的第一个"是常见
// 情况（客户端只认识其中一个名字），所以不能因为缺一个键就整条请求失败。
String pickValue(const String& body, const char* first, const char* second) {
  const String value = bodyValue(body, first);
  if (value.length() > 0) return value;
  return bodyValue(body, second);
}

long jsonNumber(const String& body, const char* key, long fallback) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return fallback;
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return fallback;
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length())) return fallback;
  const char first = body[at];
  if (first != '-' && (first < '0' || first > '9')) {
    // A quoted number ("480") is a different mistake; accept it so a page that
    // sends strings does not need a second code path.
    if (first == '"') {
      const String text = jsonField(body, key);
      if (text.length() == 0) return fallback;
      return text.toInt();
    }
    return fallback;
  }
  long value = 0;
  bool negative = false;
  if (first == '-') {
    negative = true;
    ++at;
  }
  int digits = 0;
  while (at < static_cast<int>(body.length()) && body[at] >= '0' && body[at] <= '9') {
    if (value < 200000000L) value = value * 10 + (body[at] - '0');
    ++at;
    ++digits;
  }
  if (digits == 0) return fallback;
  return negative ? -value : value;
}

double jsonDecimal(const String& body, const char* key, double fallback) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return fallback;
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return fallback;
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length())) return fallback;
  const char first = body[at];
  // A quoted number is a different mistake from a real one, but the same value;
  // accept both. atof() stops at the first byte it cannot read, so the closing
  // quote is harmless here.
  if (first == '"') {
    // Quoted is fine, "abc" is not: atof() reads that as 0, and 0 here means
    // "no money budget" — the same silent widening the numbers above were fixed
    // for. Require at least one digit and nothing but a number inside the quotes.
    const int close = body.indexOf('"', at + 1);
    if (close < 0) return fallback;
    bool digit = false;
    for (int i = at + 1; i < close; ++i) {
      const char c = body[i];
      if (c >= '0' && c <= '9') {
        digit = true;
        continue;
      }
      if (c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E') continue;
      return fallback;
    }
    if (!digit) return fallback;
    return atof(body.c_str() + at + 1);
  }
  if (first == '-' || (first >= '0' && first <= '9')) {
    return atof(body.c_str() + at);
  }
  return fallback;
}

bool jsonFlag(const String& body, const char* key, bool fallback) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return fallback;
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return fallback;
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length())) return fallback;
  // `{"reset": true}` and `{"reset":true}` are the same JSON; so are 1/0, which
  // some of the older pages send.
  if (body.startsWith(F("true"), at)) return true;
  if (body.startsWith(F("false"), at)) return false;
  if (body[at] == '1') return true;
  if (body[at] == '0') return false;
  return fallback;
}

// The project is called `name` in this file and `project` in the agent tools and
// in the workspace routes. Reading only one of them means a caller that guessed wrong
// gets "没有这个项目" about a project that is right there.
String projectValue(const String& body) {
  String value = bodyValue(body, "name");
  if (value.length() == 0) value = bodyValue(body, "project");
  return value;
}

String projectFromQuery(const String& query) {
  String value = formValue(query, "name");
  if (value.length() == 0) value = formValue(query, "project");
  return value;
}

String bodyValue(const String& body, const char* key) {
  String value = jsonField(body, key);
  if (value.length() == 0) value = formValue(body, key);
  return value;
}

// Connectivity is a question about the transport, not about the key: does the
// host resolve, does something accept the connection, does TLS complete. Asking
// it separately is what lets an operator tell "wrong URL" from "wrong key"
// without reading a serial console. No request is sent, so no tokens are spent
// and no key leaves the board.
String pingProviderJson(const String& id) {
  const AiProvider::Info& provider = AiProvider::find(id);
  const AiProvider::Endpoint ep = AiProvider::endpoint(provider);

  IPAddress ip;
  const uint32_t started = millis();
  const bool resolved = WiFi.hostByName(ep.host.c_str(), ip) == 1;
  const uint32_t dnsMs = millis() - started;

  bool connected = false;
  uint32_t connectMs = 0;
  if (resolved) {
    const uint32_t dialStart = millis();
    if (ep.tls) {
      WiFiClientSecure secure;
      // Same trade the chat path makes: there is no RTC, so there is no clock to
      // check a certificate against. The probe answers "is it reachable", not
      // "is it the right server".
      secure.setInsecure();
      secure.setHandshakeTimeout(10);
      // 按域名拨，不按 IP：SNI 是握手的一部分，用 IP 字面量拨号会让
      // Cloudflare 这类前置直接关掉连接（`connect_ms` 400 ms 左右失败，
      // 而同一个地址用域名拨是通的）。ip 只用来填 dns_ms。
      connected = secure.connect(ep.host.c_str(), ep.port);
      secure.stop();
    } else {
      WiFiClient plain;
      plain.setTimeout(5);  // seconds, not ms
      connected = plain.connect(ip, ep.port);
      plain.stop();
    }
    connectMs = millis() - dialStart;
  }

  String json;
  json.reserve(360);
  json += F("{\"ok\":");
  json += (resolved && connected) ? F("true") : F("false");
  json += F(",\"provider\":");
  json += jsonQuote(String(provider.id));
  json += F(",\"host\":");
  json += jsonQuote(ep.host);
  json += F(",\"port\":");
  json += String(ep.port);
  json += F(",\"tls\":");
  json += ep.tls ? F("true") : F("false");
  json += F(",\"custom\":");
  json += ep.custom ? F("true") : F("false");
  json += F(",\"path\":");
  json += jsonQuote(ep.path);
  json += F(",\"dns_ms\":");
  json += String(dnsMs);
  json += F(",\"connect_ms\":");
  json += String(connectMs);
  json += F(",\"message\":");
  if (!resolved) {
    json += jsonQuote(String("DNS 解析不了 ") + ep.host + "，检查拼写和上游 WiFi");
  } else if (!connected) {
    json += jsonQuote(String("能解析但连不上 ") + ep.host + ":" + String(ep.port) +
                       "，检查端口、防火墙，以及 http/https 是否写对");
  } else {
    json += jsonQuote(String("通了：") + ep.host + ":" + String(ep.port) +
                       (ep.tls ? "（TLS 握手完成）" : "（明文 HTTP）"));
  }
  json += '}';
  return json;
}

String jsonField(const String& body, const char* key) {
  const String needle = String('"') + key + '"';
  int at = body.indexOf(needle);
  if (at < 0) return String();
  at = body.indexOf(':', at + needle.length());
  if (at < 0) return String();
  ++at;
  while (at < static_cast<int>(body.length()) && (body[at] == ' ' || body[at] == '\t')) ++at;
  if (at >= static_cast<int>(body.length()) || body[at] != '"') return String();
  String out;
  for (int i = at + 1; i < static_cast<int>(body.length()); ++i) {
    const char c = body[i];
    if (c == '\\' && i + 1 < static_cast<int>(body.length())) {
      const char n = body[i + 1];
      if (n == '"' || n == '\\' || n == '/') {
        out += n;
        ++i;
        continue;
      }
      if (n == 'n' || n == 't' || n == 'r' || n == 'b' || n == 'f') {
        // A source file arrives with its tabs escaped. Dropping the backslash and
        // keeping the letter would turn every indent into an "t" and still parse.
        out += n == 'n' ? '\n' : (n == 't' ? '\t' : (n == 'r' ? '\r' : (n == 'b' ? '\b' : '\f')));
        ++i;
        continue;
      }
      if (n == 'u' && i + 5 < static_cast<int>(body.length())) {
        // \uXXXX is what some clients send for every non-ASCII character
        // (Python's json.dumps with ensure_ascii, curl with a hex form). Without
        // this the board stores "u6f14u793a" where the caller wrote 演示.
        unsigned code = 0;
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
          const char h = body[i + 2 + k];
          code <<= 4;
          if (h >= '0' && h <= '9') {
            code |= static_cast<unsigned>(h - '0');
          } else if (h >= 'a' && h <= 'f') {
            code |= static_cast<unsigned>(h - 'a' + 10);
          } else if (h >= 'A' && h <= 'F') {
            code |= static_cast<unsigned>(h - 'A' + 10);
          } else {
            ok = false;
            break;
          }
        }
        if (ok) {
          // A surrogate pair is two escapes; keep the high half and let the low one
          // arrive on its own, then encode the pair once both are known.
          unsigned pair = 0;
          if (code >= 0xD800 && code <= 0xDBFF && i + 11 < static_cast<int>(body.length()) &&
              body[i + 6] == '\\' && body[i + 7] == 'u') {
            unsigned low = 0;
            bool lowOk = true;
            for (int k = 0; k < 4; ++k) {
              const char h = body[i + 8 + k];
              low <<= 4;
              if (h >= '0' && h <= '9') {
                low |= static_cast<unsigned>(h - '0');
              } else if (h >= 'a' && h <= 'f') {
                low |= static_cast<unsigned>(h - 'a' + 10);
              } else if (h >= 'A' && h <= 'F') {
                low |= static_cast<unsigned>(h - 'A' + 10);
              } else {
                lowOk = false;
                break;
              }
            }
            if (lowOk && low >= 0xDC00 && low <= 0xDFFF) {
              pair = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
              code = pair;
              i += 6;
            }
          }
          if (code < 0x80) {
            out += static_cast<char>(code);
          } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
          } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
          } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
          }
          i += 5;
          continue;
        }
      }
      out += n;
      ++i;
      continue;
    }
    if (c == '"') return out;
    out += c;
  }
  return String();
}

String formValue(const String& body, const char* key) {
  const size_t keyLen = strlen(key);
  size_t pos = 0;
  while (pos <= body.length()) {
    const int amp = body.indexOf('&', pos);
    const String field = amp < 0 ? body.substring(pos) : body.substring(pos, amp);
    const int eq = field.indexOf('=');
    const String name = eq < 0 ? field : field.substring(0, eq);
    if (name.length() == keyLen && name.equals(String(key))) {
      String value = eq < 0 ? String() : field.substring(eq + 1);
      value.replace("+", " ");
      // %XX decoding, in place enough for ssid/password fields.
      String decoded;
      decoded.reserve(value.length());
      for (size_t i = 0; i < value.length(); ++i) {
        if (value[i] == '%' && i + 2 < value.length()) {
          char hex[3] = {value[i + 1], value[i + 2], 0};
          char* end = nullptr;
          const long v = strtol(hex, &end, 16);
          if (end != nullptr && *end == '\0') {
            decoded += static_cast<char>(v);
            i += 2;
            continue;
          }
        }
        decoded += value[i];
      }
      return decoded;
    }
    if (amp < 0) break;
    pos = static_cast<size_t>(amp) + 1;
  }
  return String();
}

// Phase 5.3: serve one file out of a published workspace app.
// The URL splits into <project>/<path>; the workspace itself already constrains
// both (lowercase project names, path segments of [A-Za-z0-9._-], no ".."), so
// this function only has to split the string. Anything that is not a real file
// in a real project ends at the store's own refusal.
// A published app or an agent page is MODEL-WRITTEN CODE served from the same
// host as the portal. Without a sandbox it runs with the visitor's session
// cookie in reach, so one bad line in a generated page could POST /api/wipe on
// behalf of whoever opened it. CSP `sandbox` hands the document an opaque
// origin: its own script still runs, but `document.cookie`, `localStorage` and
// same-origin `fetch('/api/...')` no longer address this board. An app that
// needs data gets it through the token'd per-app store, not through the portal.
const char* kSandboxCsp =
    "Content-Security-Policy: sandbox allow-scripts allow-forms allow-popups "
    "allow-modals allow-downloads\r\n";

void serveWorkspaceFile(const String& rest, bool draft, Response& out) {
  const int slash = rest.indexOf('/');
  const String name = slash < 0 ? rest : rest.substring(0, slash);
  String rel = slash < 0 ? String() : rest.substring(slash + 1);
  const int index = name.length() == 0 ? -1 : WorkspaceStore::findProject(name);
  out.contentType = "text/html; charset=utf-8";
  if (index < 0) {
    out.code = 404;
    out.reason = "Not Found";
      // 一个打不开的链接是应用管理最想知道的事：记下谁被请求过、而它已经不在了。
      AppManager::noteError(name.c_str(), APMGR_NOTFOUND, "请求了一个不存在的应用", 33);
    out.body = String(F("<!doctype html><meta charset=utf-8><title>404</title>"
                        "<body style='font:16px/1.6 system-ui;padding:2rem'>"
                        "<h1>没有这个应用</h1><p>工作区里没有 ")) +
               PortalPages::jsonEscape(name) + F("。</p>");
    return;
  }
  if (rel.length() == 0) {
    // "/a/<project>" and "/a/<project>/" both mean the project's start page:
    // one URL shape, one page, so a published link can be shared as-is.
    rel = String(WorkspaceStore::core()->items[index].root);
  }
  PsramString fileBody;
  char why[WS_WHY_MAX] = {0};
  bool drafted = draft;
  const bool served = draft ? WorkspaceStore::readFile(index, rel, &fileBody, why, sizeof(why))
                            : WorkspaceStore::readPublished(index, rel, &fileBody, &drafted, why,
                                                            sizeof(why));
  if (!served) {
    out.code = 404;
    out.reason = "Not Found";
      {
        // 记在项目名下，不记在请求者名下：页面上的“这个应用缺文件”才是能修的描述。
        String what(F("请求的文件不在了："));
        what += rel;
        AppManager::noteError(name.c_str(), APMGR_NOTFOUND, what.c_str(),
                              static_cast<size_t>(what.length()));
      }
    out.body = String(F("<!doctype html><meta charset=utf-8><title>404</title>"
                        "<body style='font:16px/1.6 system-ui;padding:2rem'>"
                        "<h1>没有这个文件</h1><p>")) +
               PortalPages::jsonEscape(rel) +
               F("</p><p>") + jsonQuote(String(why)) +
               F("</p><p>项目 " SITE_ORIGIN "/a/") + PortalPages::jsonEscape(name) +
               F("/ 里只有这些文件，看看是不是路径写错了。</p>");
    return;
  }
  out.contentType = ws_content_type(rel.c_str(), rel.length());
  // A workspace app is editable at any second, exactly like an agent page.
  out.extraHeader = "X-Agent-App: 1\r\n";
  out.extraHeader += kSandboxCsp;
  out.body = String(fileBody.c_str(), static_cast<unsigned int>(fileBody.length()));
  // 应用存不了东西在浏览器里（沙箱是不透明源，localStorage 会被拒），
  // 所以它需要自己的那块存储的令牌。令牌按项目一个，只换给这个应用自己的页面：
  // 打开 A 的访客最多学到 A 的令牌，动不了 B。
  if (out.body.indexOf("__APP_TOKEN__") >= 0) {
    const String token = WorkspaceStore::appToken(index);
    if (token.length() == APPDATA_TOKEN_LEN) out.body.replace("__APP_TOKEN__", token);
  }
}

// 页面里那些绝对链接（导航、跳转、CORS 头、示例命令）都写死成 SITE_ORIGIN，
// 因为劫持模式下地址栏本来就该是那个域名。局域网模式下它解析不出来，所以
// 响应出门前替换成板子真实的地址 —— 一处替换管住十几个页面，也不用把每个
// 模板改成相对路径。
void resolveInner(const String& method, const String& path, const String& query, const String& host,
             const String& agent, const String& body, NetManager* net, CaptureLog* log,
             const String& apIp, const String& apSsid, bool secure, Response& out) {
  const bool post = method.equalsIgnoreCase("POST");
  const bool put = method.equalsIgnoreCase("PUT");
  const bool put_or_delete = put || method.equalsIgnoreCase("DELETE");
  // ?name= is shared by /cloud/load, /cloud/edit; empty means "new page".
  const String name = formValue(query, "name");

  // The chat room and the AI page are plain-HTTP only: over TLS we just point
  // the browser at the http:// address instead of paying for a second handshake.
  if (secure &&
      (path.startsWith("/chat") || path == "/ai" || path == "/ai/" || path.startsWith("/api/chat") ||
       path == "/api/ai" || path == "/api/agent" || path == "/p" || path.startsWith("/p/") ||
       path == "/agent" || path == "/agent/")) {
    out.code = 302;
    out.reason = "Found";
    out.contentType = "text/plain; charset=utf-8";
    out.extraHeader = "Location: " SITE_ORIGIN + path + "\r\n";
    out.body = "这个页面只在 " SITE_ORIGIN + path + " 提供（不加密，省一次握手）。\n";
    return;
  }

  if (path == "/ca.crt") {
    out.contentType = "application/x-x509-ca-cert";
    out.extraHeader = "Content-Disposition: attachment; filename=\"iflytek-trace-ca.crt\"\r\n";
    out.body = PORTAL_CA_PEM;
    return;
  }
  if (path == "/favicon.svg") {
    out.contentType = "image/svg+xml";
    out.body = ConfigPage::icon();
    return;
  }
  // The declarative-UI renderer. Handed out from flash as raw bytes: it is the
  // same script for /ai and /agent, and a second copy would be a second dialect.
  if (path == "/temml-0.14.1.js") {
    static const char gzipJs[] =
#include "../vendor/temml/temml.inc"
    ;
    out.contentType = "application/javascript; charset=utf-8";
    out.raw = gzipJs;
    out.rawLen = sizeof(gzipJs) - 1;
    out.extraHeader = F("Content-Encoding: gzip\r\nCache-Control: private, max-age=31536000, immutable\r\n");
    return;
  }
  if (path == "/ui.js") {
    out.contentType = "application/javascript; charset=utf-8";
    out.raw = UiRuntime::script();
    out.rawLen = UiRuntime::scriptLength();
    return;
  }
  // 外观：一份 CSS 与一段壳层脚本。两个都是 flash 里的字面量，走 out.raw
  // 直发，不占堆；页面里的 @@UIHEAD@@ / @@SHELL@@ 由 UiKit 在拼接时填好，
  // 所以关掉 JS 也还有完整的侧栏与标题。
  if (path == "/ui.css") {
    out.contentType = "text/css; charset=utf-8";
    out.raw = UiKit::css();
    out.rawLen = UiKit::cssLength();
    // The page links this with ?v=<build>, so a firmware update invalidates it;
    // until then a browser should keep it. `no-store` made every navigation
    // re-fetch 19 KB through a pipe that serves one request at a time.
    out.extraHeader = F("Cache-Control: public, max-age=600\r\n");
    return;
  }
  if (path == "/shell.js") {
    out.contentType = "application/javascript; charset=utf-8";
    out.raw = UiKit::script();
    out.rawLen = UiKit::scriptLength();
    out.extraHeader = F("Cache-Control: public, max-age=600\r\n");
    return;
  }
  if (path == "/agent" || path == "/agent/") {
    out.contentType = "text/html; charset=utf-8";
    out.body = AgentPage::html(apIp, apSsid);
    return;
  }
  // Pages the in-board agent published live in PSRAM: /p/<name>.
  if (path == "/p") {
    out.contentType = "text/html; charset=utf-8";
    out.body = PageStore::listHtml();
    return;
  }
  if (path.startsWith("/p/")) {
    String html;
    if (PageStore::get(path.substring(3), html)) {
      out.contentType = "text/html; charset=utf-8";
      out.extraHeader = "X-Agent-Page: 1\r\n";
      out.extraHeader += kSandboxCsp;
      out.body = html;
    } else {
      out.code = 404;
      out.reason = "Not Found";
      out.contentType = "text/html; charset=utf-8";
      out.body = String(F("<!doctype html><meta charset=utf-8><title>404</title>"
                          "<body style='font:16px/1.6 system-ui;padding:2rem'>"
                          "<h1>没有这一页</h1><p>/p/")) + path.substring(3) +
                  F(" 还没发布。让 agent 用 page_write 生成一个，或看 <a href=\"/p\">/p</a> 列表。</p>");
    }
    return;
  }
  // Published workspace apps. /a/<project>/<path> reads straight out of the
  // workspace, so there is no second copy to keep in sync with the first.
  if (path == "/a" || path.startsWith("/a/")) {
    // ?draft=1 发当前文件（工作台的预览框要看到正在改的东西）；要登录，因为
    // 那是还没发布的内容。
    const bool wantDraft = formValue(query, "draft") == "1";
    serveWorkspaceFile(path.startsWith("/a/") ? path.substring(3) : String(),
                       wantDraft && UserService::currentUser() >= 0, out);
    return;
  }
  // The shelf: pages that live on the relay host, so a power cut does not lose
  // them. Load = pull into PSRAM at the same name, so /p/<name> serves it.
  if (path == "/cloud") {
    out.contentType = "text/html; charset=utf-8";
    out.body = CloudPage::page(secure, String());
    return;
  }
  if (path == "/cloud/load" && !name.isEmpty()) {
    PsramString html;
    String err;
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    if (!Cloud::pull(name, html, err)) {
      out.code = 502;
      out.reason = "Bad Gateway";
      out.body = CloudPage::page(secure, err);
      return;
    }
    String putErr;
    if (!PageStore::put(name, html.c_str(), html.length(), putErr)) {
      out.code = 500;
      out.reason = "Internal Server Error";
      out.body = CloudPage::page(secure, putErr);
      return;
    }
    out.code = 302;
    out.reason = "Found";
    out.contentType = "text/plain; charset=utf-8";
    out.extraHeader = String(F("Location: /p/")) + name + F("\r\nCache-Control: no-store\r\n");
    out.body = String(F("已经载入 ")) + name;
    return;
  }
  if (path == "/cloud/edit") {
    PsramString html;
    Cloud::Item item;
    item.name = name;
    String err;
    const bool fromServer = !name.isEmpty() && Cloud::pull(name, html, err);
    if (!name.isEmpty() && !fromServer && err.indexOf(F("没有这个名字")) < 0 &&
        err.indexOf(F("连不上")) < 0 && err.indexOf(F("没配")) < 0) {
      out.code = 502;
      out.reason = "Bad Gateway";
      out.contentType = "text/html; charset=utf-8";
      out.body = CloudPage::page(secure, err);
      return;
    }
    if (!fromServer) {
      // New page, or one that only exists on the board: start from what PSRAM has.
      String local;
      if (name.isEmpty()) {
        out.code = 302;
        out.reason = "Found";
        out.contentType = "text/plain";
        out.extraHeader = "Location: /cloud\r\n";
        out.body = "";
        return;
      }
      if (PageStore::get(name, local)) html.assign(local.c_str(), local.length());
    }
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    out.body = CloudPage::editor(secure, name, item, html.c_str(), html.length(), fromServer);
    return;
  }
  if (path == "/cloud/save" && !strcmp(method.c_str(), "POST")) {
    const String pageName = formValue(body, "name");
    String src = formValue(body, "html");
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    if (!PageStore::validName(pageName) || pageName.isEmpty()) {
      out.code = 400;
      out.reason = "Bad Request";
      out.body = CloudPage::page(secure, String(F("名字只能用 a-z 0-9 . _ -，最多 24 个字符")));
      return;
    }
    if (src.isEmpty()) {
      src = F("<!doctype html><meta charset=utf-8><title>");
      src += pageName;
      src += F("</title><h1>");
      src += pageName;
      src += F("</h1><p>空页面，去 /cloud 编辑它。</p>");
    }
    String pushErr;
    const bool pushed = Cloud::push(pageName, src.c_str(), src.length(), pushErr);
    String putErr;
    const bool kept = PageStore::put(pageName, src.c_str(), src.length(), putErr);
    if (!pushed) {
      out.code = 502;
      out.reason = "Bad Gateway";
      out.body = CloudPage::page(secure, pushErr);
      return;
    }
    if (!kept) {
      out.code = 500;
      out.reason = "Internal Server Error";
      out.body = CloudPage::page(secure, putErr);
      return;
    }
    out.code = 302;
    out.reason = "Found";
    out.contentType = "text/plain; charset=utf-8";
    out.extraHeader = String(F("Location: /p/")) + pageName + F("\r\nCache-Control: no-store\r\n");
    out.body = String(F("已提交 ")) + pageName;
    return;
  }

  if (path == "/favicon.ico") {
    out.code = 404;
    out.reason = "Not Found";
    out.contentType = "text/plain";
    out.body = "";    return;
  }

  // The page proxy. /web is the address bar; every other entry carries the
  // target URL in the path, ghproxy style: /https://host/x, /raw/https://host/x,
  // /text/..., /fresh/... . It lives on HTTP and TLS alike, and the links it
  // hands back are root-relative, so both schemes work.
  if (path == "/web" || path == "/web/" || path == "/web/r") {
#if !WEB_PROXY_ENABLED
    // Parked on purpose (include/Config.h WEB_PROXY_ENABLED 0): the proxy costs a
    // TLS handshake per asset and a prefetch worker, and the AI pages need that
    // heap more. Say so instead of pretending it is a 404.
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    out.body = String(F("<!doctype html><html lang=zh-CN><meta charset=utf-8>"
                        "<meta name=viewport content='width=device-width,initial-scale=1'>"
                        "<title>网页代理已关闭</title>"
                        "<body style='margin:0;background:#0b1220;color:#e6edf7;"
                        "font:15px/1.7 system-ui,sans-serif;padding:32px'>"
                        "<h1 style='font-size:19px'>网页代理暂时关着</h1>"
                        "<p style='color:#8fa3c0'>这一版的堆要留给 AI 对话和 agent 的工具调用，"
                        "所以 include/Config.h 里 <code>WEB_PROXY_ENABLED</code> 是 0："
                        "板子不再替浏览器抓外站，<code>/web</code> 和 <code>/&lt;scheme&gt;://…</code> 都停用。</p>"
                        "<p style='color:#8fa3c0'>要开回来把它改成 1 再编译一次，导航和 /setup 的卡片会一起回来。</p>"
                        "<p><a style='color:#4d8dff' href=\"/\">回首页</a></p>"));
    return;
#endif
  }
  if (path == "/play" || path == "/play/") {
    // The arcade hub baked into flash. Its links point at /play/<name>, which is
    // why the generated copy has /p/ rewritten; the cloud copies keep /p/ and are
    // served by the relay host instead.
    const BuiltinGame* hub = BuiltinGames::find("arcade");
    if (hub != nullptr) {
      out.raw = hub->html;
      out.rawLen = hub->length;
      return;
    }
  }
  if (path.startsWith("/play/")) {
    const String wanted = path.substring(6);
    const BuiltinGame* game = BuiltinGames::find(wanted);
    if (game != nullptr) {
      out.raw = game->html;
      out.rawLen = game->length;
      return;
    }
    out.code = 404;
    out.reason = "Not Found";
    String page;
    page.reserve(700);
    page += F("<!DOCTYPE html><html><head><meta charset=utf-8><title>板载游戏</title>"
              "<meta name=viewport content='width=device-width,initial-scale=1'></head>"
              "<body style=\"background:#05070d;color:#dbe4f3;font:15px/1.6 ui-sans-serif,system-ui;"
              "padding:20px\"><h1 style='font-size:18px'>没有这个板载页面</h1><p style='color:#8b9bb5'>"
              "<code>");
    page += PortalPages::escape(wanted);
    page += F("</code> 不在固件里。板载只有这些：</p><ul>");
    for (size_t i = 0; i < BuiltinGames::count(); ++i) {
      const BuiltinGame& item = BuiltinGames::at(i);
      page += F("<li><a style='color:#63e6ff' href=\"/play/");
      page += item.name;
      page += F("\">");
      page += item.name;
      page += F("</a> · ");
      page += String(static_cast<unsigned>(item.length / 1024));
      page += F(" KB</li>");
    }
    page += F("</ul><p><a style='color:#63e6ff' href=\"/play\">回街机厅</a></p></body></html>");
    out.body = page;
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/ota") {
    out.body = OtaPage::html();
    return;
  }
  if (path == "/api/agent/state") {
    // Served before routing on the HTTP portal; this copy keeps the TLS side
    // consistent, so a page opened over https can still read the transcript.
    // Phase 3.4: the checkpoint rides along with the transcript instead of in a
    // second request the page would have to keep in step.
    out.body = HarnessStore::attachCheckpoint(AgentSession::stateJson(formValue(query, "s")),
                                              UserService::currentUser());
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/agent/reset" && strcmp(method.c_str(), "POST") == 0) {
    // 清空共享的那一轮会话：页面上的「清空」按钮走这里，别的客户端下次
    // 轮询就会看到空 transcript。
    AgentSession::clear(formValue(query, "s"));
    out.body = String(F("{\"ok\":true}"));
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/duel/join") {
    // Two phones, one board: whoever asks first becomes player 1, the second one
    // player 2, and anything after that is a spectator. Nothing here is stored
    // in flash, so a reboot just resets the round.
    if (method != "POST") {
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.body = F("{\"ok\":false,\"message\":\"join 要 POST\"}");
    } else {
      out.body = DuelRoom::joinJson();
    }
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/duel/state") {
    if (method == "POST") {
      String err;
      if (!DuelRoom::putState(body, err)) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":\"")) + PortalPages::jsonEscape(err) +
                   F("\"}");
      } else {
        out.body = String(F("{\"ok\":true,\"seq\":")) + String(DuelRoom::seq()) + '}';
      }
    } else {
      const String since = formValue(query, "since");
      out.body = DuelRoom::stateJson(since.length() > 0 ? static_cast<uint32_t>(since.toInt()) : 0);
    }
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/duel/blob") {
    // Turn based games (pool, boards) keep their whole world in this one blob.
    // The revision check is what stops the losing phone from undoing a move it
    // never saw.
    if (method == "POST") {
      String err;
      int code = 200;
      if (!DuelRoom::putBlob(body, err, code)) {
        out.code = code;
        out.reason = code == 409 ? "Conflict" : (code == 413 ? "Payload Too Large" : "Bad Request");
        out.body = String(F("{\"ok\":false,\"seq\":")) + err + F("}");
      } else {
        out.body = String(F("{\"ok\":true,\"seq\":")) + String(DuelRoom::blobSeq()) + '}';
      }
    } else {
      const String since = formValue(query, "since");
      out.body = DuelRoom::blobJson(since.length() > 0 ? static_cast<uint32_t>(since.toInt()) : 0);
    }
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/ota") {
    // GET is harmless from either portal (the HTTP side serves it too, before
    // routing, so this copy is what :443 answers). Uploads only work over the
    // plain-HTTP portal because that handler streams the body straight into
    // Update: the TLS side caps request bodies at a few hundred bytes.
    if (strcmp(method.c_str(), "POST") != 0) {
      out.body = Ota::statusJson();
      out.contentType = "application/json; charset=utf-8";
      out.extraHeader = "Cache-Control: no-store\r\n";
      return;
    }
    out.code = 405;
    out.reason = "Method Not Allowed";
    out.contentType = "application/json";
    out.body = F("{\"ok\":false,\"message\":\"固件上传请走 http://www.iflytek.com/api/ota（不加密那条）\"}");
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }
  if (path == "/api/ota/pull") {
    // The board fetches the relay's newest image and flashes it itself: this is
    // the path an "OTA agent" ends up using, and it also works when nobody has a
    // .bin handy on their phone.
    if (strcmp(method.c_str(), "POST") != 0) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.contentType = "application/json";
      out.body = F("{\"ok\":false,\"message\":\"POST /api/ota/pull\"}");
      return;
    }
    String version;
    String url;
    String sha;
    size_t bytes = 0;
    String err;
    if (!Cloud::fwLatest(version, url, sha, bytes, err)) {
      out.code = 502;
      out.reason = "Bad Gateway";
      out.contentType = "application/json";
      out.body = String(F("{\"ok\":false,\"message\":\"")) + PortalPages::jsonEscape(err) + F("\"}");
      return;
    }
    size_t written = 0;
    const bool ok = Ota::pullUrl(url, sha, err, written);
    String report;
    String ignored;
    Cloud::fwReport(version, ok, ok ? String("ok ") + String(static_cast<unsigned>(written)) + F(" B") : err, ignored);
    out.contentType = "application/json";
    out.extraHeader = "Cache-Control: no-store\r\n";
    out.body = String(F("{\"ok\":")) + (ok ? F("true") : F("false")) + F(",\"version\":\"") +
               PortalPages::jsonEscape(version) + F("\",\"bytes\":") + String(static_cast<unsigned>(written)) +
               F(",\"message\":\"") + PortalPages::jsonEscape(ok ? String("写好了，板子马上重启") : err) + F("\"}");
    if (ok) Ota::scheduleReboot(1800);
    return;
  }
  if (path == "/web" || path == "/web/") {
    // The address bar submits here; a filled-in u means a redirect to the
    // canonical path form (never a fetch, so a form GET cannot lose the target).
    const String typed = formValue(query, "u");
    if (typed.length() > 0) {
      out.code = 302;
      out.reason = "Found";
      out.contentType = "text/plain";
      out.body = "";
      out.extraHeader = String(F("Location: ")) +
                        WebProxy::canonical(typed, formValue(query, "text") == "1",
                                            formValue(query, "full") == "1") +
                        F("\r\nCache-Control: no-store\r\n");
      return;
    }
    out.contentType = "text/html; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    out.body = WebProxy::page(secure);
    return;
  }
  if (path == "/web/r") {
    // Legacy shape, kept so an old bookmark (or a page that copied it) still
    // lands somewhere: decode ?u= and bounce to the path form.
    const String typed = formValue(query, "u");
    if (typed.isEmpty()) {
      out.code = 302;
      out.reason = "Found";
      out.contentType = "text/plain";
      out.body = "";
      out.extraHeader = F("Location: /web\r\n");
      return;
    }
    out.code = 302;
    out.reason = "Found";
    out.contentType = "text/plain";
    out.body = "";
    out.extraHeader = String(F("Location: ")) +
                      WebProxy::canonical(typed, formValue(query, "text") == "1",
                                          formValue(query, "full") == "1") +
                      F("\r\n");
    return;
  }
  if (WebProxy::matches(path)) {
    WebProxy::handle(method, path, query, body, secure, out);
    return;
  }

  // ---------------------------------------------------------------- accounts
  // Reached only after the gate in HttpPortal::serveOne, so a request that gets
  // here either carries a live session or is one of the open paths. The admin
  // checks below are therefore about *which* signed-in user, not whether.
  if (path == "/login") {
    out.contentType = "text/html; charset=utf-8";
    out.body = LoginPage::html(apIp, UserService::needsSetup(), String());
    out.extraHeader = "Cache-Control: no-store\r\n";
    return;
  }

  if (path == "/api/session") {
    const int who = UserService::currentUser();
    String json;
    json.reserve(160);
    json += F("{\"ok\":true,\"setup\":");
    json += UserService::needsSetup() ? F("true") : F("false");
    json += F(",\"user\":");
    if (who >= 0) {
      json += F("{\"name\":\"");
      json += jsonString(UserService::nameOf(who));
      json += F("\",\"role\":\"");
      json += UserService::role(who) == AUTH_ROLE_ADMIN ? F("admin") : F("user");
      json += F("\",\"tokens_today\":");
      const auth_t* a = UserService::core();
      json += String(static_cast<unsigned long>(a != nullptr ? a->users[who].day_tokens : 0));
      json += F(",\"tokens_max\":");
      json += String(static_cast<unsigned long>(a != nullptr ? a->users[who].day_tokens_max : 0));
      json += '}';
    } else {
      json += F("null");
    }
    json += '}';
    setJson(out, json);
    return;
  }

  if (path == "/api/login" || path == "/api/setup") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"请用 POST\"}"));
      return;
    }
    const bool setup = path == "/api/setup";
    if (setup && !UserService::needsSetup()) {
      // The create-admin form must not be a second way in once an account exists.
      out.code = 409;
      out.reason = "Conflict";
      setJson(out, F("{\"ok\":false,\"message\":\"已经存在管理员账号\"}"));
      return;
    }
    const String name = jsonField(body, "user");
    const String pass = jsonField(body, "pass");
    char why[AUTH_AUDIT_TEXT] = {};
    String token;
    bool ok = setup ? UserService::createFirstAdmin(name, pass, why, sizeof(why))
                    : UserService::login(name, pass, &token, why, sizeof(why));
    if (ok && setup) {
      // Creating the account signs you in: making the visitor type the same
      // password twice to prove they remember something they set four
      // milliseconds ago is ceremony, not security.
      ok = UserService::login(name, pass, &token, why, sizeof(why));
    }
    if (!ok) {
      out.code = 401;
      out.reason = "Unauthorized";
      String json = F("{\"ok\":false,\"message\":\"");
      json += jsonString(why[0] != '\0' ? why : "登录失败");
      json += F("\"}");
      setJson(out, json);
      return;
    }
    // The cookie is HttpOnly: the pages have no reason to read the token, and a
    // script that cannot read it cannot leak it to a page the agent published.
    out.extraHeader = String(F("Set-Cookie: sid=")) + token +
                      F("; Path=/; HttpOnly; SameSite=Lax; Max-Age=43200\r\n");
    out.extraHeader += F("Cache-Control: no-store\r\n");
    setJson(out, F("{\"ok\":true}"));
    return;
  }

  if (path == "/api/logout") {
    UserService::logout(UserService::currentToken());
    if (!post) {
      // The nav bar links here, so a plain click has to land somewhere
      // readable: JSON in a browser tab looks like a bug.
      out.code = 303;
      out.reason = "See Other";
      out.contentType = "text/plain; charset=utf-8";
      out.extraHeader = F("Location: /login\r\nSet-Cookie: sid=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0\r\n");
      out.extraHeader += F("Cache-Control: no-store\r\n");
      out.body = "已退出登录。";
      return;
    }
    out.extraHeader = F("Set-Cookie: sid=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0\r\n");
    out.extraHeader += F("Cache-Control: no-store\r\n");
    setJson(out, F("{\"ok\":true}"));
    return;
  }

  if (path == "/api/users") {
    if (put_or_delete) {
      const String name = formValue(query, "name");
      char why[AUTH_AUDIT_TEXT] = {};
      // PUT with a body changes today's ceilings; without one it removes the
      // account. A DELETE always removes. "Change the budget" and "delete the
      // account" must not be one keystroke apart on a page where both are
      // buttons next to a name.
      if (put && body.length() > 0) {
        // Both fields are read as JSON — bare numbers and quoted strings alike.
        // The page happens to send strings (prompt() gives it strings), so for a
        // long time this route only worked for that one client: sending
        // {"tokens":2000000,"cost":0.5} silently fell back to the default token
        // quota and to milli 0, and **0 means "no money budget"** — a client that
        // asked for a *smaller* ceiling removed the ceiling.
        const bool hasTokens = body.indexOf(F("\"tokens\"")) >= 0;
        const bool hasCost = body.indexOf(F("\"cost\"")) >= 0;
        const long tokensIn = jsonNumber(body, "tokens", -1);
        const double yuanIn = jsonDecimal(body, "cost", -1.0);
        // Written but unreadable is a 400, not a silent default: the whole point
        // of accepting numbers is that the caller means a number.
        if ((hasTokens && tokensIn <= 0) || (hasCost && yuanIn < 0.0)) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, F("{\"ok\":false,\"message\":\"上限要写成数字：{\\\"tokens\\\":2000000,"
                         "\\\"cost\\\":0.5}（元，0 表示不限）\"}"));
          return;
        }
        const uint32_t tokens = tokensIn > 0 ? (uint32_t)tokensIn : (uint32_t)AUTH_DEFAULT_TOKEN_QUOTA;
        // The page speaks yuan because that is the unit on a bill; the ledger
        // keeps thousandths so no rounding happens twice.
        const double yuan = yuanIn >= 0.0 ? yuanIn : 0.0;
        const uint32_t milli = (uint32_t)(yuan * 1000.0 + 0.5);
        if (!UserService::setBudget(name, tokens, milli, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, String(F("{\"ok\":true,\"tokens\":")) + String((unsigned long)tokens) +
                            F(",\"cost_milli\":") + String((unsigned long)milli) + '}');
        return;
      }
      if (!UserService::removeUser(name, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
        return;
      }
      setJson(out, F("{\"ok\":true}"));
      return;
    }
    if (!post) {
      setJson(out, UserService::usersJson());
      return;
    }
    const String name = jsonField(body, "user");
    const String pass = jsonField(body, "pass");
    const bool admin = body.indexOf("\"admin\":true") >= 0;
    char why[AUTH_AUDIT_TEXT] = {};
    // Two writes on one endpoint: creating an account and changing a password
    // are both "POST a user with a password", and a separate path would only
    // duplicate the body parse and the error mapping.
    const bool changePassword = jsonField(body, "action") == "pass";
    const bool done = changePassword ? UserService::setPassword(name, pass, why, sizeof(why))
                                     : UserService::addUser(name, pass, admin, why, sizeof(why));
    if (!done) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
      return;
    }
    setJson(out, F("{\"ok\":true}"));
    return;
  }

  if (path == "/accounts" || path == "/accounts/") {
    out.body = AccountsPage::html(apIp, UserService::nameOf(UserService::currentUser()));
    return;
  }

  // ---- skills (Phase 3.7) ----
  // The catalog with its on/off bits, plus a preview: `?q=<question>` returns the
  // exact index block the agent would inject, which is the only way to see the
  // ranking without reading a transcript.
  // 工作台是唯一一个"改文件"的界面，所以它自己也要在管理门内（见 adminOnlyPath）。
  if (path == "/backup" || path == "/backup/") {
    out.body = BackupPage::html(apIp);
    return;
  }

  if (path == "/apps" || path == "/apps/") {
    out.body = AppsPage::html(apIp);
    return;
  }
  if (path == "/workflows" || path == "/workflows/") {
      out.body = WorkflowsPage::html(apIp);
      return;
    }
    if (path == "/studio" || path == "/studio/") {
    out.body = StudioPage::html(apIp);
    return;
  }
    if (path == "/skills" || path == "/skills/") {
    out.body = SkillsPage::html(apIp);
    return;
  }
  if (path == "/api/skills") {
    if (put_or_delete || post) {
      const String id = body.length() > 0 ? jsonField(body, "id") : formValue(query, "id");
      bool on = true;
      if (body.length() > 0) {
        on = jsonFlag(body, "enabled", true);
      } else {
        on = formValue(query, "enabled") != "0";
      }
      char why[96] = {0};
      if (!SkillService::setEnabled(id, on, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
        return;
      }
      setJson(out, String(F("{\"ok\":true,\"id\":")) + jsonQuote(id) +
                          F(",\"enabled\":") + (on ? F("true") : F("false")) + F("}"));
      return;
    }
    if (path == "/api/skills") {
      String json = F("{\"ok\":true,\"persistent\":");
      json += SkillService::persistent() ? F("true") : F("false");
      json += F(",\"skills\":");
      json += SkillService::listJson();
      const String question = formValue(query, "q");
      if (question.length() > 0) {
        const String block = SkillService::promptBlock(question);
        json += F(",\"block\":");
        json += jsonQuote(block);
        json += F(",\"matched\":");
        json += block.length() > 0 ? F("true") : F("false");
      }
      json += F("}");
      setJson(out, json);
      return;
    }
  }

  // ---- skill bodies (GOAL §12 的"在线编辑", 2026-12-09) ----
  // 改的是注入系统提示的那几段话，不是脚本：存下来的是文本，下一条消息生效，
  // 不用重启。改过的存在 LittleFS 的 skb<index> 里，恢复内置就是把这个值删掉。
  // 写这一段是管理员级的：它改的是每个账号的 Agent 都照着做的指令（见
  // src/HttpPortal.cpp 的 adminOnlyPath），只读留在这里只是为了别把页面拆成两条路。
  if (path == "/api/skills/body") {
    if (post || put_or_delete) {
      const String id = body.length() > 0 ? jsonField(body, "id") : formValue(query, "id");
      const bool reset = jsonFlag(body, "reset", false) || formValue(query, "reset") == "1";
      char why[128] = {0};
      const bool saved = reset ? SkillService::resetBody(id, why, sizeof(why))
                               : SkillService::setBody(id, jsonField(body, "text"), why, sizeof(why));
      if (!saved) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
        return;
      }
      setJson(out, SkillService::bodyTextJson(id));
      return;
    }
    const String json = SkillService::bodyTextJson(formValue(query, "id"));
    if (json.startsWith(F("{\"ok\":false"))) {
      out.code = 400;
      out.reason = "Bad Request";
    }
    setJson(out, json);
    return;
  }

  // ---- conversations (Phase 3.2) ----
  // The store is per account: every call carries the user from the gate, so a
  // second login on the same device cannot list or delete the first one's
  // threads.
  if (path == "/api/sessions") {
    const int user = UserService::currentUser();
    if (user < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      setJson(out, F("{\"ok\":false,\"need_login\":true}"));
      return;
    }
    if (put_or_delete) {
      // One endpoint for the three mutations that name a session, because they
      // all take an id in the query and a short `action`; splitting them would
      // triplicate the argument parsing.
      const String action = formValue(query, "action");
      const String id = formValue(query, "id");
      char why[96] = {};
      if (method.equalsIgnoreCase("DELETE")) {
        const bool sweep = formValue(query, "sweep") == "1";
        const int gone = SessionStore::remove(user, id, sweep, why, sizeof(why));
        if (gone < 0) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, String(F("{\"ok\":true,\"removed\":")) + String(gone) + '}');
        return;
      }
      if (action == "rename") {
        if (!SessionStore::rename(user, id, jsonField(body, "title"), why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, F("{\"ok\":true}"));
        return;
      }
      if (action == "archive" || action == "unarchive") {
        if (!SessionStore::setArchived(user, id, action == "archive", why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, F("{\"ok\":true}"));
        return;
      }
      if (action == "branch") {
        const uint16_t at = (uint16_t)formValue(query, "at").toInt();
        String fresh;
        if (!SessionStore::branch(user, id, at, &fresh, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
          return;
        }
        setJson(out, String(F("{\"ok\":true,\"id\":\"")) + fresh + F("\"}"));
        return;
      }
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, F("{\"ok\":false,\"message\":\"action 只能是 rename / archive / unarchive / branch\"}"));
      return;
    }
    if (!post) {
      setJson(out, SessionStore::listJson(user, query));
      return;
    }
    const String title = jsonField(body, "title");
    String fresh;
    char why[96] = {};
    if (!SessionStore::create(user, title, &fresh, why, sizeof(why))) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}"));
      return;
    }
    setJson(out, String(F("{\"ok\":true,\"id\":\"")) + fresh + F("\"}"));
    return;
  }
  if (path == "/api/sessions/turns") {
    const int user = UserService::currentUser();
    if (user < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      setJson(out, F("{\"ok\":false,\"need_login\":true}"));
      return;
    }
    setJson(out, SessionStore::turnsJson(user, formValue(query, "id")));
    return;
  }

  // Phase 5.3: the workspace over HTTP. Every branch answers with the store's own
  // Chinese refusal instead of a bare status: "没有这个文件" and "这段原文在文件里出现
  // 了 2 处" are the two things a caller can act on, and a 400 alone is not.
  if (path == "/api/workspace" || path.startsWith("/api/workspace/")) {
    out.contentType = "application/json; charset=utf-8";
    out.extraHeader = "Cache-Control: no-store\r\n";
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    char why[WS_WHY_MAX] = {0};
    const bool del = method.equalsIgnoreCase("DELETE");

    if (path == "/api/workspace") {
      if (method.equalsIgnoreCase("GET")) {
        if (WorkspaceStore::persistent() && !WorkspaceStore::ensureLoaded()) {
          out.code = 503;
          out.reason = "Service Unavailable";
          out.body = F("{\"ok\":false,\"message\":\"工作区索引不可用\"}");
          return;
        }
        out.body = String(F("{\"ok\":true,\"persistent\":")) +
                   (WorkspaceStore::persistent() ? "true" : "false") +
                   F(",\"projects\":") + WorkspaceStore::projectsJson() + F("}");
        return;
      }
      if (post) {
        // `name` is the field every caller here uses, but the agent tools and the
        // file route call the same thing `project`; accepting both is cheaper than
        // making people read the source to find out which one this route picked.
        String wanted = bodyValue(body, "name");
        if (wanted.length() == 0) wanted = bodyValue(body, "project");
        const int index = WorkspaceStore::create(wanted, bodyValue(body, "title"),
                                                 bodyValue(body, "root"), why, sizeof(why));
        if (index < 0) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
          return;
        }
        out.body = String(F("{\"ok\":true,\"project\":")) + WorkspaceStore::projectJson(index) +
                   F("}");
        return;
      }
      if (del) {
        const int index = WorkspaceStore::findProject(projectFromQuery(query));
        if (index < 0) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote("没有这个项目") + F("}");
          return;
        }
        if (!WorkspaceStore::remove(index, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
          return;
        }
        out.body = F("{\"ok\":true}");
        return;
      }
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.body = F("{\"ok\":false,\"message\":\"工作区只支持 GET/POST/DELETE\"}");
      return;
    }

    if (path == "/api/workspace/files") {
      const int index = WorkspaceStore::findProject(projectFromQuery(query));
      String json;
      if (index < 0 || !WorkspaceStore::listFiles(index, &json, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = json;
      return;
    }

    if (path == "/api/workspace/file") {
      // PUT carries the file in the body, so its project/path come from there too;
      // GET and DELETE address it in the query, where a URL can name it.
      // 项目在 body 里叫 name（和 /api/workspace 一致），Agent 工具里叫 project；
      // 两种都收，不然只有读过源码的人知道该传哪个。
      const String name = put ? projectValue(body) : projectFromQuery(query);
      const String filePath = put ? pickValue(body, "path", "file") : formValue(query, "path");
      const int index = WorkspaceStore::findProject(name);
      if (index < 0) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote("没有这个项目") + F("}");
        return;
      }
      if (del) {
        if (!WorkspaceStore::removeFile(index, filePath, why, sizeof(why))) {
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
          return;
        }
        out.body = F("{\"ok\":true}");
        return;
      }
      if (put) {
        bool changed = false;
        const String mode = bodyValue(body, "mode");
        if (mode == "patch") {
          unsigned hits = 0;
          const bool ok = WorkspaceStore::patchFile(index, filePath, bodyValue(body, "find"),
                                                    bodyValue(body, "replace"), &hits, &changed,
                                                    why, sizeof(why));
          if (ok) {
            out.body = String(F("{\"ok\":true,\"changed\":")) + (changed ? "true" : "false") +
                       F(",\"hits\":") + String(hits) + F("}");
            return;
          }
        } else {
          const String text = bodyValue(body, "text");
          const bool ok = WorkspaceStore::writeFile(index, filePath, text.c_str(), text.length(),
                                                    &changed, why, sizeof(why), mode == "create");
          if (ok) {
            out.body = String(F("{\"ok\":true,\"changed\":")) + (changed ? "true" : "false") +
                       F(",\"bytes\":") + String(static_cast<unsigned long>(text.length())) +
                       F("}");
            return;
          }
        }
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      // GET: the file itself as text. A binary file would need out.raw plus a buffer
      // that outlives this call, and nothing on this board writes one yet.
      PsramString fileBody;
      if (!WorkspaceStore::readFile(index, filePath, &fileBody, why, sizeof(why))) {
        out.code = 404;
        out.reason = "Not Found";
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      const char* type = ws_content_type(filePath.c_str(), filePath.length());
      out.body = String(F("{\"ok\":true,\"path\":")) + jsonQuote(filePath) + F(",\"type\":") +
                 jsonQuote(String(type)) + F(",\"bytes\":") +
                 String(static_cast<unsigned long>(fileBody.length())) + F(",\"text\":") +
                 jsonQuote(String(fileBody.c_str())) + F("}");
      return;
    }

    if (path == "/api/workspace/snapshot" && post) {
      const int index = WorkspaceStore::findProject(bodyValue(body, "name"));
      String id;
      if (index < 0 ||
          !WorkspaceStore::snapshot(index, bodyValue(body, "label"), &id, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"id\":")) + jsonQuote(id) + F("}");
      return;
    }

    if (path == "/api/workspace/publish" && (post || del)) {
      const int index = WorkspaceStore::findProject(bodyValue(body, "name"));
      const String version = bodyValue(body, "version");
      // An empty version means UNPUBLISH in ws_publish, and a POST that forgot the
      // field must not take an app offline while answering ok. Unpublishing has its
      // own verb for that reason.
      if (post && version.length() == 0) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote("上线要指定一个版本号（先 snapshot）；下线请用 DELETE") + F("}");
        return;
      }
      if (index < 0 ||
          !WorkspaceStore::publish(index, del ? String() : version, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = F("{\"ok\":true}");
      return;
    }

    // Roll the working copy back to a snapshot. The files of a version are
    // content-addressed blobs that never left the flash, so this only rewrites the
    // index - and it is the same call the agent's workspace_rollback tool makes, so
    // the route existing is what makes that tool testable without an LLM in the loop.
    if (path == "/api/workspace/restore" && post) {
      const int index = WorkspaceStore::findProject(bodyValue(body, "name"));
      const String version = bodyValue(body, "version");
      if (index < 0 ||
          !WorkspaceStore::restoreVersion(index, version, why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("没有这个项目")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"version\":")) + jsonQuote(version) + F("}");
      return;
    }

    out.code = 404;
    out.reason = "Not Found";
    out.body = F("{\"ok\":false,\"message\":\"工作区没有这个接口\"}");
    return;
  }
  // ---------------------- 应用数据（5.5） ----------------------
  //
  // 沙箱把应用变成不透明源，所以它发过来的是跨源请求：应答必须带 CORS 头，
  // 否则浏览器拿到了也会把响应体锁起来。这个接口在登录门之外，认的是应用自己的
  // 令牌——应用是公开的，它的数据也就和它的页面一样公开，但不能跨应用。
  if (path == "/api/appdata") {
    // A GET or a DELETE has no body, so the same three values may arrive in the
    // query string. Reading only the body made every GET answer "没有这个应用"
    // while the PUT beside it worked — the request was fine, the reader was not.
    const String app = pickValue(body, "app", "name").length() > 0
                           ? pickValue(body, "app", "name")
                           : formValue(query, "app");
    const String key = pickValue(body, "key", "k").length() > 0 ? pickValue(body, "key", "k")
                                                                : formValue(query, "key");
    const String token = pickValue(body, "token", "t").length() > 0
                             ? pickValue(body, "token", "t")
                             : formValue(query, "token");
    // `rev` 只从 query 读：PATCH 的正文本身就是一个键值对象，在正文里找 "rev"
    // 会和"某个应用真的存了一个叫 rev 的键"撞车。GET 没有正文，PUT/DELETE 的正文
    // 只有一个 value，统一走 query 就不会有歧义。
    const String revText = formValue(query, "rev");
    const bool hasRev = revText.length() > 0;
    const bool options = method.equalsIgnoreCase("OPTIONS");
    out.extraHeader = "Access-Control-Allow-Origin: *\r\n"
                      "Access-Control-Allow-Methods: GET, PUT, POST, PATCH, DELETE, OPTIONS\r\n"
                      "Access-Control-Allow-Headers: Content-Type\r\n"
                      "Access-Control-Max-Age: 600\r\n";
    if (options) {
      out.code = 204;
      out.reason = "No Content";
      out.contentType = "text/plain; charset=utf-8";
      return;
    }

    const int index = WorkspaceStore::findProject(app);
    char why[APPDATA_STATUS_MAX];
    why[0] = '\0';
    if (index < 0) {
      out.code = 404;
      out.reason = "Not Found";
      out.body = String(F("{\"ok\":false,\"error\":\"app\",\"message\":")) +
                 jsonQuote(appdata_status_text(APPDATA_ERR_APP)) + F("}");
      return;
    }
    const String expected = WorkspaceStore::appToken(index);
    if (expected.length() != APPDATA_TOKEN_LEN || token != expected) {
      out.code = 403;
      out.reason = "Forbidden";
      // 令牌不对说明有别的页面在试这块数据：这条错误比一次 403 更值得留在页面上。
      AppManager::noteError(app.c_str(), APMGR_AUTH, "应用数据令牌不对", 24);
      out.body = String(F("{\"ok\":false,\"error\":\"token\",\"message\":")) +
                 jsonQuote(appdata_status_text(APPDATA_ERR_TOKEN)) + F("}");
      return;
    }

    if (path == "/api/appdata" && method.equalsIgnoreCase("GET")) {
      if (key.length() == 0) {
        out.body = WorkspaceStore::appDataJson(index);
        return;
      }
      PsramString value;
      if (!WorkspaceStore::appDataGet(index, key, &value, why, sizeof(why))) {
        out.code = 404;
        out.reason = "Not Found";
        out.body = String(F("{\"ok\":false,\"error\":\"key\",\"message\":")) +
                   jsonQuote(why[0] != '\0' ? String(why) : String("这个键还没有值")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"key\":")) + jsonQuote(key) + F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(value.length()));
      // 读一个键就要能拿到版本号，否则"读到再条件写"这条协议的第一步无处落脚。
      out.body += F(",\"rev\":");
      out.body += String(static_cast<unsigned long>(WorkspaceStore::appDataRev(index)));
      out.body += F(",\"value\":");
      out.body += jsonQuote(String(value.c_str(), static_cast<unsigned int>(value.length())));
      out.body += '}';
      return;
    }

    if (path == "/api/appdata" && (method.equalsIgnoreCase("PUT") || method.equalsIgnoreCase("POST"))) {
      // An empty value is a legal thing to store, so "no value at all" has to be
      // told apart from "an empty one"; otherwise a truncated body silently
      // overwrites a key with nothing.
      if (body.indexOf("\"value\"") < 0 && body.indexOf("\"v\"") < 0) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"error\":\"value\",\"message\":")) +
                   jsonQuote(String("要带 value 字段（存空字符串就写两对引号）")) + F("}");
        return;
      }
      const String value = pickValue(body, "value", "v");
      uint32_t revOut = 0;
      const appdata_status_t st = WorkspaceStore::appDataSetRev(
          index, key, value.c_str(), value.length(), hasRev, revText.c_str(), revText.length(),
          &revOut, why, sizeof(why));
      if (st != APPDATA_OK) {
        if (st == APPDATA_ERR_CONFLICT) {
          // 409 不是错误日志：两个人同时改同一块数据是正常的事，页面拿到当前版本号
          // 重读一遍就能继续。留在应用错误列表里只会把真正的问题挤掉。
          out.code = 409;
          out.reason = "Conflict";
          out.body = String(F("{\"ok\":false,\"error\":\"conflict\",\"rev\":")) +
                     String(static_cast<unsigned long>(revOut)) + F(",\"message\":") +
                     jsonQuote(why[0] != '\0' ? String(why)
                                                : String(appdata_status_text(st))) +
                     F("}");
        } else {
          // 配额写满是应用自己的问题（它在漏存东西），不是攻击，所以单独一类。
          if (st == APPDATA_ERR_QUOTA) {
            AppManager::noteError(app.c_str(), APMGR_QUOTA, why, strlen(why));
          }
          out.code = 400;
          out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"error\":")) +
                     jsonQuote(String(appdata_status_name(st))) + F(",\"message\":") +
                     jsonQuote(why[0] != '\0' ? String(why) : String("写不进去")) + F("}");
        }
        return;
      }
      out.body = String(F("{\"ok\":true,\"key\":")) + jsonQuote(key) + F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(value.length()));
      out.body += F(",\"rev\":");
      out.body += String(static_cast<unsigned long>(revOut));
      out.body += '}';
      return;
    }

    if (path == "/api/appdata" && method.equalsIgnoreCase("DELETE")) {
      uint32_t revOut = 0;
      const appdata_status_t st = WorkspaceStore::appDataRemoveRev(
          index, key, hasRev, revText.c_str(), revText.length(), &revOut, why, sizeof(why));
      if (st == APPDATA_ERR_CONFLICT) {
        out.code = 409;
        out.reason = "Conflict";
        out.body = String(F("{\"ok\":false,\"error\":\"conflict\",\"rev\":")) +
                   String(static_cast<unsigned long>(revOut)) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why)
                                              : String(appdata_status_text(st))) +
                   F("}");
        return;
      }
      if (st != APPDATA_OK) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"error\":")) +
                   jsonQuote(String(appdata_status_name(st))) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why) : String("删不掉")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"removed\":")) + jsonQuote(key) + F(",\"rev\":");
      out.body += String(static_cast<unsigned long>(revOut));
      out.body += '}';
      return;
    }

    if (path == "/api/appdata" && method.equalsIgnoreCase("PATCH")) {
      // 一次请求改多个键：要么全成，要么一个都不动（存储层先把整份请求算完再动 flash）。
      // 正文就是一层的键值对象 —— 不是 {"value": ...}，也不是数组。
      const String dels = formValue(query, "del");
      size_t written = 0;
      size_t removed = 0;
      uint32_t revOut = 0;
      const appdata_status_t st = WorkspaceStore::appDataPatch(
          index, body.c_str(), body.length(), dels, hasRev, revText.c_str(), revText.length(),
          &written, &removed, &revOut, why, sizeof(why));
      if (st == APPDATA_ERR_CONFLICT) {
        out.code = 409;
        out.reason = "Conflict";
        out.body = String(F("{\"ok\":false,\"error\":\"conflict\",\"rev\":")) +
                   String(static_cast<unsigned long>(revOut)) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why)
                                              : String(appdata_status_text(st))) +
                   F("}");
        return;
      }
      if (st != APPDATA_OK) {
        if (st == APPDATA_ERR_QUOTA) {
          AppManager::noteError(app.c_str(), APMGR_QUOTA, why, strlen(why));
        }
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"error\":")) +
                   jsonQuote(String(appdata_status_name(st))) + F(",\"message\":") +
                   jsonQuote(why[0] != '\0' ? String(why) : String("改不进去")) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"rev\":")) +
                 String(static_cast<unsigned long>(revOut)) + F(",\"set\":") +
                 String(static_cast<unsigned long>(written)) + F(",\"del\":") +
                 String(static_cast<unsigned long>(removed)) + F("}");
      return;
    }

    out.code = 405;
    out.reason = "Method Not Allowed";
    out.body = F("{\"ok\":false,\"message\":\"用法：GET / PUT / PATCH / DELETE /api/appdata"
                  "（PATCH 的正文是一层键值对象，?del=a,b 删键，?rev=N 做条件写）\"}");
    return;
  }

  if (path == "/knowledge") {
    const int user = UserService::currentUser();
    if (user < 0 || UserService::role(user) != AUTH_ROLE_ADMIN) {
      out.code = 403;
      out.reason = "Forbidden";
      out.body = F("<!doctype html><meta charset=utf-8><title>知识库</title>"
                   "<h1>需要管理员</h1><a href=\"/\">回到工作台</a>");
      return;
    }
    out.body = KnowledgePage::html();
    return;
  }

  // ---- 知识库（6.1）：页面与接口均由管理员门保护 ----
  if (path == "/api/kb") {
    const int kbUser = UserService::currentUser();
    if (kbUser < 0) {
      out.contentType = "application/json; charset=utf-8";
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    if (method.equalsIgnoreCase("GET")) {
      const String kbQuery = formValue(query, "q");
      out.contentType = "application/json; charset=utf-8";
      if (kbQuery.length() > 0) {
        out.body = KnowledgeStore::searchJson(kbUser, kbQuery, 12000);
      } else {
        out.body = KnowledgeStore::listJson(kbUser);
      }
      return;
    }
    if (method.equalsIgnoreCase("PUT") || method.equalsIgnoreCase("POST")) {
      const String id = bodyValue(body, "id");
      const String title = bodyValue(body, "title");
      const String typeName = bodyValue(body, "type");
      const String text = bodyValue(body, "text");
      String docId(id);
      if (docId.length() == 0) {
        char made[16];
        snprintf(made, sizeof(made), "kb%08lx",
                 static_cast<unsigned long>(esp_random() & 0xFFFFFFFFul));
        docId = made;
      }
      char why[KB_WHY_MAX] = {0};
      const kb_type_t type =
          typeName.length() > 0 ? kb_type_from_name(typeName.c_str(), typeName.length()) : KB_TYPE_TEXT;
      const bool ok = KnowledgeStore::addText(kbUser, docId, title, type, text.c_str(),
                                              text.length(), why, sizeof(why));
      out.contentType = "application/json; charset=utf-8";
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
      } else {
        out.body = String(F("{\"ok\":true,\"id\":")) + jsonQuote(docId) + F("}");
      }
      return;
    }
    if (method.equalsIgnoreCase("DELETE")) {
      char why[KB_WHY_MAX] = {0};
      const bool ok = KnowledgeStore::removeDoc(kbUser, formValue(query, "id"), why, sizeof(why));
      out.contentType = "application/json; charset=utf-8";
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
      } else {
        out.body = F("{\"ok\":true}");
      }
      return;
    }
    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"只支持 GET/PUT/DELETE\"}");
    return;
  }

  // 备份：导出走 GET，恢复分两步（先分段上传，再 apply）。
  // 分段不是花样：一次 96 KB 的 POST 要一整块连续内部堆，这块板子上没有。
  if (path == "/api/backup" || path.startsWith("/api/backup/")) {
    out.contentType = "application/json; charset=utf-8";
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }

    if (path == "/api/backup" && method.equalsIgnoreCase("GET")) {
      out.body = BackupStore::statusJson();
      return;
    }

    if (path == "/api/backup/export" && method.equalsIgnoreCase("GET")) {
      size_t len = 0;
      size_t entries = 0;
      size_t leftOut = 0;
      char why[BK_WHY_MAX] = {0};
      const char* bundle = BackupStore::exportBundle(&len, &entries, &leftOut, why, sizeof(why));
      if (bundle == nullptr || len == 0) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      // 正文直接从 PSRAM 缓冲发出去，不再复制一份到 String：
      // 内部堆只剩几十 KB，复制一次等于把一份备份变成两次内存开销。
      out.contentType = "application/octet-stream";
      out.extraHeader = F("Content-Disposition: attachment; filename=\"board-backup.bin\"\r\n");
      out.extraHeader += F("X-Backup-Entries: ");
      out.extraHeader += static_cast<unsigned>(entries);
      out.extraHeader += F("\r\nX-Backup-Left-Out: ");
      out.extraHeader += static_cast<unsigned>(leftOut);
      out.extraHeader += F("\r\n");
      out.raw = bundle;
      out.rawLen = len;
      return;
    }

    if (path == "/api/backup/upload" &&
        (method.equalsIgnoreCase("PUT") || method.equalsIgnoreCase("POST"))) {
      const long ofs = formValue(query, "ofs").toInt();
      size_t filled = 0;
      char why[BK_WHY_MAX] = {0};
      if (!BackupStore::uploadAppend(body.c_str(), body.length(),
                                    static_cast<size_t>(ofs < 0 ? 0 : ofs), &filled, why,
                                    sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"bytes\":")) + static_cast<unsigned>(filled) + F("}");
      return;
    }

    if (path == "/api/backup/upload" && method.equalsIgnoreCase("DELETE")) {
      BackupStore::uploadCancel();
      out.body = F("{\"ok\":true,\"cancelled\":true}");
      return;
    }

    if (path == "/api/backup/apply" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      const bool dryRun = formValue(query, "dry") == "1";
      size_t added = 0;
      size_t overwritten = 0;
      size_t skipped = 0;
      size_t refused = 0;
      char why[BK_WHY_MAX] = {0};
      const bool ok = BackupStore::apply(dryRun, &added, &overwritten, &skipped, &refused, why,
                                        sizeof(why));
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"dry\":")) + (dryRun ? "true" : "false") +
                 F(",\"added\":") + static_cast<unsigned>(added) + F(",\"overwritten\":") +
                 static_cast<unsigned>(overwritten) + F(",\"skipped\":") +
                 static_cast<unsigned>(skipped) + F(",\"refused\":") +
                 static_cast<unsigned>(refused) + F("}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/backup、GET /api/backup/export、PUT /api/backup/upload?ofs=、POST /api/backup/apply[?dry=1]、DELETE /api/backup/upload\"}");
    return;
  }
  if (path == "/api/cloud" || path.startsWith("/api/cloud/")) {
    out.contentType = "application/json; charset=utf-8";

    if (path == "/api/cloud" && method.equalsIgnoreCase("GET")) {
      out.body = CloudSync::statusJson();
      return;
    }

    if (path == "/api/cloud/sync" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      // 排队而不是当场跑完。一轮实测 40–70 秒（157 条逐条 GET/PUT），而这个
      // 请求要跨着它活着 —— 中间那道 C5 转发器对"收到请求、还没写回一个字节"
      // 的连接只等 40 秒，客户端于是拿到 RemoteDisconnected，而板子还在同步。
      // 结果看 GET /api/cloud 的 last（at/pushed/pulled/conflicts）。
      char why[96] = {0};
      if (!CloudSync::requestRun(why, sizeof(why))) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"running\":");
        out.body += CloudSync::running() ? F("true") : F("false");
        out.body += F(",\"queued\":");
        out.body += CloudSync::queued() ? F("true") : F("false");
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"}");
        return;
      }
      out.code = 202;
      out.body = F("{\"ok\":true,\"queued\":true,\"message\":\"同步排上了：一轮要几十秒，"
                   "结果看 GET /api/cloud 的 last.pushed / last.pulled\"}");
      return;
    }

    if (path == "/api/cloud/auto" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      // 定时同步的开关。0 = 关。上限在 CloudSync 里（一天），这里只负责把 400 说清楚。
      // 这里数的是**数字**而不是字符串：{"minutes":5} 才是人写的形状，
      // jsonNumber 认它，bodyValue 只认带引号的那种。
      const long minutes = jsonNumber(body, "minutes", -1);
      if (minutes < 0) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"要带 minutes（0 表示关掉，上限 1440）\"}");
        return;
      }
      char why[96] = {0};
      if (!CloudSync::setAutoMinutes(static_cast<uint32_t>(minutes), why, sizeof(why))) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"}");
        return;
      }
      out.body = F("{\"ok\":true,\"minutes\":");
      out.body += String(static_cast<unsigned long>(CloudSync::autoMinutes()));
      out.body += F(",\"nextIn\":");
      out.body += String(static_cast<unsigned long>(CloudSync::autoNextInSeconds()));
      out.body += F("}");
      return;
    }

    if (path == "/api/cloud/backup" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      char why[96] = {0};
      size_t bytes = 0;
      int backupId = 0;
      const bool ok = CloudSync::pushBackup(why, sizeof(why), &bytes, &backupId);
      out.code = ok ? 200 : 502;
      out.body = F("{\"ok\":");
      out.body += ok ? F("true") : F("false");
      out.body += F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(bytes));
      out.body += F(",\"backupId\":");
      out.body += String(backupId);
      if (!ok) {
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"");
      }
      out.body += F("}");
      return;
    }

    // 云端有哪几份包。原样转发服务器的 JSON：这一份只有人要看，机器用的是
    // 下面的 restore。
    if (path == "/api/cloud/backups" && method.equalsIgnoreCase("GET")) {
      char why[96] = {0};
      String list;
      if (!CloudSync::listBackups(&list, why, sizeof(why))) {
        out.code = 502;
        out.body = F("{\"ok\":false,\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"}");
        return;
      }
      out.body = list;
      return;
    }

    // 把云端某一份取回来落地。dry=1 只报数：恢复会覆盖整块板子的数据，先看一眼
    // 要比先动手便宜。
    if (path == "/api/cloud/restore" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      const String idText = formValue(query, "id");
      const int backupId = idText.toInt();
      const bool dryRun = formValue(query, "dry") == "1";
      char why[128] = {0};
      CloudSync::Restore result;
      const bool ok = CloudSync::restore(backupId, dryRun, &result, why, sizeof(why));
      out.code = ok ? 200 : 502;
      out.body = F("{\"ok\":");
      out.body += ok ? F("true") : F("false");
      out.body += F(",\"id\":");
      out.body += String(backupId);
      out.body += F(",\"dryRun\":");
      out.body += dryRun ? F("true") : F("false");
      out.body += F(",\"bytes\":");
      out.body += String(static_cast<unsigned long>(result.bytes));
      out.body += F(",\"added\":");
      out.body += String(result.added);
      out.body += F(",\"overwritten\":");
      out.body += String(result.overwritten);
      out.body += F(",\"skipped\":");
      out.body += String(result.skipped);
      out.body += F(",\"refused\":");
      out.body += String(result.refused);
      if (!ok) {
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"");
      }
      out.body += F("}");
      return;
    }

    // 等决定的那几条。只列出来，不替人挑：一条可能是别人的新改动，另一条可能是
    // 自己刚写的，同一个按钮盖下去总有一条是错的。
    if (path == "/api/cloud/conflicts" && method.equalsIgnoreCase("GET")) {
      out.body = CloudSync::conflictsJson();
      return;
    }

    // 替人执行一次决定：body {"key":"…","pick":"local"|"remote"}。只动这一条，
    // 所以整轮同步卡在冲突上时也能一条一条解开。
    if (path == "/api/cloud/resolve" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      const String key = bodyValue(body, "key");
      const String pick = bodyValue(body, "pick");
      const bool keepLocal = pick.equalsIgnoreCase("local");
      // all=1（或 "all":true）＝把 /api/cloud/conflicts 此刻列出来的每一条都按
      // 同一个方向解掉。键由服务端现取清单算，客户端点不到没显示过的行。
      const bool all = jsonNumber(body, "all", 0) != 0 || body.indexOf("\"all\":true") >= 0;
      if (!keepLocal && !pick.equalsIgnoreCase("remote")) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"pick 只能是 local 或 remote\"}");
        return;
      }
      if (!all && key.length() == 0) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"要带 key（哪一条冲突），或者 all=1 一次解掉全部\"}");
        return;
      }
      char why[128] = {0};
      if (all) {
        int failed = 0;
        const int done = CloudSync::resolveAll(keepLocal, &failed, why, sizeof(why));
        out.code = done > 0 ? 200 : 502;
        out.body = F("{\"ok\":");
        out.body += done > 0 ? F("true") : F("false");
        out.body += F(",\"kept\":\"");
        out.body += keepLocal ? F("local") : F("remote");
        out.body += F("\",\"resolved\":");
        out.body += String(done);
        out.body += F(",\"failed\":");
        out.body += String(failed);
        if (why[0] != '\0') {
          out.body += F(",\"message\":\"");
          out.body += jsonString(String(why));
          out.body += F("\"");
        }
        out.body += F("}");
        return;
      }
      const bool ok = CloudSync::resolve(key.c_str(), keepLocal, why, sizeof(why));
      out.code = ok ? 200 : 502;
      out.body = F("{\"ok\":");
      out.body += ok ? F("true") : F("false");
      out.body += F(",\"key\":\"");
      out.body += jsonString(key);
      out.body += F("\",\"kept\":\"");
      out.body += keepLocal ? F("local") : F("remote");
      out.body += F("\"");
      if (!ok) {
        out.body += F(",\"why\":\"");
        out.body += jsonString(String(why));
        out.body += F("\"");
      }
      out.body += F("}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/cloud、POST /api/cloud/sync、POST /api/cloud/backup、GET /api/cloud/backups、POST /api/cloud/restore?id=N[&dry=1]、GET /api/cloud/conflicts、POST /api/cloud/resolve、POST /api/cloud/auto\"}");
    return;
  }
  if (path == "/api/sync" || path.startsWith("/api/sync/")) {
    out.contentType = "application/json; charset=utf-8";

    if (path == "/api/sync" && method.equalsIgnoreCase("GET")) {
      // ???????? 47 ??????? 6.5 ?????"???????"
      // ??????scan=1 ?????/??????????? scanned ???
      out.body = SyncStore::statusJson(formValue(query, "scan") == "1");
      return;
    }

    if (path == "/api/sync/export" && method.equalsIgnoreCase("GET")) {
      PsramString bundle;
      size_t records = 0;
      size_t leftOut = 0;
      char why[SYNC_WHY_MAX] = {0};
      if (!SyncStore::exportBundle(&bundle, &records, &leftOut, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      // 包本身是文本（状态头 + #BODIES + 正文），Content-Type 说清楚，
      // 下载名固定，用户拿到的就是一个能再喂回来的文件。
      out.contentType = "text/plain; charset=utf-8";
      out.extraHeader = F("Content-Disposition: attachment; filename=\"board-sync.txt\"\r\n");
      out.extraHeader += F("X-Sync-Records: ");
      out.extraHeader += static_cast<unsigned>(records);
      out.extraHeader += F("\r\nX-Sync-Left-Out: ");
      out.extraHeader += static_cast<unsigned>(leftOut);
      out.extraHeader += F("\r\n");
      out.body = String(bundle.c_str(), static_cast<unsigned>(bundle.length()));
      return;
    }

    if (path == "/api/sync/import" &&
        (method.equalsIgnoreCase("POST") || method.equalsIgnoreCase("PUT"))) {
      size_t applied = 0;
      size_t conflicts = 0;
      size_t queued = 0;
      size_t skipped = 0;
      char why[SYNC_WHY_MAX] = {0};
      const bool ok = SyncStore::importBundle(body.c_str(), body.length(), &applied, &conflicts,
                                             &queued, &skipped, why, sizeof(why));
      if (!ok) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(why) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"applied\":")) + static_cast<unsigned>(applied) +
                 F(",\"conflicts\":") + static_cast<unsigned>(conflicts) + F(",\"queued\":") +
                 static_cast<unsigned>(queued) + F(",\"skipped\":") +
                 static_cast<unsigned>(skipped) + F("}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/sync、GET /api/sync/export、POST /api/sync/import\"}");
    return;
  }

  if (path == "/api/workflows" || path.startsWith("/api/workflows/")) {
    out.contentType = "application/json; charset=utf-8";
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }

    if (path == "/api/workflows" && method.equalsIgnoreCase("GET")) {
      out.body = WorkflowStore::listJson();
      return;
    }

    // Create. A trigger the board does not implement is refused here rather than
    // stored as "manual": a schedule that quietly became manual is worse than an
    // error, because nothing will ever tell the user it never ran.
    if (path == "/api/workflows" && (post || method.equalsIgnoreCase("PUT"))) {
      const String name = pickValue(body, "name", "wf");
      const String title = bodyValue(body, "title");
      String triggerText = pickValue(body, "trigger", "when");
      if (triggerText.length() == 0) triggerText = "manual";
      const wf_trigger_t trigger = wf_trigger_from(triggerText.c_str(), triggerText.length());
      char why[WF_WHY_MAX] = {0};
      if (trigger == WF_TRIGGER_COUNT) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"trigger 只能是 manual、every 或 daily\"}");
        return;
      }
      const uint16_t every = static_cast<uint16_t>(
          jsonNumber(body, "every", jsonNumber(body, "minutes", 0)));
      const uint16_t at = static_cast<uint16_t>(
          jsonNumber(body, "at", jsonNumber(body, "minute", 0)));
      const String prompt = bodyValue(body, "prompt");
      if (!WorkflowStore::create(name, title, static_cast<uint8_t>(trigger), every, at, prompt, why,
                                 sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"name\":")) + jsonQuote(name) + F(",\"page\":") +
                 jsonQuote(WorkflowStore::pageName(name)) + F("}");
      return;
    }

    if (path == "/api/workflows/run" && post) {
      const String name = pickValue(body, "name", "wf");
      char why[WF_WHY_MAX] = {0};
      if (!WorkflowStore::runNow(name, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = F("{\"ok\":true,\"queued\":true,\"note\":\"一秒内开始跑，结果写成页面\"}");
      return;
    }

    if ((method.equalsIgnoreCase("PATCH") || method.equalsIgnoreCase("PUT") || post) &&
        path != "/api/workflows") {
      out.code = 405;
      out.body = F("{\"ok\":false,\"message\":\"只有 /api/workflows 和 /api/workflows/run\"}");
      return;
    }

    // Enable/disable rides on PUT with a body: the name is in the body, not the
    // path, because a workflow name is user text and does not belong in a URL
    // segment that the router would have to unescape.
    if (path == "/api/workflows" && method.equalsIgnoreCase("PATCH")) {
      const String name = pickValue(body, "name", "wf");
      const String on = pickValue(body, "enabled", "on");
      const bool enabled = on == "true" || on == "1" || on == "on";
      char why[WF_WHY_MAX] = {0};
      if (!WorkflowStore::setEnabled(name, enabled, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"enabled\":")) + (enabled ? "true" : "false") + F("}");
      return;
    }

    if (path == "/api/workflows" && method.equalsIgnoreCase("DELETE")) {
      String name = formValue(query, "name");
      if (name.length() == 0) name = pickValue(body, "name", "wf");
      char why[WF_WHY_MAX] = {0};
      if (!WorkflowStore::remove(name, why, sizeof(why))) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":")) + jsonQuote(String(why)) + F("}");
        return;
      }
      out.body = F("{\"ok\":true}");
      return;
    }

    out.code = 405;
    out.body = F("{\"ok\":false,\"message\":\"用法：GET/POST/PATCH/DELETE /api/workflows、POST /api/workflows/run\"}");
    return;
  }

  // Bring-up probe for the SDIO link. Admin-only and deliberately read-mostly: it
// pulses one pin and reports what CMD5 answered, which is the one measurement that
// tells "wiring" apart from "coprocessor held in reset".
if (path == "/api/c5/probe") {
  if (UserService::currentUser() < 0) {
    out.code = 401;
    out.body = F("{\"ok\":false,\"need_login\":true}");
    return;
  }
  const String mode = formValue(query, "mode");
  // A link that is up but cannot answer is exactly the case the probe is for, so
  // take the bus back instead of refusing. Only a READY link is left alone: tearing
  // one of those down would break a working uplink to run a diagnostic.
  // float / release / climb 是三种"改变链路本身"的模式：它们本来就要先把总线拿下来，
  // 所以"链路正通着"不是拒绝它们的理由。其余模式都是在测一条活着的总线，上行好时
  // 才该拒绝。
  const bool changes_link = mode == "float" || mode == "release" ||
                            mode == "climb" || mode == "climb4" || mode == "reset";
  if (C5Link::instance().started()) {
    if (C5Link::instance().ready() && !changes_link) {
      out.code = 409;
      out.body = F("{\"ok\":false,\"message\":\"链路已经起来了，先别探\"}");
      return;
    }
    C5Link::instance().end();
  }
  // hold / wait 是秒表上的旋钮：从机卡住时，20 ms 的复位脉冲和 2.2 s 的等待
  // 都不够，而这两个数字只有现场能定。上限 10 s，免得有人把它当定时器用。
  uint32_t hold = static_cast<uint32_t>(formValue(query, "hold").toInt());
  uint32_t wait = static_cast<uint32_t>(formValue(query, "wait").toInt());
  if (hold > 10000) hold = 10000;
  if (wait > 10000) wait = 10000;
  // from / count 只给 pinmap 用，别的地方传 0 就是默认值。
  int from = formValue(query, "from").toInt();
  int count = formValue(query, "count").toInt();
  if (from < 0) from = 0;
  if (count < 0) count = 0;
  const String pinList = formValue(query, "pins");
  const int d0Pin = formValue(query, "d0").toInt();
  out.body = String(F("{\"ok\":true,\"result\":")) +
             C5Link::instance().probe(mode, hold, wait, from, count, pinList,
                                      d0Pin > 0 ? d0Pin : 10) + "}";
  out.contentType = "application/json; charset=utf-8";
  return;
}

  // ---------------------- C5 的 WiFi（1.5 / 1.6 的验收入口） ----------------------
  //
  // 板子上有两个射频：S3 自己的 2.4 GHz 与 C5 的 5 GHz。上行到底走谁、C5 连到了哪个
  // AP，光看 /api/status 答不出来——那里只有 SDIO 链路的计数，没有 C5 的 STA 状态。
  // 这四条路由把 C5 那一半翻出来。
  //
  // 扫描是异步的：POST 只把命令发出去，结果靠 C5 的事件一条条回来（快照在
  // C5Link::scanEntries()），所以客户端要"发一次、过一秒读一次"。
  if (path == "/api/c5/wifi" || path == "/api/c5/scan" || path == "/api/c5/connect" ||
      path == "/api/c5/reconnect" || path == "/api/c5/disconnect") {
    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    out.contentType = "application/json; charset=utf-8";
    C5Link& link = C5Link::instance();
    // IPv4 在线上是网络字节序，JSON 里要人看得懂的点分十进制。
    auto ipText = [](uint32_t v) {
      char buf[16];
      snprintf(buf, sizeof(buf), "%u.%u.%u.%u", (unsigned)(v & 0xFF),
               (unsigned)((v >> 8) & 0xFF), (unsigned)((v >> 16) & 0xFF),
               (unsigned)((v >> 24) & 0xFF));
      return String(buf);
    };

    if (path == "/api/c5/scan" && !post) {
      proto_scan_entry_t list[C5Link::kScanMax];
      const int n = link.scanEntries(list, C5Link::kScanMax);
      String json = F("{\"ok\":true,\"state\":\"");
      json += link.scanState();
      json += F("\",\"count\":");
      json += String(n);
      json += F(",\"at_ms\":");
      json += String(link.scanAtMs());
      json += F(",\"items\":[");
      for (int i = 0; i < n; ++i) {
        const proto_scan_entry_t& e = list[i];
        if (i > 0) json += ',';
        String ssid;
        const size_t slen = e.ssid_len < sizeof(e.ssid) ? e.ssid_len : sizeof(e.ssid);
        for (size_t k = 0; k < slen; ++k) ssid += static_cast<char>(e.ssid[k]);
        json += F("{\"ssid\":\"");
        json += jsonString(ssid);
        json += F("\",\"rssi\":");
        json += String(static_cast<int>(e.rssi));
        json += F(",\"channel\":");
        json += String(static_cast<int>(e.channel));
        json += F(",\"band\":\"");
        json += e.band == 1 ? "5" : "2.4";
        json += F("\",\"auth\":");
        json += String(static_cast<int>(e.authmode));
        json += '}';
      }
      json += F("]}");
      out.body = json;
      return;
    }

    if (path == "/api/c5/scan") {
      if (!link.ready()) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"message\":\"上行链路还没到 READY：先看 /api/status 的 c5link\"}");
        return;
      }
      const bool sent = link.scan();
      out.code = sent ? 200 : 502;
      out.body = sent ? String(F("{\"ok\":true,\"sent\":true}"))
                      : String(F("{\"ok\":false,\"message\":\"扫描命令没发出去\"}"));
      return;
    }

    if (path == "/api/c5/connect") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST：{\\\"ssid\\\":\\\"…\\\",\\\"pass\\\":\\\"…\\\"}\"}");
        return;
      }
      const String ssid = pickValue(body, "ssid", "name");
      const String pass = pickValue(body, "pass", "password");
      if (ssid.length() == 0) {
        out.code = 400;
        out.body = F("{\"ok\":false,\"message\":\"要带 ssid\"}");
        return;
      }
      // The limits come from protocol/proto_codec.h and are checked on all three
      // sides. Saying which one broke here beats a 502 from the radio later: the
      // wire field carries 63 bytes, so a 64-hex raw PSK cannot travel at all.
      if (ssid.length() > PROTO_SSID_MAX) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":\"SSID 最多 32 字节，这个有 ")) +
                   String((unsigned)ssid.length()) + F(" 字节\"}");
        return;
      }
      if (pass.length() > PROTO_PASS_MAX || (pass.length() > 0 && pass.length() < PROTO_PASS_MIN)) {
        out.code = 400;
        out.body = String(F("{\"ok\":false,\"message\":\"密码要么留空（开放网络），要么 8 到 63 字节；"
                            "64 位十六进制 PSK 协议里放不下，按口令填。这个有 ")) +
                   String((unsigned)pass.length()) + F(" 字节\"}");
        return;
      }
      if (!link.ready()) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"message\":\"上行链路还没到 READY：先看 /api/status 的 c5link\"}");
        return;
      }
      const bool sent = link.connect(ssid.c_str(), ssid.length(), pass.c_str(), pass.length());
      if (!sent) {
        out.code = 502;
        out.body = F("{\"ok\":false,\"message\":\"连接命令没发出去\"}");
        return;
      }
      out.body = String(F("{\"ok\":true,\"sent\":true,\"ssid\":\"")) + jsonString(ssid) + '"' + '}';
      return;
    }

    // 重连：不带凭据，让 C5 用它自己 NVS 里存着的那一组。有人把密码填错（网页上的
    // "换网络"）或者某个测试故意把关联弄断之后，这条是唯一不需要口令就能把上行接回来
    // 的路——而这正是 UPLINK_VIA_C5 为 1 时最要紧的一条（板子的唯一地址就在 C5 的租约上）。
    if (path == "/api/c5/reconnect") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST（空 body）：用 C5 里存着的那一组凭据重新连\"}");
        return;
      }
      if (!link.ready()) {
        out.code = 409;
        out.body = F("{\"ok\":false,\"message\":\"上行链路还没到 READY：先看 /api/status 的 c5link\"}");
        return;
      }
      if (!link.reconnect()) {
        out.code = 502;
        out.body = F("{\"ok\":false,\"message\":\"重连命令没发出去\"}");
        return;
      }
      out.body = F("{\"ok\":true,\"sent\":true,\"from\":\"nvs\"}");
      return;
    }

    if (path == "/api/c5/disconnect") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST\"}");
        return;
      }
      const bool sent = link.disconnect();
      out.code = sent ? 200 : 502;
      out.body = sent ? String(F("{\"ok\":true,\"sent\":true}"))
                      : String(F("{\"ok\":false,\"message\":\"断开命令没发出去\"}"));
      return;
    }

    // GET /api/c5/wifi：C5 眼里的世界。四个快照都是"到了就存"，没有一个"看到过
    // 没有"的区分时，界面分不清"没连"和"还没问过"——所以每块都带 seen。
    proto_sta_state_t sta{};
    proto_ipinfo_t ip{};
    proto_link_stats_t remote{};
    const bool sta_seen = link.staState(&sta);
    const bool ip_seen = link.ipInfo(&ip);
    const bool stats_seen = link.remoteStats(&remote);
    // 这三块都是"C5 主动推、到了就存"，而 C5 并不会主动报 IP（连上之后也不自动
    // 推 STA 状态）。没人问过就直接读，界面永远看到 seen:false——分不清"没连上"
    // 和"还没问过"。所以缺什么就在这次请求里补问一次：发命令不阻塞，下一次读
    // 就有答案，而这一拍仍然如实回答 seen:false。
    // 还有第二种"看到过但没用"：连上之前问过一次，C5 老实回了 0.0.0.0，快照就
    // 从此记得"IP 是零"。所以已连上却读到零时要再问一遍——否则界面会一直说
    // "连上了，没有 IP"，而真实情况是"它拿到 IP 了，我们没再问"。没连上时不再
    // 反复问：C5 在没连上时只会回零，问了也白问，还白占一次 CMD53。
    const bool want_ip = !ip_seen || (ip.ip == 0 && sta_seen && sta.state == PROTO_STA_PHASE_CONNECTED);
    if (link.ready() && (!sta_seen || want_ip || !stats_seen)) {
      if (!sta_seen) link.requestState();
      if (want_ip) link.requestIpInfo();
      if (!stats_seen) link.requestStats();
    }
    String json = F("{\"ok\":true,\"ready\":");
    json += link.ready() ? "true" : "false";
    json += F(",\"state\":\"");
    json += link.stateName();
    json += F("\",\"khz\":");
    json += String(link.sdioKhz());
    json += F(",\"width\":");
    json += String(link.sdioWidth());

    json += F(",\"sta\":{\"seen\":");
    json += sta_seen ? "true" : "false";
    if (sta_seen) {
      json += F(",\"phase\":");
      json += String(static_cast<int>(sta.state));
      json += F(",\"connected\":");
      json += sta.state == PROTO_STA_PHASE_CONNECTED ? "true" : "false";
      json += F(",\"rssi\":");
      json += String(static_cast<int>(sta.rssi));
      json += F(",\"channel\":");
      json += String(static_cast<int>(sta.channel));
      json += F(",\"band\":\"");
      json += sta.band == 1 ? "5" : "2.4";
      json += F("\",\"ssid\":\"");
      String ssid;
      const size_t slen = sta.ssid_len < sizeof(sta.ssid) ? sta.ssid_len : sizeof(sta.ssid);
      for (size_t k = 0; k < slen; ++k) ssid += static_cast<char>(sta.ssid[k]);
      json += jsonString(ssid);
      json += '"';
    }
    json += '}';

    json += F(",\"ip\":{\"seen\":");
    json += ip_seen ? "true" : "false";
    if (ip_seen) {
      json += F(",\"ip\":\"");
      json += ipText(ip.ip);
      json += F("\",\"netmask\":\"");
      json += ipText(ip.netmask);
      json += F("\",\"gateway\":\"");
      json += ipText(ip.gateway);
      json += F("\",\"dns\":\"");
      json += ipText(ip.dns_primary);
      json += '"';
    }
    json += '}';

    json += F(",\"remote\":{\"seen\":");
    json += stats_seen ? "true" : "false";
    if (stats_seen) {
      json += F(",\"tx_frames\":");
      json += String(static_cast<unsigned>(remote.tx_frames));
      json += F(",\"rx_frames\":");
      json += String(static_cast<unsigned>(remote.rx_frames));
      json += F(",\"link_errors\":");
      json += String(static_cast<unsigned>(remote.link_errors));
    }
    json += '}';

    json += F(",\"scan\":{\"count\":");
    json += String(link.scanCount());
    json += F(",\"at_ms\":");
    json += String(link.scanAtMs());
    json += F("}}");
    out.body = json;
    return;
  }


  // ---------------------- 出口选择（1.6） ----------------------
  //
  // 两块板子的射频最后挂在同一个 /24 上（S3 的 STA 与 C5 的 STA 从同一台路由器
  // 各拿一个租约），所以"这一包走哪条路"没法用目的地址回答。规则表按域名后缀
  // 决定，绑定源地址把决定钉在连接上。
  if (path == "/api/net/route") {
    // Diagnostic: which netif would lwIP pick for this destination? The socket
    // layer answers EHOSTUNREACH immediately when ip4_route() returns NULL, and
    // that is invisible from outside, so this prints the decision itself.
    const String ip = formValue(query, "ip");
    if (ip.isEmpty()) {
      out.code = 400;
      out.reason = "Bad Request";
      out.body = String(F("{\"ok\":false,\"message\":\"要带 ip（例如 10.7.0.1）\"}"));
      return;
    }
    ip4_addr_t dst;
    if (ip4addr_aton(ip.c_str(), &dst) == 0) {
      out.code = 400;
      out.reason = "Bad Request";
      out.body = String(F("{\"ok\":false,\"message\":\"ip 看起来不是一个 IPv4 地址\"}"));
      return;
    }
    const String nif = UpstreamRouter::instance().routeProbe(ip4_addr_get_u32(&dst));
    String answer = String(F("{\"ok\":true,\"ip\":\"")) + ip + F("\",\"netif\":");
    if (nif.isEmpty()) {
      answer += F("null");
    } else {
      answer += '"';
      answer += nif;
      answer += '"';
    }
    answer += '}';
    out.body = answer;
    return;
  }

  if (path == "/api/net/routes") {
    UpstreamRouter& router = UpstreamRouter::instance();
    if (method == "GET") {
      out.body = router.statusJson();
      return;
    }
    if (method == "POST" || method == "PUT") {
      String host = bodyValue(body, "host");
      host.trim();
      if (host.isEmpty()) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":\"要带 host（域名后缀，例如 api.deepseek.com）\"}"));
        return;
      }
      // jsonNumber, not bodyValue: bodyValue() only looks at quoted strings, so
      // {"clear":1} used to fall through to the egress check below and answer
      // "egress 只能是 c5 或 default" for a request that had no egress at all.
      if (jsonNumber(body, "clear", 0) != 0 || body.indexOf("\"clear\":true") >= 0) {
        char why[96] = {0};
        if (!router.clearRule(host.c_str(), why, sizeof(why))) {
          out.code = 400;
        out.reason = "Bad Request";
          out.body = String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}");
          return;
        }
        out.body = String(F("{\"ok\":true,")) + router.statusJson().substring(1);
        return;
      }
      String pick = bodyValue(body, "egress");
      pick.trim();
      pick.toLowerCase();
      if (pick != "c5" && pick != "default") {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":\"egress 只能是 c5 或 default\"}"));
        return;
      }
      char why[96] = {0};
      if (!router.setRule(host.c_str(), pick == "c5" ? UpstreamRouter::Egress::C5
                                                     : UpstreamRouter::Egress::Default,
                          why, sizeof(why))) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":\"")) + jsonString(why) + F("\"}");
        return;
      }
      out.body = String(F("{\"ok\":true,")) + router.statusJson().substring(1);
      return;
    }
    out.code = 405;
    out.reason = "Method Not Allowed";
    out.body = String(F("{\"ok\":false,\"message\":\"GET 看规则，POST {\\\"host\\\",\\\"egress\\\":\\\"c5\\\"|\\\"default\\\"} 设置，"
                        "{\\\"host\\\",\\\"clear\\\":1} 删除\"}"));
    return;
  }

  // GET /api/net/bench?url=http://192.168.1.50:8099/65536&egress=c5&bytes=65536
  //
  // 1.8 要的是数字，不是承诺：同一条路读到底，报字节数、毫秒与 kB/s。
  // 和 /api/c5/fetch 的区别只有一个——这里不提前停在响应头之后。
  if (path == "/api/net/bench") {
    if (method != "GET") {
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.body = String(F("{\"ok\":false,\"message\":\"用 GET，参数 url=http://IPv4[:端口]/路径、"
                          "egress=c5|default、可选的 bytes（默认 65536，上限 262144）\"}"));
      return;
    }
    const String url = formValue(query, "url");
    if (url.isEmpty()) {
      out.code = 400;
      out.reason = "Bad Request";
      out.body = String(F("{\"ok\":false,\"message\":\"要带 url（http://IPv4[:端口]/路径）\"}"));
      return;
    }
    String pick = formValue(query, "egress");
    pick.trim();
    pick.toLowerCase();
    UpstreamRouter::Egress want = UpstreamRouter::Egress::C5;
    if (pick == "default") {
      want = UpstreamRouter::Egress::Default;
    } else if (!pick.isEmpty() && pick != "c5") {
      out.code = 400;
      out.reason = "Bad Request";
      out.body = String(F("{\"ok\":false,\"message\":\"egress 只能是 c5 或 default\"}"));
      return;
    }
    uint32_t maxBytes = 65536;
    const String asked = formValue(query, "bytes");
    if (!asked.isEmpty()) {
      const long v = asked.toInt();
      if (v <= 0) {
        out.code = 400;
        out.reason = "Bad Request";
        out.body = String(F("{\"ok\":false,\"message\":\"bytes 要是正数\"}"));
        return;
      }
      maxBytes = v > 262144 ? 262144u : static_cast<uint32_t>(v);
    }
    UpstreamRouter::FetchResult res{};
    char why[128] = {0};
    const bool ok = UpstreamRouter::instance().bench(url.c_str(), want, maxBytes, &res, why, sizeof(why));
    String json = String(F("{\"ok\":")) + (ok ? "true" : "false");
    json += F(",\"egress\":\"");
    json += res.egress;
    json += F("\",\"fell_back\":");
    json += res.fell_back ? "true" : "false";
    json += F(",\"source\":\"");
    json += res.source;
    json += F("\",\"code\":");
    json += String(res.status);
    json += F(",\"bytes\":");
    json += String(res.bytes);
    json += F(",\"ms\":");
    json += String(res.ms);
    json += F(",\"kBps\":");
    // 1 字节/毫秒就是 1000 B/s，也就是 1 kB/s：所以 bytes/ms 本身就是这个单位，
    // 只差一位小数。整数余数拿来当小数位，省掉浮点与 printf("%f")。
    const uint32_t ms = res.ms == 0 ? 1 : res.ms;
    const uint32_t per_ms_x10 = (res.bytes * 10u) / ms;
    json += String(per_ms_x10 / 10u);
    json += F(".");
    json += String(per_ms_x10 % 10u);
    if (!ok) {
      json += F(",\"message\":\"");
      json += jsonString(why);
      json += '"';
      out.code = 502;
      out.reason = "Bad Gateway";
    }
    json += '}';
    out.body = json;
    return;
  }

  // GET /api/c5/fetch?url=http://192.168.1.1/&egress=c5
  //
  // 这一条不是为了"抓网页"，是为了让"经 C5 出去的包真的到了对端"这件事有证据：
  // 对端的日志里看到的源地址必须是 C5 的租约，而不是 S3 自己的。
  if (path == "/api/c5/fetch") {
    if (method != "GET") {
      out.code = 405;
    out.reason = "Method Not Allowed";
      out.body = String(F("{\"ok\":false,\"message\":\"用 GET，参数 url=http://IPv4[:端口]/路径 与可选的 egress=c5|default|auto\"}"));
      return;
    }
    const String url = formValue(query, "url");
    if (url.isEmpty()) {
      out.code = 400;
        out.reason = "Bad Request";
      out.body = String(F("{\"ok\":false,\"message\":\"要带 url（http://IPv4[:端口]/路径）\"}"));
      return;
    }
    String pick = formValue(query, "egress");
    pick.trim();
    pick.toLowerCase();
    UpstreamRouter::Egress want = UpstreamRouter::Egress::C5;
    if (pick == "default") {
      want = UpstreamRouter::Egress::Default;
    } else if (pick == "auto") {
      // 规则表按主机名匹配，所以先把 URL 里的主机摘出来：整串传给 choose()
      // 时后缀永远对不上（"http://192.168.1.50:8099/x" 结尾不是规则）。
      // url_host() lives in protocol/url_core.c so a host test can pin it.
      char host[64] = {0};
      url_host(url.c_str(), host, sizeof(host));
      want = UpstreamRouter::instance().choose(host, 80);
    } else if (!pick.isEmpty() && pick != "c5") {
      out.code = 400;
        out.reason = "Bad Request";
      out.body = String(F("{\"ok\":false,\"message\":\"egress 只能是 c5、default 或 auto\"}"));
      return;
    }
    UpstreamRouter::FetchResult res{};
    char why[128] = {0};
    const bool ok = UpstreamRouter::instance().fetch(url.c_str(), want, &res, why, sizeof(why));
    String json = String(F("{\"ok\":")) + (ok ? "true" : "false");
    json += F(",\"egress\":\"");
    json += res.egress;
    json += F("\",\"fell_back\":");
    json += res.fell_back ? "true" : "false";
    json += F(",\"source\":\"");
    json += res.source;
    json += F("\",\"code\":");
    json += String(res.status);
    json += F(",\"bytes\":");
    json += String(res.bytes);
    json += F(",\"ms\":");
    json += String(res.ms);
    if (res.first_line[0] != '\0') {
      json += F(",\"first_line\":\"");
      json += jsonString(res.first_line);
      json += '"';
    }
    if (!ok) {
      json += F(",\"message\":\"");
      json += jsonString(why);
      json += '"';
      out.code = 502;
      out.reason = "Bad Gateway";
    }
    json += '}';
    out.body = json;
    return;
  }

  // ---------------------- 应用管理（6.4） ----------------------
  //
  // 三条路由，三种身份：统计与错误只有管理员能看（看的是别人的应用），而
  // `POST /api/apps/error` 认的是应用自己的令牌——沙箱里的页面根本没登录，
  // 它唯一能证明的就是“我是这个应用”，而这正是记录一条运行错误所需要的全部。
  if (path == "/api/apps" || path == "/api/apps/errors" || path == "/api/apps/error") {
    out.contentType = "application/json; charset=utf-8";

    if (path == "/api/apps/error") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        out.body = F("{\"ok\":false,\"message\":\"只接受 POST\"}");
        return;
      }
      const String app = pickValue(body, "app", "name");
      const String token = pickValue(body, "token", "t");
      const int index = WorkspaceStore::findProject(app);
      if (index < 0) {
        out.code = 404;
        out.reason = "Not Found";
        out.body = F("{\"ok\":false,\"message\":\"没有这个应用\"}");
        return;
      }
      if (token.length() != APPDATA_TOKEN_LEN || token != WorkspaceStore::appToken(index)) {
        out.code = 403;
        out.reason = "Forbidden";
        out.body = F("{\"ok\":false,\"message\":\"应用的令牌不对\"}");
        return;
      }
      const String text = pickValue(body, "text", "message");
      const String kind = pickValue(body, "kind", "k");
      AppManager::noteError(app.c_str(), apmgr_kind_from(kind.c_str(), kind.length()),
                            text.c_str(), static_cast<size_t>(text.length()));
      out.body = F("{\"ok\":true}");
      return;
    }

    if (UserService::currentUser() < 0) {
      out.code = 401;
      out.reason = "Unauthorized";
      out.body = F("{\"ok\":false,\"need_login\":true}");
      return;
    }
    const int who = UserService::currentUser();
    if (UserService::role(who) != AUTH_ROLE_ADMIN) {
      out.code = 403;
      out.reason = "Forbidden";
      out.body = F("{\"ok\":false,\"forbidden\":true,\"message\":\"这个操作需要管理员\"}");
      return;
    }
    if (path == "/api/apps/errors") {
      const String app = formValue(query, "app").length() > 0 ? formValue(query, "app")
                                                                : pickValue(body, "app", "name");
      out.body = AppManager::errorsJson(app.c_str());
      return;
    }
    // 删掉一条应用记录（项目还在也删）。自检脚本用完就把工作区项目删了，但“有过
    // 错误”的记录会故意留着，于是表里一直挂着一条打不开的应用、还占着
    // APMGR_MAX_APPS 的一个槽。这是唯一一条不动 flash 的清理路径。
    if (put_or_delete) {
      const String name = formValue(query, "name").length() > 0
                              ? formValue(query, "name")
                              : pickValue(body, "name", "app");
      const bool stale = formValue(query, "stale") == "1" || jsonNumber(body, "stale", 0) != 0;
      if (name.length() > 0) {
        if (!AppManager::forget(name.c_str())) {
          out.code = 404;
          out.reason = "Not Found";
          out.body = F("{\"ok\":false,\"dropped\":0,\"message\":\"没有这条记录\"}");
          return;
        }
        out.body = F("{\"ok\":true,\"dropped\":1}");
        return;
      }
      if (stale) {
        out.body = String("{\"ok\":true,\"dropped\":") + String(AppManager::forgetStale()) + "}";
        return;
      }
      out.code = 400;
      out.reason = "Bad Request";
      out.body = F("{\"ok\":false,\"message\":\"用法：DELETE /api/apps?name=<应用>、DELETE /api/apps?stale=1\"}");
      return;
    }
    if (!method.equalsIgnoreCase("GET")) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      out.body = F("{\"ok\":false,\"message\":\"用法：GET /api/apps、GET /api/apps/errors?app=、POST /api/apps/error、DELETE /api/apps?name=|?stale=1\"}");
      return;
    }
    out.body = AppManager::appsJson();
    return;
  }

if (path == "/api/audit") {
    setJson(out, UserService::auditJson());
    return;
  }

  // 运行模式：BOOT 键按一次做的是同一件事，这里只是给它一个不用摸硬件的入口。
  // 两条路都通向"存盘 + 重启" —— 换 AP 网段要重新 softAPConfig，DNS 要换应答
  // 策略，半途状态（AP 在新网段、DHCP 还在老网段）不值得维护。
  if (path == "/api/mode") {
    out.contentType = "application/json";
    if (!post && !put_or_delete) {
      out.body = String(F("{\"ok\":true,\"mode\":\"")) + AppMode::name() +
                 F("\",\"cn\":\"") + jsonString(String(AppMode::cn())) +
                 F("\",\"apIpC\":") + String(static_cast<unsigned>(app_mode_ap_octet(AppMode::mode()))) +
                 F(",\"origin\":\"") + jsonString(AppMode::origin()) + F("\"}");
      return;
    }
    if (jsonFlag(body, "wipe", false) || formValue(query, "wipe") == "1") {
      AppMode::wipeSoon("POST /api/mode wipe");
      out.body = F("{\"ok\":true,\"wipe\":true,\"message\":\"一秒后清空 NVS 与 LittleFS 并重启\"}");
      return;
    }
    String want = jsonField(body, "mode");
    if (want.length() == 0) want = formValue(query, "mode");
    app_mode_t parsed = AppMode::mode();
    if (!app_mode_parse(want.c_str(), want.length(), &parsed)) {
      out.code = 400;
      out.reason = "Bad Request";
      out.body = F("{\"ok\":false,\"message\":\"mode 只能是 hijack 或 lan\"}");
      return;
    }
    const bool same = parsed == AppMode::mode();
    AppMode::set(parsed);
    String reply = String(F("{\"ok\":true,\"mode\":\"")) + app_mode_text(parsed) + F("\",\"restart\":");
    if (same) {
      reply += F("false,\"message\":\"已经是这个模式了\"}");
    } else {
      AppMode::restartSoon("mode changed over HTTP");
      reply += F("true,\"message\":\"一秒后按新模式重启\"}");
    }
    out.body = reply;
    return;
  }

  if (path == "/api/status") {
    setJson(out, statusJson(net, log, apIp, apSsid));
    return;
  }
  if (path == "/api/monitor") {
    setJson(out, monitorJson(query));
    return;
  }
  if (path == "/api/scan") {
    if (net == nullptr) {
      setJson(out, F("[]"));
      return;
    }
    setJson(out, net->scanJson());
    return;
  }
  if (path == "/api/wifi") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    if (C5_UPLINK_ONLY && net != nullptr && net->apOnly()) {
      out.code = 409;
      out.reason = "Conflict";
      setJson(out, F("{\"ok\":false,\"message\":\"当前固件由 C5 连接上游，请使用设备配置页的 C5 上游 Wi-Fi\"}"));
      return;
    }
    const String ssid = formValue(body, "ssid");
    const String pass = formValue(body, "pass");
    if (net == nullptr || !net->saveSta(ssid, pass)) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, F("{\"ok\":false,\"message\":\"SSID 不能为空，且不超过 32 字节\"}"));
      return;
    }
    Serial.printf("[cfg] wifi saved ssid=\"%s\" pass=%s\n", ssid.c_str(),
                  pass.length() > 0 ? "(set)" : "(open)");
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/wifi/forget") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    if (net != nullptr) net->forgetSta();
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/ap") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    if (net == nullptr) {
      out.code = 503;
      out.reason = "Service Unavailable";
      setJson(out, F("{\"ok\":false,\"message\":\"网络还没起来\"}"));
      return;
    }
    if (formValue(body, "reset") == "1") {
      net->resetAp();
      Serial.printf("[cfg] ap reset to factory name \"%s\"\n", net->apSsid().c_str());
      setJson(out, F("{\"ok\":true}"));
      return;
    }
    // 热点开关：off=1 关热点（之后只能走上行地址进来），hidden=1 让信标里
    // 不带 SSID（手机要用「添加隐藏网络」手输名字）。和改名共用这个端点，
    // 页面一次只发其中一个字段。
    const String apOff = formValue(body, "off");
    const String apHiddenField = formValue(body, "hidden");
    if (apOff.length() > 0 || apHiddenField.length() > 0) {
      if (apOff.length() > 0) {
        const bool want = apOff == "1" || apOff == "true" || apOff == "on";
        if (!net->setApOff(want)) {
          out.code = 409;
          out.reason = "Conflict";
          const String entry = net->accessAddress();
          String msg = F("{\"ok\":false,\"message\":\"关不了热点：");
          msg += entry.length() > 0 ? (String("上行入口 http://") + entry + F("/ 刚试了连不通（"))
                                    : String(F("上行还没有地址（"));
          msg += F("C5 没连上或转发没在听）。先确认这个地址能打开本页，再关热点。\"}");
          setJson(out, msg);
          return;
        }
        Serial.printf("[cfg] ap %s\n", want ? "off" : "on");
      }
      if (apHiddenField.length() > 0) {
        const bool want = apHiddenField == "1" || apHiddenField == "true" ||
                          apHiddenField == "on";
        if (!net->setApHidden(want)) {
          out.code = 502;
          out.reason = "Bad Gateway";
          setJson(out, F("{\"ok\":false,\"message\":\"射频没有接受隐藏设置\"}"));
          return;
        }
        Serial.printf("[cfg] ap ssid %s\n", want ? "hidden" : "visible");
      }
      setJson(out, F("{\"ok\":true}"));
      return;
    }
    const String name = formValue(body, "ssid");
    const String secret = formValue(body, "pass");
    if (!net->saveAp(name, secret)) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, F("{\"ok\":false,\"message\":\"名称 1-32 字符；密码留空或 8 位以上\"}"));
      return;
    }
    Serial.printf("[cfg] ap renamed to \"%s\" pass=%s\n", net->apSsid().c_str(),
                  secret.length() > 0 ? "(set)" : "(open)");
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/ai/base") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    const String providerId = bodyValue(body, "provider");
    const String url = bodyValue(body, "url");
    String err;
    if (!AiProvider::setBaseUrl(providerId, url, &err)) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, String("{\"ok\":false,\"message\":") + jsonQuote(err) + '}');
      return;
    }
    Serial.printf("[cfg] base url %s: %s\n", AiProvider::find(providerId).id,
                  url.length() > 0 ? url.c_str() : "(default)");
    setJson(out, String("{\"ok\":true,\"base\":") +
                    jsonQuote(AiProvider::baseUrl(AiProvider::find(providerId))) + '}');
    return;
  }
  if (path == "/api/ai/ping") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    setJson(out, pingProviderJson(bodyValue(body, "provider")));
    return;
  }
  if (path == "/api/aikey") {
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    const String key = formValue(body, "key");
    if (key.length() > 200) {
      out.code = 400;
      out.reason = "Bad Request";
      setJson(out, F("{\"ok\":false,\"message\":\"key 太长（上限 200 字节）\"}"));
      return;
    }
    AiKey::save(key);
    Serial.printf("[cfg] api key %s\n", key.length() > 0 ? "saved" : "cleared");
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/log") {
    setJson(out, log != nullptr ? PortalPages::logJson(*log) : String("[]"));
    return;
  }
  if (path == "/api/clear") {
    if (log != nullptr) log->clear();
    setJson(out, F("{\"ok\":true}"));
    return;
  }
  if (path == "/api/wipe") {
    // 板子上「存着的东西」一次清掉：PSRAM 里的网页、聊天记录、AI 看过的那张图、
    // agent 那轮会话、抓包 ring。默认只清这些（断电就没了的那一类），
    // 想连 NVS 一起清（WiFi 密码、AI key）就再加 &nvs=1 —— 那会让板子掉线，
    // 所以不放进默认值。
    if (!post) {
      out.code = 405;
      out.reason = "Method Not Allowed";
      setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
      return;
    }
    const bool rawNvs = query.indexOf("nvs=1") >= 0;
    const size_t pages = PageStore::clear();
    const size_t chat = gChat.count();
    gChat.clear();
    const size_t imageBytes = ImageStore::bytes();
    ImageStore::clear();
    AgentSession::clear(formValue(query, "s"));
    if (log != nullptr) log->clear();
    // NVS 里的三处：WiFi 凭据（netcfg）、AI key（aikey）、触摸校准（touchcal）。
    // 前两个是现役的；touchcal 是 TFT 时代留下的命名空间，Phase 1 移除 TFT 之后
    // 没有任何代码再写它——升级过来的板子可能还存着旧校准，一并清掉。
    // 清完重启一次，让 NetManager 用编译期默认值重新开始。
    bool wifi = false;
    bool aiKey = false;
    bool touchcal = false;
    if (rawNvs) {
      Preferences prefsNet;
      if (prefsNet.begin("netcfg", false)) {
        prefsNet.clear();
        prefsNet.end();
        wifi = true;
      }
      Preferences prefsAi;
      if (prefsAi.begin("aikey", false)) {
        prefsAi.clear();
        prefsAi.end();
        aiKey = true;
      }
      Preferences prefsTouch;
      if (prefsTouch.begin("touchcal", false)) {
        prefsTouch.clear();
        prefsTouch.end();
        touchcal = true;
      }
    }
    Serial.printf("[wipe] pages=%u chat=%u image=%u nvs=%d\n",
                  static_cast<unsigned>(pages), static_cast<unsigned>(chat),
                  static_cast<unsigned>(imageBytes), rawNvs ? 1 : 0);
    String json = F("{\"ok\":true,\"pages\":");
    json += String(static_cast<unsigned>(pages));
    json += F(",\"chat\":");
    json += String(static_cast<unsigned>(chat));
    json += F(",\"image_bytes\":");
    json += String(static_cast<unsigned>(imageBytes));
    json += F(",\"agent\":true,\"log\":true,\"nvs\":");
    json += rawNvs ? F("true") : F("false");
    json += F(",\"nvs_parts\":{\"wifi\":");
    json += wifi ? F("true") : F("false");
    json += F(",\"ai_key\":");
    json += aiKey ? F("true") : F("false");
    json += F(",\"touch\":");
    json += touchcal ? F("true") : F("false");
    json += '}';
    json += F(",\"heap\":");
    json += String(static_cast<unsigned>(ESP.getFreeHeap()));
    json += '}';
    setJson(out, json);
    if (rawNvs) Ota::scheduleReboot(900);
    return;
  }
  if (path.startsWith("/api/chat")) {
    // GET /api/chat/<lastId> returns everything newer than that id;
    // POST /api/chat appends {name,text}. Path-style keeps the query string out
    // of the parser (HttpPortal strips it).
    if (path == "/api/chat/clear") {
      if (!post) {
        out.code = 405;
        out.reason = "Method Not Allowed";
        setJson(out, F("{\"ok\":false,\"message\":\"POST only\"}"));
        return;
      }
      gChat.clear();
      setJson(out, F("{\"ok\":true}"));
      return;
    }
    if (path.startsWith("/api/chat/")) {
      const uint32_t since = static_cast<uint32_t>(path.substring(10).toInt());
      setJson(out, gChat.json(since));
      return;
    }
    if (path == "/api/chat") {
      if (!post) {
        setJson(out, gChat.json(0));
        return;
      }
      const String name = formValue(body, "name");
      const String text = formValue(body, "text");
      const uint32_t id = gChat.add(name, text);
      if (id == 0) {
        out.code = 400;
        out.reason = "Bad Request";
        setJson(out, F("{\"ok\":false,\"message\":\"消息不能为空，且不超过 240 字节\"}"));
        return;
      }
      String json = F("{\"ok\":true,\"id\":");
      json += String(static_cast<unsigned long>(id));
      json += '}';
      setJson(out, json);
      return;
    }
  }
  if (path.startsWith("/api/")) {
    out.code = 404;
    out.reason = "Not Found";
    setJson(out, F("{\"error\":\"not found\"}"));
    return;
  }

  if (path == "/chat" || path == "/chat/" || path == "/chat.html") {
    out.body = ChatPage::html(apIp, apSsid, WiFi.softAPgetStationNum());
    return;
  }
  if (path == "/monitor" || path == "/monitor/") {
    out.body = MonitorPage::html(apIp, apSsid, WiFi.softAPgetStationNum());
    return;
  }
  if (path == "/ai" || path == "/ai/") {
    out.body = AiPage::html(apIp, apSsid);
    return;
  }

  // The hijacked host is the setup UI now: www.iflytek.com lands on the config
  // page instead of a marketing mock.
  if (PortalPages::isIflytekHost(host) || path == "/setup" || path == "/config") {
    const String apName = (net != nullptr && net->apSsid().length() > 0) ? net->apSsid() : apSsid;
    const String apFactory = (net != nullptr) ? net->factoryApSsid() : apName;
    out.body = ConfigPage::html(apIp, apName, apFactory);
    // The setup page is a static shell: the numbers on it come from /api/status,
    // which stays no-store. 30 days here means a phone that joins the hotspot
    // twice does not pay for the page again.
    return;
  }
  if (path == "/" || path.equalsIgnoreCase("/index.html")) {
    const int user = UserService::currentUser();
    out.body = DesktopPage::html(user >= 0 && UserService::role(user) == AUTH_ROLE_ADMIN);
    return;
  }
  if (path == "/dashboard") {
    if (log != nullptr) {
      out.body = PortalPages::dashboard(*log, apIp, apSsid);
    } else {
      out.body = F("<h1>capture log unavailable</h1>");
    }
    // No caching: the dashboard is rendered from the capture ring on every hit.
    return;
  }

  out.body = PortalPages::capture(host, path, agent);
}

void resolve(const String& method, const String& path, const String& query, const String& host,
             const String& agent, const String& body, NetManager* net, CaptureLog* log,
             const String& apIp, const String& apSsid, bool secure, Response& out) {
  resolveInner(method, path, query, host, agent, body, net, log, apIp, apSsid, secure, out);
  if (out.rawLen != 0) return;  // 二进制由生产者拥有，改不了也不该改
  const String wanted = AppMode::origin();
  const String literal = String(SITE_ORIGIN);
  if (wanted == literal) return;
  if (out.body.indexOf(literal) >= 0) out.body.replace(literal, wanted);
  if (out.extraHeader.indexOf(literal) >= 0) out.extraHeader.replace(literal, wanted);
}

}  // namespace PortalRoutes
