#pragma once

#include <Adafruit_GFX.h>
#include <Adafruit_SPITFT.h>

#include "CaptureLog.h"
#include "Config.h"
#include "TouchInput.h"

// 320x240 console: live capture list, per-event detail sheet, and touch
// gestures (tap = detail, swipe = scroll, long press = clear).
class TftUi {
 public:
  bool begin(CaptureLog* log, TouchInput* touch);
  void tick();
  void onTouch(const TouchEvent& event);
  // One-line status toast; used by the agent's screen_text tool and by boot
  // notices. Copies the text, so the caller's buffer may die immediately.
  void notify(const char* text, uint32_t ms = 3000);

 private:
  void refreshView();
  void drawAll();
  void drawHeader();
  void drawStatus();
  void drawStats();
  void drawTable();
  void drawTableHeader();
  void drawRow(size_t row);
  void drawEmptyHint();
  void drawFooter();
  void drawDetail();
  void drawCalibration();
  void enterCalibration();
  void drawToast();
  void showToast(const char* text, uint32_t ms = 1400);
  void toggleInverted();

  void text(int16_t x, int16_t y, uint16_t fg, uint16_t bg, const char* value, uint8_t size = 1);
  void textRight(int16_t right, int16_t y, uint16_t fg, uint16_t bg, const char* value);
  void textClipped(int16_t x, int16_t y, int16_t maxWidth, uint16_t fg, uint16_t bg,
                   const char* value);
  void box(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t fill, uint16_t border);
  static const char* kindLabel(CaptureKind kind);
  static uint16_t kindColor(CaptureKind kind);

  Adafruit_SPITFT* gfx_ = nullptr;
  CaptureLog* log_ = nullptr;
  TouchInput* touch_ = nullptr;

  CaptureEvent view_[CAPTURE_LOG_CAPACITY];
  size_t viewCount_ = 0;
  size_t scroll_ = 0;
  uint32_t lastVersion_ = 0xFFFFFFFFu;
  uint32_t lastDrawMs_ = 0;
  uint32_t lastClockMs_ = 0;

  bool detailOpen_ = false;
  size_t detailPos_ = 0;

  bool onlyIflytek_ = false;
  bool dirty_ = true;

  char toast_[40] = {0};
  uint32_t toastUntil_ = 0;

  // The on-screen touch crosshair was removed on request: it repainted the table
  // on every finger move and made the panel look busy.
  bool inverted_ = (TFT_INVERT != 0);

  // Bands that are expensive to redraw and rarely change are painted only when
  // their content actually differs.
  bool headerPainted_ = false;
  bool statsPainted_ = false;
  bool shownFilter_ = false;
  CaptureStats shownStats_{};
  bool lastDetail_ = false;
  bool lastCalibrating_ = false;
  bool statsChanged() const;
};
