#pragma once

#include <Arduino.h>

// The OTA page: pick a .bin, watch the bar, and see which slot is running.
// Two ways in, matching the two supported paths:
//   * upload   - the browser posts the file to /api/ota (no server needed);
//   * pull     - the board asks the relay host for its latest image and flashes
//                it itself, which is what an "OTA agent" ends up doing.
namespace OtaPage {

String html();

}  // namespace OtaPage
