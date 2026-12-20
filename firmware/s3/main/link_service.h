#pragma once
#include <mutex>
#include "NativeText.h"
extern std::mutex linkMutex;
void startLink();
String linkStatus();
int stationCount();

bool startSdioBench();
String sdioBenchStatus();
String wifiStatus();

struct UplinkSnapshot {
    bool connected=false,ready=false;
    uint32_t ip=0;
    // DNS endpoints learned from the C5 uplink's DHCP lease, network byte order.
    uint32_t dns_primary=0,dns_secondary=0;
    String ssid;
    int channel=0,rssi=0;
    unsigned heap=0;
    uint32_t netmask=0;
};
UplinkSnapshot uplinkSnapshot();
