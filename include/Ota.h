#pragma once

#include <Arduino.h>

// Over-the-air updates.
//
// The board is usually only reachable through the hotspot, so there is no
// ArduinoOTA/Bonjour path here: the browser uploads a .bin to POST /api/ota, or
// the relay host hands one out at /api/fw/latest and the board pulls it itself
// (that is what the ota_pull agent tool does).
//
// The partition table has to offer two app slots for any of this to work, see
// partitions_ota.csv: app0 and app1 at 4 MiB each. Flashing a slot that is not
// running is safe, so a half-finished upload only costs the next ESP.restart().
namespace Ota {

// Which slot we booted from, how big it is, what version is stamped in it.
String statusJson();
const char* runningPartition();
const char* buildVersion();

// Upload path: the caller has already parsed Content-Length.
bool begin(size_t total);
bool writeChunk(const uint8_t* data, size_t len);
bool finish(String& err);
void abort();

// Pull path: fetch a firmware image over HTTP(S) and flash it. Returns false and
// fills err when the download, the length or the optional sha256 disagree.
bool pullUrl(const String& url, const String& expectSha, String& err, size_t& written);

// A restart has to happen after the HTTP answer is flushed, so the request that
// started it still gets its JSON. loop() polls this.
void scheduleReboot(uint32_t delayMs);
bool rebootDue();

}  // namespace Ota
