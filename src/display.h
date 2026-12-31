// The LCD, touch panel and backlight of the ESP32-2432S028.
//
// Versions of this board use either an ILI9341 or an ST7789 controller. We ask
// the chip which it is, but never depend on the answer: some boards don't reply,
// and the screen must light up regardless. (LovyanGFX's own detection leaves the
// screen dark in that case.)
#pragma once
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

class Display : public lgfx::LGFX_Device {
 public:
  bool begin() {
    auto b = bus_.config();
    b.spi_host = HSPI_HOST;
    b.spi_mode = 0;
    b.freq_write = 40000000;
    b.freq_read = 16000000;
    b.spi_3wire = false;
    b.use_lock = true;
    b.dma_channel = SPI_DMA_CH_AUTO;
    b.pin_sclk = 14;
    b.pin_mosi = 13;
    b.pin_miso = 12;
    b.pin_dc = 2;
    bus_.config(b);

    auto l = light_.config();
    l.pin_bl = 21;
    l.invert = false;
    l.freq = 12000;
    l.pwm_channel = 7;
    light_.config(l);

    setUp(st7789_, 0, 2);
    setUp(ili9341_, 2, 0);

    // The ILI9341 answers command D3 with 00 93 41. Anything else, including no
    // answer, is treated as the ST7789 found on the version with two USB sockets.
    setPanel(&st7789_);
    bool ok = init();
    startWrite();
    id4_ = __builtin_bswap32(st7789_.readCommand(0xD3, 0, 4));
    endWrite();
    if (isIli9341(id4_)) {
      setPanel(&ili9341_);
      ok = init();
      name_ = "ILI9341";
    }
    setBrightness(200);
    return ok;
  }
  const char* name() const { return name_; }
  uint32_t id() const { return id4_; }

 private:
  // Looks for the bytes 93 41 at any bit offset, as the number of dummy bits
  // before the answer varies.
  static bool isIli9341(uint32_t bigEndian) {
    for (int i = 0; i <= 16; i++)
      if (((bigEndian >> i) & 0xFFFF) == 0x9341) return true;
    return false;
  }

  void setUp(lgfx::Panel_LCD& p, int rotation, int touchRotation) {
    auto c = p.config();
    c.pin_cs = 15;
    c.pin_rst = -1;
    c.pin_busy = -1;
    c.panel_width = 240;
    c.panel_height = 320;
    c.offset_rotation = rotation;
    c.readable = true;
    c.bus_shared = false;
    p.config(c);
    p.setBus(&bus_);
    p.setLight(&light_);

    auto& touch = &p == &st7789_ ? touchSt_ : touchIli_;
    auto t = touch.config();
    t.x_min = 300;
    t.x_max = 3900;
    t.y_min = 3700;
    t.y_max = 200;
    t.pin_int = -1;
    t.bus_shared = false;
    t.offset_rotation = touchRotation;
    t.spi_host = -1;  // software SPI, on the touch chip's own pins
    t.pin_sclk = 25;
    t.pin_mosi = 32;
    t.pin_miso = 39;
    t.pin_cs = 33;
    touch.config(t);
    p.setTouch(&touch);
  }

  lgfx::Bus_SPI bus_;
  lgfx::Light_PWM light_;
  lgfx::Panel_ST7789 st7789_;
  lgfx::Panel_ILI9341 ili9341_;
  lgfx::Touch_XPT2046 touchSt_, touchIli_;
  const char* name_ = "ST7789";
  uint32_t id4_ = 0;
};
