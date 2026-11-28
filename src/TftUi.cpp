#include "TftUi.h"

#include <Adafruit_ILI9341.h>
#include <Adafruit_ST7789.h>
#include <SPI.h>
#include <WiFi.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "Config.h"
#include "NaptState.h"

namespace {

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

constexpr uint16_t C_BG = rgb565(11, 15, 20);
constexpr uint16_t C_CARD = rgb565(19, 26, 35);
constexpr uint16_t C_CARD_HI = rgb565(28, 38, 49);
constexpr uint16_t C_LINE = rgb565(31, 42, 54);
constexpr uint16_t C_TEXT = rgb565(230, 237, 243);
constexpr uint16_t C_DIM = rgb565(139, 152, 165);
constexpr uint16_t C_AMBER = rgb565(255, 183, 77);
constexpr uint16_t C_BLUE = rgb565(79, 195, 247);
constexpr uint16_t C_GREEN = rgb565(129, 199, 132);
constexpr uint16_t C_PURPLE = rgb565(186, 104, 200);
constexpr uint16_t C_RED = rgb565(239, 83, 80);

constexpr int16_t kCharW = 6;

void copyClipped(char* dst, size_t cap, const char* src, int16_t maxWidth, uint8_t size,
                 bool* truncated) {
  if (cap == 0) return;
  const size_t maxChars = static_cast<size_t>((maxWidth / (kCharW * size)) > 0
                                                  ? (maxWidth / (kCharW * size))
                                                  : 1);
  const size_t len = strlen(src);
  size_t n = len;
  if (truncated != nullptr) *truncated = false;
  if (n + 1 > cap) n = cap - 1;
  if (n > maxChars) {
    n = maxChars;
    if (truncated != nullptr) *truncated = true;
  }
  memcpy(dst, src, n);
  dst[n] = '\0';
}

}  // namespace

bool TftUi::begin(CaptureLog* log, TouchInput* touch) {
  log_ = log;
  touch_ = touch;

  pinMode(PIN_TFT_BL, OUTPUT);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(PIN_TFT_BL, 12000, 8);
  ledcWrite(PIN_TFT_BL, TFT_BRIGHTNESS);
#else
  ledcSetup(0, 12000, 8);
  ledcAttachPin(PIN_TFT_BL, 0);
  ledcWrite(0, TFT_BRIGHTNESS);
#endif

#if CAPTURE_PANEL == PANEL_ILI9341
  auto* panel = new Adafruit_ILI9341(PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);
  SPI.begin(PIN_TFT_SCLK, PIN_TFT_MISO, PIN_TFT_MOSI, PIN_TFT_CS);
  panel->begin(TFT_SPI_HZ);
  panel->setRotation(SCREEN_ROTATION);
  panel->setSPISpeed(TFT_SPI_HZ);
#else
  auto* panel = new Adafruit_ST7789(PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST);
  SPI.begin(PIN_TFT_SCLK, PIN_TFT_MISO, PIN_TFT_MOSI, PIN_TFT_CS);
  panel->init(SCREEN_H, SCREEN_W);  // native portrait panel geometry
  panel->setRotation(SCREEN_ROTATION);
  panel->setSPISpeed(TFT_SPI_HZ);
#endif
  panel->invertDisplay(inverted_);
  gfx_ = panel;
  gfx_->fillScreen(C_BG);

  refreshView();
  drawAll();
  lastDrawMs_ = millis();
  return true;
}

void TftUi::text(int16_t x, int16_t y, uint16_t fg, uint16_t bg, const char* value, uint8_t size) {
  gfx_->setTextSize(size);
  gfx_->setTextColor(fg, bg);
  gfx_->setCursor(x, y);
  gfx_->print(value);
}

void TftUi::textRight(int16_t right, int16_t y, uint16_t fg, uint16_t bg, const char* value) {
  const int16_t w = static_cast<int16_t>(strlen(value) * kCharW);
  text(right - w, y, fg, bg, value);
}

void TftUi::textClipped(int16_t x, int16_t y, int16_t maxWidth, uint16_t fg, uint16_t bg,
                        const char* value) {
  char buf[80];
  bool truncated = false;
  copyClipped(buf, sizeof(buf), value, maxWidth, 1, &truncated);
  if (truncated) {
    // Replace the last two glyphs with ".." so users see the cut.
    const size_t n = strlen(buf);
    if (n >= 2) {
      buf[n - 2] = '.';
      buf[n - 1] = '.';
    }
  }
  text(x, y, fg, bg, buf);
}

void TftUi::box(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t fill, uint16_t border) {
  gfx_->fillRoundRect(x, y, w, h, 4, fill);
  if (border != fill) gfx_->drawRoundRect(x, y, w, h, 4, border);
}

const char* TftUi::kindLabel(CaptureKind kind) {
  switch (kind) {
    case CAP_DNS: return "DNS";
    case CAP_TLS: return "TLS";
    case CAP_HTTP: return "HTTP";
    case CAP_DOT: return "DOT";
    default: return "?";
  }
}

uint16_t TftUi::kindColor(CaptureKind kind) {
  switch (kind) {
    case CAP_DNS: return C_BLUE;
    case CAP_TLS: return C_AMBER;
    case CAP_HTTP: return C_GREEN;
    case CAP_DOT: return C_PURPLE;
    default: return C_DIM;
  }
}

void TftUi::refreshView() {
  static CaptureEvent all[CAPTURE_LOG_CAPACITY];
  const size_t count = log_ != nullptr ? log_->snapshot(all, CAPTURE_LOG_CAPACITY) : 0;
  viewCount_ = 0;
  for (size_t i = 0; i < count; ++i) {
    if (onlyIflytek_ && !all[i].iflytek) continue;
    view_[viewCount_++] = all[i];
  }
  if (viewCount_ == 0) {
    scroll_ = 0;
  } else if (scroll_ + UI_ROWS > viewCount_) {
    scroll_ = viewCount_ > UI_ROWS ? viewCount_ - UI_ROWS : 0;
  }
  if (detailOpen_ && viewCount_ == 0) detailOpen_ = false;
  if (detailOpen_ && detailPos_ >= viewCount_) detailPos_ = viewCount_ - 1;
}

void TftUi::drawAll() {
  if (gfx_ == nullptr) return;
  if (touch_ != nullptr && touch_->calibrating()) {
    lastCalibrating_ = true;
    lastDetail_ = false;
    drawCalibration();
    return;
  }
  if (lastCalibrating_ || (lastDetail_ && !detailOpen_)) {
    // Returning from an overlay that owned the whole screen: repaint every band.
    headerPainted_ = false;
    statsPainted_ = false;
  }
  lastCalibrating_ = false;
  lastDetail_ = detailOpen_ && viewCount_ > 0;

  // The detail page owns the whole screen: painting the list underneath first
  // would only double the SPI traffic (and the visible refresh time).
  if (detailOpen_ && viewCount_ > 0) {
    drawDetail();
    return;
  }

  // No fillScreen() here: each band clears its own rectangle, so the panel is
  // never blanked as a whole. A full-screen clear on every refresh was the
  // source of the visible "flash".
  if (!headerPainted_) drawHeader();
  drawStatus();
  if (!statsPainted_ || statsChanged()) drawStats();
  drawTable();
  drawFooter();
  if (toast_[0] != '\0' && static_cast<int32_t>(toastUntil_ - millis()) > 0) {
    drawToast();
  }
}

void TftUi::drawHeader() {
  gfx_->fillRect(0, 0, SCREEN_W, UI_HEADER_H, C_CARD);
  text(6, 4, C_TEXT, C_CARD, "IFLYTEK TRACE", 2);
  char ip[24];
  snprintf(ip, sizeof(ip), "%s", WiFi.softAPIP().toString().c_str());
  textRight(SCREEN_W - 6, 8, C_DIM, C_CARD, ip);
  gfx_->drawFastHLine(0, UI_HEADER_H - 1, SCREEN_W, C_LINE);
  headerPainted_ = true;
}

void TftUi::drawStatus() {
  const int16_t y = UI_HEADER_H;
  // Clear the whole gap up to the stat band (header -> stats), so no leftover
  // pixels survive a partial repaint.
  gfx_->fillRect(0, y, SCREEN_W, UI_STATS_Y - UI_HEADER_H, C_BG);

  const CaptureStats stats = log_ != nullptr ? log_->stats() : CaptureStats{};
  const uint32_t total = stats.dns + stats.tls + stats.http + stats.dot;

  char left[48];
  snprintf(left, sizeof(left), "%s  %u/%u", onlyIflytek_ ? "IFLYTEK" : "ALL",
           static_cast<unsigned>(viewCount_), static_cast<unsigned>(total));
  text(6, y + 5, onlyIflytek_ ? C_AMBER : C_DIM, C_BG, left);

  char clock[24];
  const time_t now = time(nullptr);
  if (now > 1700000000) {
    struct tm tmNow {};
    localtime_r(&now, &tmNow);
    snprintf(clock, sizeof(clock), "%02d:%02d:%02d", tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec);
  } else {
    snprintf(clock, sizeof(clock), "T+%lus", static_cast<unsigned long>(millis() / 1000));
  }
  textRight(SCREEN_W - 6, y + 5, C_DIM, C_BG, clock);

  // Middle badge: either the NAPT router is live (clients browse for real) or we
  // are splicing connections to the real server. Both mean "not hijacked".
  if (NaptState::enabled()) {
    const char* badge = "NAT";
    const int16_t w = static_cast<int16_t>(strlen(badge) * kCharW);
    text((SCREEN_W - w) / 2, y + 5, C_GREEN, C_BG, badge);
  } else if (stats.relay > 0) {
    char pass[24];
    snprintf(pass, sizeof(pass), "PASS %lu", static_cast<unsigned long>(stats.relay));
    const int16_t w = static_cast<int16_t>(strlen(pass) * kCharW);
    text((SCREEN_W - w) / 2, y + 5, C_GREEN, C_BG, pass);
  }
}

void TftUi::drawStats() {
  // Own the full band rectangle (including the gaps between cards) so this can
  // be repainted independently of the rest of the screen.
  gfx_->fillRect(0, UI_STATS_Y, SCREEN_W, UI_STATS_H, C_BG);

  const CaptureStats stats = log_ != nullptr ? log_->stats() : CaptureStats{};
  const struct {
    const char* label;
    uint32_t value;
    uint16_t color;
  } cells[4] = {
      {"DNS", stats.dns, C_BLUE},
      {"TLS", stats.tls, C_AMBER},
      {"HTTP", stats.http, C_GREEN},
      {"DOT", stats.dot, C_PURPLE},
  };

  const int16_t gap = 4;
  const int16_t w = (SCREEN_W - 2 * 4 - 3 * gap) / 4;
  for (int i = 0; i < 4; ++i) {
    const int16_t x = 4 + i * (w + gap);
    const bool active = (i == 0 && onlyIflytek_);
    box(x, UI_STATS_Y, w, UI_STATS_H, active ? C_CARD_HI : C_CARD, C_LINE);
    text(x + 6, UI_STATS_Y + 4, cells[i].color, active ? C_CARD_HI : C_CARD, cells[i].label);
    char value[12];
    snprintf(value, sizeof(value), "%lu", static_cast<unsigned long>(cells[i].value));
    text(x + 6, UI_STATS_Y + 15, C_TEXT, active ? C_CARD_HI : C_CARD, value, 2);
  }

  shownStats_ = stats;
  shownFilter_ = onlyIflytek_;
  statsPainted_ = true;
}

bool TftUi::statsChanged() const {
  if (log_ == nullptr) return true;
  const CaptureStats s = log_->stats();
  return s.dns != shownStats_.dns || s.tls != shownStats_.tls || s.http != shownStats_.http ||
         s.dot != shownStats_.dot || onlyIflytek_ != shownFilter_;
}

void TftUi::drawTableHeader() {
  const int16_t headerY = UI_TABLE_Y - 12;
  gfx_->fillRect(0, headerY, SCREEN_W, 12, C_BG);
  text(8, headerY + 2, C_DIM, C_BG, "HOST");
  text(238, headerY + 2, C_DIM, C_BG, "KIND");
  textRight(SCREEN_W - 8, headerY + 2, C_DIM, C_BG, "N");
}

void TftUi::drawRow(size_t row) {
  const int16_t y = UI_TABLE_Y + static_cast<int16_t>(row) * UI_ROW_H;
  const uint16_t bg = (row % 2 == 1) ? C_CARD : C_BG;

  // Clear the whole row first, then paint the striped background on top so the
  // row can be repainted on its own without touching its neighbours.
  gfx_->fillRect(0, y, SCREEN_W, UI_ROW_H, C_BG);
  if (row % 2 == 1) gfx_->fillRect(0, y, SCREEN_W, UI_ROW_H - 1, C_CARD);

  const size_t idx = scroll_ + row;
  if (idx >= viewCount_) return;
  const CaptureEvent& e = view_[idx];

  // A relayed connection is not stopped, it is let through: say so instead of
  // pretending it was captured.
  const char* label = e.relayed ? "PASS" : kindLabel(e.kind);
  const uint16_t kcol = e.relayed ? C_GREEN : kindColor(e.kind);

  gfx_->fillRect(0, y, 3, UI_ROW_H - 1, e.iflytek ? C_AMBER : kcol);

  char host[80];
  if (e.host[0] != '\0') {
    snprintf(host, sizeof(host), "%s", e.host);
  } else {
    snprintf(host, sizeof(host), "<no host>");
  }
  textClipped(8, y + 2, 222, e.iflytek ? C_AMBER : C_TEXT, bg, host);

  char kind[16];
  snprintf(kind, sizeof(kind), "%s%c", label, e.decrypted ? '*' : ' ');
  text(238, y + 2, kcol, bg, kind);

  char hits[12];
  if (e.hits > 1) {
    snprintf(hits, sizeof(hits), "x%u", e.hits);
  } else {
    snprintf(hits, sizeof(hits), "-");
  }
  textRight(SCREEN_W - 8, y + 2, C_DIM, bg, hits);
}

void TftUi::drawEmptyHint() {
  text(8, UI_TABLE_Y + 12, C_DIM, C_BG, "waiting for traffic on the soft AP...");
  text(8, UI_TABLE_Y + 34, C_DIM, C_BG, "join the AP, then open any site");
}

void TftUi::drawTable() {
  drawTableHeader();
  for (size_t row = 0; row < UI_ROWS; ++row) drawRow(row);
  if (viewCount_ == 0) drawEmptyHint();
}

void TftUi::drawFooter() {
  gfx_->drawFastHLine(0, UI_FOOTER_Y - 1, SCREEN_W, C_LINE);
  gfx_->fillRect(0, UI_FOOTER_Y, SCREEN_W, SCREEN_H - UI_FOOTER_Y, C_BG);

  char map[16];
  if (touch_ != nullptr) {
    touch_->mappingLabel(map, sizeof(map));
  } else {
    snprintf(map, sizeof(map), "-");
  }
  textRight(SCREEN_W - 6, UI_FOOTER_Y + 4, touch_ != nullptr && touch_->calibrated() ? C_GREEN : C_DIM,
            C_BG, map);

  text(6, UI_FOOTER_Y + 4, C_DIM, C_BG, "hold head=CAL  swipe=scroll");
}

void TftUi::enterCalibration() {
  if (touch_ == nullptr) return;
  detailOpen_ = false;
  toast_[0] = '\0';
  touch_->startCalibration();
  dirty_ = true;
  Serial.println("[ui] calibration overlay opened");
}

void TftUi::drawCalibration() {
  gfx_->fillScreen(C_BG);
  gfx_->fillRect(0, 0, SCREEN_W, 28, C_CARD);
  text(6, 7, C_AMBER, C_CARD, "TOUCH CALIBRATION", 2);

  uint16_t tx = 0;
  uint16_t ty = 0;
  const bool hasTarget = touch_ != nullptr && touch_->calibrationTarget(tx, ty);
  const uint8_t step = touch_ != nullptr ? touch_->calibrationStep() : 0;

  char line[48];
  snprintf(line, sizeof(line), "TAP THE CENTRE OF THE RING  %u/%u",
           static_cast<unsigned>(step + 1), static_cast<unsigned>(TouchInput::kCalPoints));
  text(6, 38, C_TEXT, C_BG, line);
  text(6, 54, C_DIM, C_BG, "hold anywhere to abort");

  if (hasTarget) {
    const int16_t x = static_cast<int16_t>(tx);
    const int16_t y = static_cast<int16_t>(ty);
    gfx_->drawCircle(x, y, 22, C_AMBER);
    gfx_->drawCircle(x, y, 8, C_AMBER);
    gfx_->drawFastHLine(x - 30, y, 16, C_AMBER);
    gfx_->drawFastHLine(x + 15, y, 16, C_AMBER);
    gfx_->drawFastVLine(x, y - 30, 16, C_AMBER);
    gfx_->drawFastVLine(x, y + 15, 16, C_AMBER);
    gfx_->drawPixel(x, y, C_TEXT);
  }

  // Live finger marker: a small blue dot, enough to confirm the panel responds
  // without covering the table with a crosshair.
  uint16_t px = 0;
  uint16_t py = 0;
  uint16_t prx = 0;
  uint16_t pry = 0;
  if (touch_ != nullptr && touch_->pressedPosition(px, py, prx, pry)) {
    gfx_->drawCircle(px, py, 6, C_BLUE);
    snprintf(line, sizeof(line), "raw %u,%u", prx, pry);
  } else {
    snprintf(line, sizeof(line), "raw -, -");
  }
  text(6, SCREEN_H - 30, C_DIM, C_BG, line);

  char map[16];
  if (touch_ != nullptr) {
    touch_->mappingLabel(map, sizeof(map));
  } else {
    snprintf(map, sizeof(map), "-");
  }
  snprintf(line, sizeof(line), "map %s", map);
  text(6, SCREEN_H - 16, C_DIM, C_BG, line);

  if (toast_[0] != '\0' && static_cast<int32_t>(toastUntil_ - millis()) > 0) {
    drawToast();
  }
}

void TftUi::toggleInverted() {
  inverted_ = !inverted_;
  if (gfx_ != nullptr) gfx_->invertDisplay(inverted_);
  showToast(inverted_ ? "PANEL INVERT ON" : "PANEL INVERT OFF");
  dirty_ = true;
}

void TftUi::drawDetail() {
  const CaptureEvent& e = view_[detailPos_];
  gfx_->fillScreen(C_BG);

  gfx_->fillRect(0, 0, SCREEN_W, 22, C_CARD);
  text(6, 6, kindColor(e.kind), C_CARD, kindLabel(e.kind), 1);
  char portText[24];
  snprintf(portText, sizeof(portText), "port %u%s", e.port, e.decrypted ? "  decrypted" : "");
  text(48, 6, e.decrypted ? C_GREEN : C_DIM, C_CARD, portText);
  char posText[16];
  snprintf(posText, sizeof(posText), "%u/%u", static_cast<unsigned>(detailPos_ + 1),
           static_cast<unsigned>(viewCount_));
  textRight(SCREEN_W - 6, 6, C_DIM, C_CARD, posText);

  text(6, 28, C_DIM, C_BG, "HOST");
  textClipped(6, 38, 308, e.iflytek ? C_AMBER : C_TEXT, C_BG,
              e.host[0] != '\0' ? e.host : "<no host>");
  if (strlen(e.host) > 51) {
    textClipped(6, 48, 308, C_DIM, C_BG, e.host + 51);
  }

  char line[96];
  snprintf(line, sizeof(line), "peer %s", e.peer);
  text(6, 64, C_DIM, C_BG, line);
  snprintf(line, sizeof(line), "hits %u   bytes %u", e.hits, e.bytes);
  text(6, 76, C_DIM, C_BG, line);

  char first[24];
  char last[24];
  if (time(nullptr) > 1700000000) {
    time_t t1 = 1700000000 + static_cast<time_t>(e.firstMs / 1000);
    time_t t2 = 1700000000 + static_cast<time_t>(e.lastMs / 1000);
    struct tm a {};
    struct tm b {};
    localtime_r(&t1, &a);
    localtime_r(&t2, &b);
    snprintf(first, sizeof(first), "%02d:%02d:%02d", a.tm_hour, a.tm_min, a.tm_sec);
    snprintf(last, sizeof(last), "%02d:%02d:%02d", b.tm_hour, b.tm_min, b.tm_sec);
  } else {
    snprintf(first, sizeof(first), "%lus", static_cast<unsigned long>(e.firstMs / 1000));
    snprintf(last, sizeof(last), "%lus", static_cast<unsigned long>(e.lastMs / 1000));
  }
  snprintf(line, sizeof(line), "first %s   last %s", first, last);
  text(6, 88, C_DIM, C_BG, line);

  gfx_->drawFastHLine(6, 102, SCREEN_W - 12, C_LINE);

  // Detail text: up to three 50-char chunks so long request lines stay visible.
  const size_t infoLen = strlen(e.info);
  for (int i = 0; i < 3; ++i) {
    const size_t offset = static_cast<size_t>(i) * 50;
    if (offset >= infoLen) break;
    char chunk[56];
    size_t n = infoLen - offset;
    if (n > 50) n = 50;
    memcpy(chunk, e.info + offset, n);
    chunk[n] = '\0';
    text(6, 112 + i * 12, i == 0 ? C_TEXT : C_DIM, C_BG, chunk);
  }

  if (e.iflytek) {
    text(6, 158, C_AMBER, C_BG, "matched host: iflytek");
  }
  snprintf(line, sizeof(line), "kind %s   route %s", e.relayed ? "PASS" : kindLabel(e.kind),
           e.relayed ? "relay" : (e.iflytek ? "hijack" : "local"));
  text(6, 170, C_DIM, C_BG, line);

  const int16_t by = 200;
  const int16_t bh = 30;
  box(6, by, 96, bh, C_CARD, C_LINE);
  text(6 + 30, by + 11, C_TEXT, C_CARD, "PREV");
  box(110, by, 100, bh, C_CARD, C_LINE);
  text(110 + 27, by + 11, C_TEXT, C_CARD, "CLOSE");
  box(218, by, 96, bh, C_CARD, C_LINE);
  text(218 + 30, by + 11, C_TEXT, C_CARD, "NEXT");
}

void TftUi::drawToast() {
  const int16_t w = static_cast<int16_t>(strlen(toast_) * kCharW + 24);
  const int16_t x = (SCREEN_W - w) / 2;
  const int16_t y = UI_TABLE_Y + 40;
  box(x, y, w, 26, C_CARD_HI, C_AMBER);
  text(x + 12, y + 9, C_TEXT, C_CARD_HI, toast_);
}

void TftUi::showToast(const char* value, uint32_t ms) {
  snprintf(toast_, sizeof(toast_), "%s", value);
  toastUntil_ = millis() + ms;
}

void TftUi::notify(const char* text, uint32_t ms) {
  if (text == nullptr) return;
  showToast(text, ms);
  dirty_ = true;
}

void TftUi::tick() {
  if (gfx_ == nullptr) return;
  const uint32_t now = millis();

  if (toast_[0] != '\0' && static_cast<int32_t>(now - toastUntil_) > 0) {
    toast_[0] = '\0';
    dirty_ = true;
  }

  // The detail page is a snapshot: letting new traffic repaint it just made the
  // screen flash while reading. It refreshes once the overlay is closed.
  if (log_ != nullptr && !detailOpen_) {
    const uint32_t version = log_->version();
    if (version != lastVersion_) {
      lastVersion_ = version;
      refreshView();
      dirty_ = true;
    }
  }

  const bool calibrating = touch_ != nullptr && touch_->calibrating();

  if (dirty_ && (now - lastDrawMs_ > 120)) {
    drawAll();
    dirty_ = false;
    lastDrawMs_ = now;
    lastClockMs_ = now;
    return;
  }

  if (!detailOpen_ && now - lastClockMs_ > 1000 && toast_[0] == '\0' && !calibrating) {
    lastClockMs_ = now;
    drawStatus();
  }
}

void TftUi::onTouch(const TouchEvent& event) {
  if (gfx_ == nullptr) return;

  // Calibration overlay swallows every gesture: taps are the sample points,
  // a long press aborts.
  if (touch_ != nullptr && touch_->calibrating()) {
    if (event.gesture == TOUCH_TAP) {
      const uint8_t before = touch_->calibrationStep();
      touch_->feedCalibration(event.rawX, event.rawY);
      if (static_cast<uint8_t>(before + 1) >= TouchInput::kCalPoints) {
        showToast(touch_->calibrated() ? "CALIBRATED - SAVED" : "CAL FAILED - HOLD HEAD",
                  2200);
      }
    } else if (event.gesture == TOUCH_LONG_PRESS) {
      touch_->cancelCalibration();
      showToast("CALIBRATION ABORTED", 1600);
    }
    dirty_ = true;
    return;
  }

  if (detailOpen_) {
    bool changed = true;
    switch (event.gesture) {
      case TOUCH_TAP:
        if (event.y >= 200) {
          if (event.x < 104) {
            if (detailPos_ > 0) detailPos_--;
          } else if (event.x < 214) {
            detailOpen_ = false;
          } else if (detailPos_ + 1 < viewCount_) {
            detailPos_++;
          }
        } else {
          detailOpen_ = false;
        }
        break;
      case TOUCH_SWIPE_UP:
        if (detailPos_ + 1 < viewCount_) detailPos_++;
        break;
      case TOUCH_SWIPE_DOWN:
        if (detailPos_ > 0) detailPos_--;
        break;
      case TOUCH_LONG_PRESS:
        if (log_ != nullptr) log_->clear();
        detailOpen_ = false;
        refreshView();
        showToast("LOG CLEARED");
        break;
      default:
        changed = false;
        break;
    }
    if (changed) dirty_ = true;
    return;
  }

  switch (event.gesture) {
    case TOUCH_TAP: {
      if (event.y >= UI_TABLE_Y && event.y < UI_TABLE_Y + UI_ROWS * UI_ROW_H) {
        const size_t index = scroll_ + static_cast<size_t>((event.y - UI_TABLE_Y) / UI_ROW_H);
        if (index < viewCount_) {
          detailOpen_ = true;
          detailPos_ = index;
        }
      } else if (event.y >= UI_STATS_Y && event.y < UI_STATS_Y + UI_STATS_H) {
        onlyIflytek_ = !onlyIflytek_;
        refreshView();
        showToast(onlyIflytek_ ? "FILTER: IFLYTEK" : "FILTER: ALL");
      }
      break;
    }
    case TOUCH_SWIPE_UP:
      if (scroll_ + UI_ROWS < viewCount_) {
        scroll_ += 3;
        if (scroll_ + UI_ROWS > viewCount_) scroll_ = viewCount_ - UI_ROWS;
      }
      break;
    case TOUCH_SWIPE_DOWN:
      scroll_ = scroll_ > 3 ? scroll_ - 3 : 0;
      break;
    case TOUCH_LONG_PRESS:
      if (event.y < UI_HEADER_H) {
        enterCalibration();
        break;
      }
      if (event.y < UI_HEADER_H + UI_STATUS_H && touch_ != nullptr) {
        // Manual fallback: walk all eight swap/flip combinations. Dropping the
        // stored calibration is intentional - it would shadow the flags.
        touch_->cycleMapping();
        char label[16];
        touch_->mappingLabel(label, sizeof(label));
        char msg[28];
        snprintf(msg, sizeof(msg), "MAP %s", label);
        showToast(msg, 1800);
        Serial.printf("[ui] mapping %s\n", label);
        break;
      }
      if (event.y >= UI_FOOTER_Y) {
        toggleInverted();
        break;
      }
      if (log_ != nullptr) log_->clear();
      refreshView();
      showToast("LOG CLEARED");
      break;
    default:
      break;
  }
  dirty_ = true;
}
