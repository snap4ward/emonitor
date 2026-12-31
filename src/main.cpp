// Temperature logger for the ESP32-2432S028 "Cheap Yellow Display".
#include <Arduino.h>

#define LGFX_ESP32_2432S028  // detects both the ILI9341 and the ST7789 version
#include <LovyanGFX.hpp>
#include <LGFX_AUTODETECT.hpp>

#include "logger.h"
#include "ui.h"
#include "web.h"

static LGFX lcd;
static LGFX_Sprite band(&lcd);
static UiState shown;
static bool lcdOk = false;

static void redraw() {
  LoggerState l = logger::state();
  shown.reading = l.reading;
  shown.logging = l.logging;
  shown.storageFull = l.storageFull;
  shown.storageError = l.storageError;
  shown.count = l.count;
  shown.elapsed = l.elapsed;
  shown.trendCount = logger::copyTrend(shown.trend);
  web::fillUi(shown);
  if (lcdOk) ui::draw(lcd, band, shown);
}

static void toggle() {
  if (logger::state().logging) logger::stop();
  else logger::start();
  redraw();
}

// True once per press. Needs three equal samples, so noise is ignored.
struct Press {
  uint8_t history = 7;
  bool down = true;  // must be seen released first, so nothing toggles at power-up
  bool update(bool now) {
    history = (history << 1 | now) & 7;
    if (history == 7 && !down) return down = true;
    if (history == 0) down = false;
    return false;
  }
};

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BOOT_BUTTON, INPUT_PULLUP);
  lcdOk = lcd.init();
  if (lcdOk) {
    lcd.setRotation(1);
    lcd.setBrightness(200);
    lcd.fillScreen(ui::BG);
    lcd.setTextColor(ui::INK);
    lcd.drawString("Starting...", 8, 8, &fonts::FreeSans9pt7b);
    band.setColorDepth(8);
    lcdOk = band.createSprite(ui::W, ui::MAX_BAND_H);
  }
  Serial.printf("display: %s, panel %dx%d\n", lcdOk ? "ok" : "NOT FOUND", (int)lcd.width(), (int)lcd.height());
  logger::begin();
  web::begin();
}

void loop() {
  static Press touch, boot;
  static uint32_t lastDraw = 0, lastPrint = 0;
  int32_t x = 0, y = 0;
  bool onButton = lcdOk && lcd.getTouch(&x, &y) && ui::inButton(x, y);
  if (touch.update(onButton) | boot.update(digitalRead(PIN_BOOT_BUTTON) == LOW)) toggle();
  if (millis() - lastDraw >= 500) {
    lastDraw = millis();
    redraw();
  }
  if (millis() - lastPrint >= 5000) {
    lastPrint = millis();
    char t[12] = "-";
    if (hasTemp(shown.reading.status)) formatTenths(t, sizeof t, shown.reading.tenths);
    Serial.printf("temp %s C (%s), logging %d, wifi %s\n", t, statusName(shown.reading.status),
                  shown.logging, shown.wifiConnected ? shown.ip : "not connected");
  }
  delay(15);
}
