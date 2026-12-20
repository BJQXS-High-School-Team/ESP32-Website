#include "EventBus.h"
#include "ap_router.h"
#include "device_routes.h"
#include "link_service.h"
#include "C5Link.h"
#include "PortalPages.h"
#include "lwip/sockets.h"
#include "C5Netif.h"
#include "esp_wifi.h"
#include "esp_log.h"
std::mutex linkMutex;
static std::mutex snapshotMutex;
static UplinkSnapshot uplink;
UplinkSnapshot uplinkSnapshot(){ std::lock_guard lock(snapshotMutex); return uplink; }
static String snapshot=R"({"state":"starting"})",wifi="{}";
String linkStatus(){ std::lock_guard lock(snapshotMutex); return snapshot; }
String wifiStatus(){ std::lock_guard lock(snapshotMutex); return wifi; }
int stationCount(){wifi_sta_list_t clients{};esp_wifi_ap_get_sta_list(&clients);return clients.num;}
static void pump(void*){
    auto& link=C5Link::instance();
    auto& net=c5netifInstance();
    {
        std::lock_guard lock(linkMutex);
        link.begin(deviceLog());
        ESP_ERROR_CHECK(net.begin(&link,deviceLog())?ESP_OK:ESP_FAIL);
        link.onIpPacket(&C5Netif::onFragment);
    }
    uint32_t last=0,traffic=0,lastTrafficUs=0,lastSnapshot=0,lastIP=0;
    bool lastReady=false;
    uint8_t lastPhase=0;
    for(;;){
        bool immediate=false;
        {
            std::lock_guard lock(linkMutex);
            link.poll();
            net.poll();
            immediate=link.ready() && (link.receivePending() || net.txPending());
            C5Netif::Stats stats{};
            net.stats(&stats);
            uint32_t frames=stats.tx_frames+stats.rx_frames;
            if(frames!=last){traffic=millis();lastTrafficUs=micros();last=frames;}
            // A reply/next TCP segment often arrives just after the empty RX
            // poll and TX drain. Do not insert a mandatory 1 ms gap there.
            // Bound the quiet-tail polling to 500 us; waitForTraffic still
            // gives idle/watchdogs a tick every 20 ms during sustained load.
            immediate = immediate || (link.ready() && uint32_t(micros()-lastTrafficUs)<500);
            if(millis()-lastSnapshot>=500){
                lastSnapshot=millis();
                proto_link_stats_t stat{};link.localStats(&stat);
                char buf[2048];
                const auto io=link.ioStats();
                uint32_t heap=0;link.remoteHeap(&heap);
                proto_ipinfo_t ip{};proto_sta_state_t sta{};
                // C5 is the NAPT data plane by design. STA DHCP events hand the
                // default route back to C5, so a transient netif_default switch
                // must not tear down AP internet forwarding.
                bool connected=net.started() && link.ready() && link.ipInfo(&ip) && ip.ip;
                updateApRouter(connected ? ip.ip : 0, ip.dns_primary, ip.dns_secondary);
                link.staState(&sta);
                char text[16]{};inet_ntop(AF_INET,&ip.ip,text,sizeof text);
                String name((const char*)sta.ssid,std::min<size_t>(sta.ssid_len,sizeof sta.ssid));
                char upstream[448];
                snprintf(upstream,sizeof upstream,R"({"uplink":"c5","connected":%s,"phase":%u,"ip":"%s","rssi":%d,"channel":%u,"band":"%s","ssid":"%s"})",
                    connected?"true":"false",sta.state,text,sta.rssi,sta.channel,sta.channel>14?"5":"2.4",PortalPages::jsonEscape(name).c_str());
                snprintf(buf,sizeof buf,R"({"state":"%s","ready":%s,"khz":%d,"width":%d,"tx":%lu,"rx":%lu,"tx_drop":%lu,"rx_drop":%lu,"errors":%lu,"resets":%lu,"stack_free":%u,"started":%s,"degraded":%s,"peer_version":%u,"version_ok":%s,"rtt_us":%u,"free_heap":%lu,"tx_bytes":%lu,"rx_bytes":%lu,"tx_frames":%lu,"rx_frames":%lu,"tx_dropped":%lu,"tx_ring_full":%lu,"tx_send_fail":%lu,"rx_dropped":%lu,"downlink_dropped":%lu,"ap_internet":%s,"batch_enabled":%s,"batch_limit":%u,"peer_rx_buffer":%u,"tx_batches":%lu,"tx_deferred":%lu,"tx_queue_depth":%lu,"tx_queue_peak":%lu,"peer_stream":%s,"io":{"rx_calls":%lu,"rx_empty":%lu,"rx_bytes":%llu,"rx_us":%llu,"tx_calls":%lu,"tx_busy":%lu,"tx_bytes":%llu,"tx_us":%llu},"wifi":%s})",
                    link.stateName(),link.ready()?"true":"false",link.sdioKhz(),link.sdioWidth(),
                    (unsigned long)stats.tx_frames,(unsigned long)stats.rx_frames,(unsigned long)stats.tx_dropped,(unsigned long)stats.rx_dropped,
                    (unsigned long)stat.link_errors,(unsigned long)link.resets(),(unsigned)uxTaskGetStackHighWaterMark(nullptr),
                    link.started()?"true":"false",link.degraded()?"true":"false",link.peerVersion(),link.versionOk()?"true":"false",link.rttUs(),
                    (unsigned long)heap,(unsigned long)stats.tx_bytes,(unsigned long)stats.rx_bytes,(unsigned long)stats.tx_frames,(unsigned long)stats.rx_frames,
                    (unsigned long)stats.tx_dropped,(unsigned long)stats.tx_ring_full,(unsigned long)stats.tx_send_fail,(unsigned long)stats.rx_dropped,(unsigned long)link.downlinkDropped(),apRouterEnabled()?"true":"false",link.batchEnabled()?"true":"false",
                    (unsigned)link.batchLimit(),link.peerRxBuffer(),(unsigned long)stats.tx_batches,
                    (unsigned long)stats.tx_deferred,(unsigned long)stats.tx_queue_depth,(unsigned long)stats.tx_queue_peak,link.peerStream()?"true":"false",
                    (unsigned long)io.rx_calls,(unsigned long)io.rx_empty,(unsigned long long)io.rx_bytes,(unsigned long long)io.rx_us,
                    (unsigned long)io.tx_calls,(unsigned long)io.tx_busy,(unsigned long long)io.tx_bytes,(unsigned long long)io.tx_us,upstream);
                {
                    std::lock_guard guard(snapshotMutex);
                    snapshot=buf;wifi=upstream;
                    uplink={connected,link.ready(),ip.ip,ip.dns_primary,ip.dns_secondary,name,sta.channel,sta.rssi,(unsigned)heap,ip.netmask};
                }
                if(lastIP!=ip.ip || lastReady!=link.ready() || lastPhase!=sta.state){
                    if(connected)ESP_LOGI("link","C5 LAN portal: http://%s/",text);
                    lastIP=ip.ip;lastReady=link.ready();lastPhase=sta.state;
                    EventBus::publish(EVENT_TOPIC_LINK,"{}",2);
                }
            }
        }
        net.waitForTraffic(immediate ? 0 : (millis()-traffic<120 ? 1 : 5));
    }
}
void startLink(){
    if(xTaskCreatePinnedToCore(pump,"sdio",9216,nullptr,6,nullptr,0)!=pdPASS)ESP_LOGE("link","task allocation failed");
}
