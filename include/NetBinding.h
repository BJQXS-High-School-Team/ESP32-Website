// Pins the default netif to the AP for the duration of a listen-socket creation.
//
// ESP-IDF's lwIP associates a socket with the *default netif* when the socket is
// created (bind(INADDR_ANY) does not mean "every interface" there). The C5 netif
// makes itself the default as soon as it registers (C5Netif.cpp:231), which is
// before any portal starts listening -- so on the PCB the :80/:443/:53 listeners
// were created on the C5 interface. Symptom: DHCP works (that server lives on the
// AP netif directly) but 192.168.4.1 accepts nothing, and the browser spins until
// it times out. C5Netif::refreshRoute() puts the default back on its next poll.
#pragma once

// True when the default netif was moved (i.e. it was not the AP). False on
// non-ESP targets and when the AP already owned the default.
bool netPinDefaultToAp();
