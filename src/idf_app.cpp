// Entry point for the `esp32-s3-napt` env only.
//
// With `framework = arduino, espidf` PlatformIO links ESP-IDF's FreeRTOS port,
// which asks for app_main(); the Arduino component's own main.cpp is not part of
// that image, so setup()/loop() are never started unless we start them here.
// The classic Arduino env compiles this file to nothing (IFLYTEK_IDF_APP is only
// defined by the napt env), so there is no duplicate app_main there.

#if defined(IFLYTEK_IDF_APP) && IFLYTEK_IDF_APP

#include <Arduino.h>

void setup();
void loop();

extern "C" void app_main() {
  initArduino();          // Arduino core + NVS + the hardware timers
  setup();                // net, DNS, portals, TFT, touch
  for (;;) {
    loop();               // touch handling and the UI tick
  }
}

#endif  // IFLYTEK_IDF_APP
