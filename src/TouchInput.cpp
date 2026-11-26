#include "TouchInput.h"

#include <Preferences.h>
#include <Wire.h>
#include <math.h>
#include <stdio.h>

namespace {

constexpr uint8_t kRegTouchCount = 0x02;
constexpr uint8_t kRegPoint1 = 0x03;
constexpr uint8_t kRegThreshold = 0x80;
constexpr uint8_t kRegPowerMode = 0xA5;
constexpr uint8_t kRegChipId = 0xA3;

constexpr uint32_t kLongPressMs = 800;
constexpr int16_t kSwipeThresholdPx = 18;
constexpr int16_t kTapSlopPx = 12;

// Native panel geometry (portrait 240x320). Kept separate from SCREEN_W/H so a
// wrong rotation shows up as a clamped coordinate instead of a silent wrap.
constexpr int32_t kNativeX = 240;
constexpr int32_t kNativeY = 320;

// Calibration targets, one near each corner that survives the 320x240 frame.
constexpr uint16_t kCalTargetX[TouchInput::kCalPoints] = {26, SCREEN_W - 27, 26};
constexpr uint16_t kCalTargetY[TouchInput::kCalPoints] = {26, 26, SCREEN_H - 27};

constexpr char kNvsNamespace[] = "touchcal";
constexpr char kNvsKey[] = "affine";

}  // namespace

bool TouchInput::begin() {
#if !TOUCH_ENABLED
  return false;
#else
  pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(6);
  digitalWrite(PIN_TOUCH_RST, HIGH);
  delay(300);

  Wire.begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL, TOUCH_I2C_HZ);
  Wire.setTimeOut(20);

  Wire.beginTransmission(TOUCH_I2C_ADDR);
  present_ = (Wire.endTransmission() == 0);
  if (!present_) {
    Serial.println("[touch] FT6336U not responding at 0x38");
    return false;
  }

  const uint8_t chipId = readRegister(kRegChipId);
  Wire.beginTransmission(TOUCH_I2C_ADDR);
  Wire.write(kRegPowerMode);
  Wire.write(static_cast<uint8_t>(0x00));  // active mode
  Wire.endTransmission();
  Wire.beginTransmission(TOUCH_I2C_ADDR);
  Wire.write(kRegThreshold);
  Wire.write(static_cast<uint8_t>(TOUCH_THRESHOLD));
  Wire.endTransmission();

  loadCalibration();

  char map[20];
  mappingLabel(map, sizeof(map));
  Serial.printf("[touch] FT6336U ready, chip id 0x%02X mapping=%s\n", chipId, map);
  if (calValid_) {
    Serial.printf("[touch] calibration x=%.4f*u%+.4f*v%+.2f  y=%.4f*u%+.4f*v%+.2f\n", ca_, cb_,
                  cc_, cd_, ce_, cf_);
  }
  return true;
#endif
}

uint8_t TouchInput::readRegister(uint8_t reg) {
  uint8_t value = 0;
  readRegisters(reg, &value, 1);
  return value;
}

bool TouchInput::readRegisters(uint8_t reg, uint8_t* dst, size_t len) {
  Wire.beginTransmission(TOUCH_I2C_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  const size_t got = Wire.requestFrom(static_cast<int>(TOUCH_I2C_ADDR), static_cast<int>(len));
  if (got != len) return false;
  for (size_t i = 0; i < len; ++i) dst[i] = Wire.read();
  return true;
}

void TouchInput::mapRaw(uint16_t rawX, uint16_t rawY, uint16_t& x, uint16_t& y) const {
  int32_t px = 0;
  int32_t py = 0;

  if (calValid_) {
    px = static_cast<int32_t>(lroundf(ca_ * static_cast<float>(rawX) +
                                      cb_ * static_cast<float>(rawY) + cc_));
    py = static_cast<int32_t>(lroundf(cd_ * static_cast<float>(rawX) +
                                      ce_ * static_cast<float>(rawY) + cf_));
  } else {
    px = rawX;
    py = rawY;
    int32_t maxX = kNativeX - 1;
    int32_t maxY = kNativeY - 1;
    if (swapXY_) {
      const int32_t tmp = px;
      px = py;
      py = tmp;
      // After the swap the horizontal axis is the panel's long (320) axis.
      maxX = kNativeY - 1;
      maxY = kNativeX - 1;
    }
    if (flipX_) px = maxX - px;
    if (flipY_) py = maxY - py;
  }

  if (px < 0) px = 0;
  if (py < 0) py = 0;
  if (px > SCREEN_W - 1) px = SCREEN_W - 1;
  if (py > SCREEN_H - 1) py = SCREEN_H - 1;
  x = static_cast<uint16_t>(px);
  y = static_cast<uint16_t>(py);
}

bool TouchInput::readPoint(uint16_t& rawX, uint16_t& rawY, uint16_t& x, uint16_t& y) {
  uint8_t raw[4] = {0};
  if (!readRegisters(kRegPoint1, raw, sizeof(raw))) return false;

  rawX = static_cast<uint16_t>(((raw[0] & 0x0F) << 8) | raw[1]);
  rawY = static_cast<uint16_t>(((raw[2] & 0x0F) << 8) | raw[3]);
  mapRaw(rawX, rawY, x, y);
  return true;
}

bool TouchInput::pressedPosition(uint16_t& x, uint16_t& y, uint16_t& rawX,
                                 uint16_t& rawY) const {
  if (!tracking_) return false;
  x = lastX_;
  y = lastY_;
  rawX = lastRawX_;
  rawY = lastRawY_;
  return true;
}

// ---------------------------------------------------------------------------
// fixed mapping
// ---------------------------------------------------------------------------

void TouchInput::setFlip(bool flipX, bool flipY) {
  flipX_ = flipX;
  flipY_ = flipY;
}

void TouchInput::cycleMapping() {
  // A stored calibration would shadow the flags, so cycling drops it.
  if (calValid_) clearCalibration();
  int code = (swapXY_ ? 4 : 0) | (flipX_ ? 2 : 0) | (flipY_ ? 1 : 0);
  code = (code + 1) & 7;
  swapXY_ = (code & 4) != 0;
  flipX_ = (code & 2) != 0;
  flipY_ = (code & 1) != 0;
}

void TouchInput::mappingLabel(char* out, size_t len) const {
  if (out == nullptr || len == 0) return;
  if (calValid_) {
    snprintf(out, len, "CAL");
    return;
  }
  snprintf(out, len, "S%d X%d Y%d", swapXY_ ? 1 : 0, flipX_ ? 1 : 0, flipY_ ? 1 : 0);
}

// ---------------------------------------------------------------------------
// three point calibration
// ---------------------------------------------------------------------------

bool TouchInput::calibrationTarget(uint16_t& x, uint16_t& y) const {
  if (calStep_ >= kCalPoints) return false;
  x = kCalTargetX[calStep_];
  y = kCalTargetY[calStep_];
  return true;
}

void TouchInput::startCalibration() {
  calStep_ = 0;
  Serial.println("[touch] calibration started (3 taps)");
}

void TouchInput::feedCalibration(uint16_t rawX, uint16_t rawY) {
  if (calStep_ >= kCalPoints) return;
  calRawX_[calStep_] = rawX;
  calRawY_[calStep_] = rawY;
  Serial.printf("[touch] cal point %u/%u raw=%u,%u -> target %u,%u\n",
                static_cast<unsigned>(calStep_ + 1), static_cast<unsigned>(kCalPoints), rawX,
                rawY, kCalTargetX[calStep_], kCalTargetY[calStep_]);
  ++calStep_;
  if (calStep_ < kCalPoints) return;

  if (solveCalibration()) {
    calValid_ = true;
    saveCalibration();
    Serial.printf("[touch] calibrated x=%.4f*u%+.4f*v%+.2f  y=%.4f*u%+.4f*v%+.2f\n", ca_, cb_,
                  cc_, cd_, ce_, cf_);
  } else {
    calValid_ = false;
    Serial.println("[touch] calibration rejected: taps too close together");
  }
  calStep_ = kCalPoints;
}

bool TouchInput::solveCalibration() {
  const double u0 = calRawX_[0];
  const double v0 = calRawY_[0];
  const double u1 = calRawX_[1];
  const double v1 = calRawY_[1];
  const double u2 = calRawX_[2];
  const double v2 = calRawY_[2];

  const double det = u0 * (v1 - v2) + u1 * (v2 - v0) + u2 * (v0 - v1);
  if (fabs(det) < 2000.0) return false;  // collinear taps: no usable rotation

  const double x0 = kCalTargetX[0];
  const double x1 = kCalTargetX[1];
  const double x2 = kCalTargetX[2];
  const double y0 = kCalTargetY[0];
  const double y1 = kCalTargetY[1];
  const double y2 = kCalTargetY[2];

  const double a = (x0 * (v1 - v2) + x1 * (v2 - v0) + x2 * (v0 - v1)) / det;
  const double b = (u0 * (x1 - x2) + u1 * (x2 - x0) + u2 * (x0 - x1)) / det;
  const double c =
      (u0 * (v1 * x2 - v2 * x1) + u1 * (v2 * x0 - v0 * x2) + u2 * (v0 * x1 - v1 * x0)) / det;
  const double d = (y0 * (v1 - v2) + y1 * (v2 - v0) + y2 * (v0 - v1)) / det;
  const double e = (u0 * (y1 - y2) + u1 * (y2 - y0) + u2 * (y0 - y1)) / det;
  const double f =
      (u0 * (v1 * y2 - v2 * y1) + u1 * (v2 * y0 - v0 * y2) + u2 * (v0 * y1 - v1 * y0)) / det;

  if (!isfinite(a) || !isfinite(b) || !isfinite(c) || !isfinite(d) || !isfinite(e) ||
      !isfinite(f)) {
    return false;
  }

  ca_ = static_cast<float>(a);
  cb_ = static_cast<float>(b);
  cc_ = static_cast<float>(c);
  cd_ = static_cast<float>(d);
  ce_ = static_cast<float>(e);
  cf_ = static_cast<float>(f);
  return true;
}

void TouchInput::saveCalibration() {
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, false)) {
    Serial.println("[touch] NVS open failed, calibration kept in RAM only");
    return;
  }
  const float coeff[6] = {ca_, cb_, cc_, cd_, ce_, cf_};
  prefs.putBytes(kNvsKey, coeff, sizeof(coeff));
  prefs.end();
}

void TouchInput::loadCalibration() {
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, true)) return;
  float coeff[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  const size_t stored = prefs.getBytesLength(kNvsKey);
  bool ok = false;
  if (stored == sizeof(coeff)) {
    if (prefs.getBytes(kNvsKey, coeff, sizeof(coeff)) == sizeof(coeff)) {
      ok = isfinite(coeff[0]) && isfinite(coeff[1]) && isfinite(coeff[2]) &&
           isfinite(coeff[3]) && isfinite(coeff[4]) && isfinite(coeff[5]) &&
           fabsf(coeff[0]) + fabsf(coeff[1]) > 0.0f;
    }
  }
  prefs.end();
  if (!ok) return;
  ca_ = coeff[0];
  cb_ = coeff[1];
  cc_ = coeff[2];
  cd_ = coeff[3];
  ce_ = coeff[4];
  cf_ = coeff[5];
  calValid_ = true;
}

void TouchInput::clearCalibration() {
  calValid_ = false;
  Preferences prefs;
  if (prefs.begin(kNvsNamespace, false)) {
    prefs.remove(kNvsKey);
    prefs.end();
  }
  Serial.println("[touch] calibration cleared, back to swap/flip flags");
}

// ---------------------------------------------------------------------------
// gesture detection
// ---------------------------------------------------------------------------

bool TouchInput::poll(TouchEvent& event) {
  event = TouchEvent{};
  if (!present_) return false;

  uint8_t count = 0;
  if (!readRegisters(kRegTouchCount, &count, 1)) {
    return false;  // I2C hiccup: treat as "no new information"
  }
  const bool down = (count & 0x0F) > 0;

  uint16_t rawX = 0;
  uint16_t rawY = 0;
  uint16_t x = 0;
  uint16_t y = 0;
  if (down) {
    if (!readPoint(rawX, rawY, x, y)) return false;
  }

  if (down) {
    if (!tracking_) {
      tracking_ = true;
      pressMs_ = millis();
      startX_ = x;
      startY_ = y;
    }
    lastX_ = x;
    lastY_ = y;
    lastRawX_ = rawX;
    lastRawY_ = rawY;
    return false;
  }

  if (!tracking_) return false;
  tracking_ = false;

  const uint32_t held = millis() - pressMs_;
  const int16_t dx = static_cast<int16_t>(lastX_) - static_cast<int16_t>(startX_);
  const int16_t dy = static_cast<int16_t>(lastY_) - static_cast<int16_t>(startY_);
  const int16_t absDx = dx < 0 ? static_cast<int16_t>(-dx) : dx;
  const int16_t absDy = dy < 0 ? static_cast<int16_t>(-dy) : dy;

  event.x = startX_;
  event.y = startY_;
  event.rawX = lastRawX_;
  event.rawY = lastRawY_;

  Serial.printf("[touch] x=%u y=%u raw=%u,%u held=%lums d=(%d,%d)\n", event.x, event.y,
                event.rawX, event.rawY, static_cast<unsigned long>(held), dx, dy);

  if (held >= kLongPressMs && absDx < kTapSlopPx && absDy < kTapSlopPx) {
    event.gesture = TOUCH_LONG_PRESS;
    event.x = lastX_;
    event.y = lastY_;
    return true;
  }
  if (absDy >= kSwipeThresholdPx && absDy > absDx) {
    event.gesture = dy < 0 ? TOUCH_SWIPE_UP : TOUCH_SWIPE_DOWN;
    return true;
  }
  event.gesture = TOUCH_TAP;
  return true;
}
