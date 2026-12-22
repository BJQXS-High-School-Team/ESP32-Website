#include "capture_service.h"
#include <new>
#include "CaptureLog.h"
#include "CaptureDns.h"
#include "TlsSniffer.h"
#include "TlsPortal.h"
#include "RelayGateway.h"
#include "WebProxy.h"
#include "RoutePolicy.h"
#include "DomainPolicy.h"
#include "device_routes.h"
#include "native_io.h"
#include "ap_router.h"
#include "Config.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
// Construct after PSRAM has been mapped. DnsServer has non-zero socket
// initializers (-1) which cannot be stored in a NOLOAD BSS section.
DnsServer* gDns=nullptr;
TlsPortal gTlsPortal;
EXT_RAM_BSS_ATTR TlsSniffer gSniffer;
bool gStarted = false;

void dnsTask(void*) {
    for (;;) {
        gDns->poll();
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}

void tlsTask(void*) {
    for (;;) {
        gSniffer.poll();
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}
}  // namespace

bool startCaptureServices(const String& ssid, bool allowTlsPortal) {
    if (gStarted) return true;
    RoutePolicy::begin();
    DomainPolicy::begin();
    WebProxy::begin();
    CaptureLog* log = deviceLog();
    if (!log) {
        ESP_LOGE("capture", "capture log unavailable");
        setApDnsIntercept(false);
        return false;
    }
    RelayGateway::begin(log);
    void* storage=heap_caps_malloc(sizeof(DnsServer),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if (storage) gDns=new(storage) DnsServer();
    if (!gDns || !gDns->begin(log)) {
        ESP_LOGE("capture", "DNS listener on UDP/%u failed", DNS_PORT);
        setApDnsIntercept(false);
        return false;
    }
    bool portalReady = false;
    if (allowTlsPortal) {
        if (gTlsPortal.begin(log, &deviceNet, ssid)) portalReady = true;
        else
            ESP_LOGE("capture", "embedded TLS portal credentials failed");
    }
    gSniffer.begin(log, nullptr, portalReady ? &gTlsPortal : nullptr, portalReady);
    // Poll the resolver and TLS listeners independently: a slow handshake must
    // not black-hole DNS for every AP client.
    // Keep the stack budgets the capture stack used in the earlier firmware:
    // the mbedTLS server handshake in this task is the deep path.
    if (xTaskCreatePinnedToCoreWithCaps(dnsTask, "dns_capture", 6144, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE("capture", "DNS task allocation failed");
        setApDnsIntercept(false);
        return false;
    }
    if (xTaskCreatePinnedToCore(tlsTask, "tls_capture", 20480, nullptr, 2, nullptr, 0) != pdPASS) {
        ESP_LOGE("capture", "TLS task allocation failed");
        setApDnsIntercept(false);
        return false;
    }
    gStarted = true;
    return true;
}
