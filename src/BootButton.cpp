#include "BootButton.h"

#include <Arduino.h>

#include "AppMode.h"
#include "Config.h"

namespace {

bool gDown = false;
bool gRawDown = false;
bool gLongFired = false;
uint32_t gLastEdgeMs = 0;
uint32_t gDownAtMs = 0;

// GPIO0 idles high (pull-up). LOW means the button is down.
bool rawDown() { return digitalRead(BOOT_BTN_PIN) == LOW; }

void switchModeAndRestart(const char* source) {
  const app_mode_t next = AppMode::toggle();
  Serial.printf("[boot] %s: switching to %s (%s) and restarting\n", source,
                app_mode_text(next), app_mode_cn(next));
  Serial.flush();
  delay(200);
  ESP.restart();
}

}  // namespace

namespace BootButton {

void begin() {
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  const bool startDown = rawDown();
  Serial.printf("[boot] GPIO%u: press %u ms+ to switch mode, hold %u ms to erase everything\n",
                static_cast<unsigned>(BOOT_BTN_PIN), static_cast<unsigned>(BOOT_SHORT_MS),
                static_cast<unsigned>(BOOT_LONG_MS));
  gRawDown = startDown;
  gDown = false;
  gLongFired = false;
  gLastEdgeMs = millis();
  gDownAtMs = gLastEdgeMs;
}

void poll() {
  const uint32_t now = millis();
  const bool down = rawDown();
  if (down != gRawDown) {
    gRawDown = down;
    gLastEdgeMs = now;
    return;  // still bouncing; wait for the line to settle
  }
  if (now - gLastEdgeMs < BOOT_DEBOUNCE_MS) return;

  if (down && !gDown) {
    gDown = true;
    gDownAtMs = now;
    gLongFired = false;
    return;
  }

  if (!down) {
    if (!gDown) return;
    const uint32_t held = now - gDownAtMs;
    gDown = false;
    // A long press already did its work while the button was still down; this
    // branch only ever sees the release of a short one.
    if (gLongFired) return;
    if (held >= BOOT_SHORT_MS) {
      switchModeAndRestart("short press");
    } else {
      Serial.printf("[boot] held %u ms, ignored (short press is %u ms)\n",
                    static_cast<unsigned>(held), static_cast<unsigned>(BOOT_SHORT_MS));
    }
    return;
  }

  // Still down: fire the long action the moment the threshold is crossed, so
  // holding the button does something visible instead of waiting for a release
  // that a user trying to wipe a device may never do.
  if (!gLongFired && now - gDownAtMs >= BOOT_LONG_MS) {
    gLongFired = true;
    AppMode::wipeAllAndRestart("boot button held");
  }
}

}  // namespace BootButton
