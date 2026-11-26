#pragma once

#include <Arduino.h>

#include "Config.h"

enum TouchGesture : uint8_t {
  TOUCH_NONE = 0,
  TOUCH_TAP,
  TOUCH_LONG_PRESS,
  TOUCH_SWIPE_UP,
  TOUCH_SWIPE_DOWN,
};

struct TouchEvent {
  TouchGesture gesture = TOUCH_NONE;
  uint16_t x = 0;
  uint16_t y = 0;
  uint16_t rawX = 0;
  uint16_t rawY = 0;
};

// FT6336U reader.
//
// The raw panel coordinates are portrait (240 wide, 320 tall) while the display
// runs landscape, so every tap has to be rotated. Two mapping modes exist:
//
//   1. a fixed rotate/mirror combination (swap XY + flip X + flip Y), which
//      covers the common case and matches the Amap-for-ESP32 reference wiring;
//   2. a full 3 point affine calibration solved from three taps and stored in
//      NVS. This is the definitive fix: it absorbs rotation, mirroring, offset
//      and scale errors of the touch film in one step.
//
// A stored calibration always wins over the fixed flags.
class TouchInput {
 public:
  bool begin();
  bool poll(TouchEvent& event);
  bool ready() const { return present_; }
  bool pressedPosition(uint16_t& x, uint16_t& y, uint16_t& rawX, uint16_t& rawY) const;

  // ---- fixed mapping (used only while no calibration is stored) ----
  void setSwap(bool swap) { swapXY_ = swap; }
  void setFlip(bool flipX, bool flipY);
  bool swapXY() const { return swapXY_; }
  bool flipX() const { return flipX_; }
  bool flipY() const { return flipY_; }
  // Advances through all eight swap/flip combinations. Clears a stored
  // calibration, because an affine map would otherwise hide the change.
  void cycleMapping();
  // "CAL", "S1 X1 Y0", ...
  void mappingLabel(char* out, size_t len) const;

  // ---- three point calibration ----
  enum : uint8_t { kCalPoints = 3 };

  bool calibrating() const { return calStep_ < kCalPoints; }
  uint8_t calibrationStep() const { return calStep_; }
  bool calibrationTarget(uint16_t& x, uint16_t& y) const;
  void startCalibration();
  void cancelCalibration() { calStep_ = kCalPoints; }
  // Feeds one tap in raw coordinates; solves + persists after the third one.
  void feedCalibration(uint16_t rawX, uint16_t rawY);
  void clearCalibration();
  bool calibrated() const { return calValid_; }

 private:
  uint8_t readRegister(uint8_t reg);
  bool readRegisters(uint8_t reg, uint8_t* dst, size_t len);
  bool readPoint(uint16_t& rawX, uint16_t& rawY, uint16_t& x, uint16_t& y);
  void mapRaw(uint16_t rawX, uint16_t rawY, uint16_t& x, uint16_t& y) const;
  bool solveCalibration();
  void loadCalibration();
  void saveCalibration();

  bool present_ = false;

  bool swapXY_ = (TOUCH_SWAP_XY != 0);
  bool flipX_ = (TOUCH_INVERT_X != 0);
  bool flipY_ = (TOUCH_INVERT_Y != 0);

  bool calValid_ = false;
  float ca_ = 0.0f;
  float cb_ = 0.0f;
  float cc_ = 0.0f;
  float cd_ = 0.0f;
  float ce_ = 0.0f;
  float cf_ = 0.0f;
  uint8_t calStep_ = kCalPoints;
  uint16_t calRawX_[kCalPoints] = {0};
  uint16_t calRawY_[kCalPoints] = {0};

  bool tracking_ = false;
  uint32_t pressMs_ = 0;
  uint16_t startX_ = 0;
  uint16_t startY_ = 0;
  uint16_t lastX_ = 0;
  uint16_t lastY_ = 0;
  uint16_t lastRawX_ = 0;
  uint16_t lastRawY_ = 0;
};
