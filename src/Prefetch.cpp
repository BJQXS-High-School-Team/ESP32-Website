#include "Prefetch.h"

#include <WiFi.h>

#include "Config.h"

namespace {

struct Slot {
  String url;
  int mode = 0;
};

Slot gSlots[WEB_PROXY_PREFETCH_MAX];
size_t gHead = 0;  // next to run
size_t gTail = 0;  // next free
size_t gQueued = 0;
int gMode = 0;
bool gBusy = false;
// True while this task owns the uplink. A TLS handshake costs tens of KB of
// internal RAM, so the portal has to wait for the worker instead of starting a
// second one: two at once is what used to reboot the board.
volatile bool gFetching = false;
volatile bool gStarted = false;
void (*gFetch)(const String& url, int mode) = nullptr;

const char* const kTaskName = "prefetch";

void worker(void*) {
  for (;;) {
    if (gQueued == 0 || gFetch == nullptr) {
      vTaskDelay(pdMS_TO_TICKS(120));
      continue;
    }
    // The portal owns the uplink while a page is in flight, and a prefetch that
    // starts anyway would just make the page slower.
    if (gBusy || WiFi.status() != WL_CONNECTED ||
        ESP.getFreeHeap() < WEB_PROXY_MIN_FREE_HEAP) {
      vTaskDelay(pdMS_TO_TICKS(WEB_PROXY_PREFETCH_PAUSE_MS));
      continue;
    }
    const String url = gSlots[gHead].url;
    const int mode = gSlots[gHead].mode;
    gSlots[gHead].url = "";
    gHead = (gHead + 1) % WEB_PROXY_PREFETCH_MAX;
    gQueued--;
    gFetching = true;
    gFetch(url, mode);
    gFetching = false;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

}  // namespace

void Prefetch::begin(void (*fetch)(const String& url, int mode)) {
  gFetch = fetch;
  if (gStarted) return;
  // 8 KB is enough for the URL parsing and the header strings; the body lives in
  // PSRAM. Core 0 keeps it off the portal's core so a prefetch does not delay a
  // click that arrives at the same moment.
  if (xTaskCreatePinnedToCore(worker, kTaskName, 8192, nullptr, 1, nullptr, 0) == pdPASS) {
    gStarted = true;
  }
}

void Prefetch::submit(const String* urls, size_t count, int mode) {
  clear();
  gMode = mode;
  for (size_t i = 0; i < count && i < WEB_PROXY_PREFETCH_MAX; ++i) {
    const String& url = urls[i];
    if (url.isEmpty()) continue;
    gSlots[gTail].url = url;
    gSlots[gTail].mode = mode;
    gTail = (gTail + 1) % WEB_PROXY_PREFETCH_MAX;
    gQueued++;
  }
}

void Prefetch::setBusy(bool busy) { gBusy = busy; }

bool Prefetch::busy() { return gBusy; }

void Prefetch::clear() {
  for (size_t i = 0; i < WEB_PROXY_PREFETCH_MAX; ++i) gSlots[i].url = "";
  gHead = 0;
  gTail = 0;
  gQueued = 0;
  (void)gMode;
}

size_t Prefetch::pending() { return gQueued; }

bool Prefetch::fetching() { return gFetching; }
