#pragma once

#include "NativeText.h"

struct esp_netif_obj;
typedef struct esp_netif_obj esp_netif_t;

// Optional second egress: the S3's own Wi-Fi station, alongside the C5 SDIO
// uplink. The C5 remains the default route of the system; station sockets are
// pinned to this interface's source address by RoutePolicy::bindSocket().
void staEgressSetNetif(esp_netif_t* netif);
void staEgressStart();
void staEgressTick();
bool staEgressReady(uint32_t* ipBe = nullptr);
// Copy the live lwIP interface name (as used by SO_BINDTODEVICE) into `name`.
bool staEgressDeviceName(char* name, size_t cap);
// Pin a socket to the station netif. Binding only the source address is not
// enough when the C5 owns the system default route; SO_BINDTODEVICE makes the
// selected egress unambiguous for both plain and TLS sockets.
bool staEgressBindSocket(int fd);
bool staEgressConfigure(const String& ssid, const String& password, String* why);
bool staEgressForget();
String staEgressJson();
