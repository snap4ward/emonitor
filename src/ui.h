// Draws the 320x240 screen in four bands. Depends only on LovyanGFX, so the
// same code renders to an image on a PC (see test/host/screens.cpp).
#pragma once
#include <LovyanGFX.hpp>

#include "core.h"

constexpr int TREND_LEN = 180;  // one hour at 20 s
constexpr int16_t TREND_GAP = INT16_MIN;

struct UiState {
  Reading reading;
  bool logging = false;
  bool storageFull = false;
  bool storageError = false;
  uint32_t count = 0, elapsed = 0;
  bool setupMode = false;  // our own Wi-Fi network is on
  bool wifiConnected = false;
  char ssid[33] = "";
  char ip[16] = "";
  char apPass[12] = "";
  int16_t trend[TREND_LEN];
  int trendCount = 0;
};

namespace ui {
constexpr int W = 320;
struct Band { int y, h; };
constexpr Band HEADER{0, 42}, TEMP{42, 74}, TREND{116, 62}, BUTTON{178, 62};
constexpr int MAX_BAND_H = 74;

constexpr uint32_t BG = 0x101418u, INK = 0xFFFFFFu, MUTED = 0xA8B0B8u, GRID = 0x384048u,
                   LINE = 0x40A0FFu, WARN = 0xFFB000u, GREEN = 0x087830u, RED = 0xB82020u;

inline void header(lgfx::LovyanGFX& g, const UiState& s) {
  char a[64], b[64];
  if (s.wifiConnected) {
    snprintf(a, sizeof a, "Wi-Fi: %s", s.ssid);
    snprintf(b, sizeof b, "http://%s", s.ip);
  } else if (s.setupMode) {
    snprintf(a, sizeof a, "Join Wi-Fi %s", SETUP_AP_NAME);
    snprintf(b, sizeof b, "Pass %s, open 192.168.4.1", s.apPass);
  } else {
    snprintf(a, sizeof a, "Wi-Fi: joining %s...", s.ssid);
    b[0] = 0;
  }
  g.setFont(&lgfx::fonts::FreeSans9pt7b);
  g.setTextDatum(lgfx::top_left);
  g.setTextColor(s.setupMode && !s.wifiConnected ? WARN : INK);
  g.drawString(a, 8, 4);
  g.setTextColor(MUTED);
  g.drawString(b, 8, 23);
}

inline void temperature(lgfx::LovyanGFX& g, const UiState& s) {
  const Status st = s.reading.status;
  const char* note = nullptr;
  char buf[40];
  if (hasTemp(st)) {
    char num[12];
    formatTenths(num, sizeof num, s.reading.tenths);
    g.setFont(&lgfx::fonts::FreeSansBold24pt7b);
    g.setTextSize(1.25f);
    g.setTextDatum(lgfx::middle_left);
    g.setTextColor(st == Status::Ok ? INK : WARN);
    int w = g.textWidth(num);
    int x = (W - w - 44) / 2;
    int cy = st == Status::Ok ? 38 : 28;
    g.drawString(num, x, cy);
    g.setTextSize(1);
    g.drawCircle(x + w + 14, cy - 15, 4);
    g.drawCircle(x + w + 14, cy - 15, 3);
    g.setFont(&lgfx::fonts::FreeSansBold18pt7b);
    g.drawString("C", x + w + 21, cy - 4);
    if (st == Status::Low) snprintf(buf, sizeof buf, "Below the %d C range", MIN_TEMP_C);
    if (st == Status::High) snprintf(buf, sizeof buf, "Above the %d C range", MAX_TEMP_C);
    if (st != Status::Ok) note = buf;
  } else {
    g.setFont(&lgfx::fonts::FreeSansBold18pt7b);
    g.setTextDatum(lgfx::middle_center);
    g.setTextColor(WARN);
    g.drawString(st == Status::Open ? "No probe" : "No sensor", W / 2, 28);
    note = st == Status::Open ? "Check the thermocouple plug" : "Check the AD8495 wiring";
  }
  if (note) {
    g.setFont(&lgfx::fonts::FreeSans9pt7b);
    g.setTextDatum(lgfx::middle_center);
    g.setTextColor(WARN);
    g.drawString(note, W / 2, 63);
  }
}

inline void trend(lgfx::LovyanGFX& g, const UiState& s) {
  constexpr int X0 = 44, X1 = W - 8, Y0 = 6, Y1 = 54;
  int lo = INT16_MAX, hi = INT16_MIN;
  for (int i = 0; i < s.trendCount; i++) {
    if (s.trend[i] == TREND_GAP) continue;
    if (s.trend[i] < lo) lo = s.trend[i];
    if (s.trend[i] > hi) hi = s.trend[i];
  }
  g.setFont(&lgfx::fonts::Font2);
  g.setTextColor(MUTED);
  if (lo > hi) {
    g.setTextDatum(lgfx::middle_center);
    g.drawString("Last hour: no readings yet", W / 2, 30);
    return;
  }
  // Whole degrees, at least 4 C tall so that noise doesn't look like a swing.
  lo = int(floorf(lo / 10.0f)) - 1;
  hi = int(ceilf(hi / 10.0f)) + 1;
  while (hi - lo < 4) hi++;
  char b[12];
  g.setTextDatum(lgfx::middle_right);
  snprintf(b, sizeof b, "%d", hi);
  g.drawString(b, X0 - 6, Y0 + 2);
  snprintf(b, sizeof b, "%d", lo);
  g.drawString(b, X0 - 6, Y1 - 2);
  g.drawFastHLine(X0, Y0, X1 - X0, GRID);
  g.drawFastHLine(X0, Y1, X1 - X0, GRID);
  auto px = [&](int i) { return X1 - (s.trendCount - 1 - i) * (X1 - X0) / (TREND_LEN - 1); };
  auto py = [&](int v) { return Y1 - (v - lo * 10) * (Y1 - Y0) / ((hi - lo) * 10); };
  for (int i = 0; i < s.trendCount; i++) {
    if (s.trend[i] == TREND_GAP) continue;
    int x = px(i), y = py(s.trend[i]);
    if (i && s.trend[i - 1] != TREND_GAP) {
      int xp = px(i - 1), yp = py(s.trend[i - 1]);
      g.drawLine(xp, yp, x, y, LINE);
      g.drawLine(xp, yp + 1, x, y + 1, LINE);
    } else {
      g.fillRect(x - 1, y, 2, 2, LINE);
    }
  }
}

inline void button(lgfx::LovyanGFX& g, const UiState& s) {
  char sub[64], dur[20];
  g.fillRoundRect(8, 2, W - 16, 54, 8, s.logging ? RED : GREEN);
  if (s.storageError)
    snprintf(sub, sizeof sub, "Storage error, readings not saved");
  else if (s.logging) {
    formatDuration(dur, sizeof dur, s.elapsed);
    snprintf(sub, sizeof sub, "%lu readings, %s", (unsigned long)s.count, dur);
  } else if (s.storageFull)
    snprintf(sub, sizeof sub, "Storage full: delete runs on web page");
  else
    snprintf(sub, sizeof sub, "Not logging");
  g.setTextColor(INK);
  g.setTextDatum(lgfx::middle_center);
  g.setFont(&lgfx::fonts::FreeSansBold12pt7b);
  g.drawString(s.logging ? "STOP LOGGING" : "START LOGGING", W / 2, 19);
  g.setFont(&lgfx::fonts::FreeSans9pt7b);
  g.drawString(sub, W / 2, 42);
}

// Draws every band through one small sprite, which avoids flicker.
inline void draw(lgfx::LovyanGFX& screen, lgfx::LGFX_Sprite& band, const UiState& s) {
  auto one = [&](Band b, void (*fn)(lgfx::LovyanGFX&, const UiState&)) {
    band.fillScreen(BG);
    fn(band, s);
    screen.setClipRect(0, b.y, W, b.h);
    band.pushSprite(&screen, 0, b.y);
  };
  screen.startWrite();
  one(HEADER, header);
  one(TEMP, temperature);
  one(TREND, trend);
  one(BUTTON, button);
  screen.clearClipRect();
  screen.endWrite();
}

inline bool inButton(int, int y) { return y >= BUTTON.y; }
}  // namespace ui
