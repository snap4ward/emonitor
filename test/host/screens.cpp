// Renders the LCD layout to PPM images without a board:  screens <output dir>
#include <math.h>
#include <string>
#include "ui.h"

static void save(const std::string& path, const UiState& s) {
  LGFX_Sprite screen, band;
  screen.setColorDepth(24); screen.createSprite(320, 240);
  band.setColorDepth(8); band.createSprite(ui::W, ui::MAX_BAND_H);
  ui::draw(screen, band, s);
  FILE* f = fopen(path.c_str(), "wb");
  fprintf(f, "P6 320 240 255\n");
  for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) {
    auto c = screen.readPixelRGB(x, y); fputc(c.r, f); fputc(c.g, f); fputc(c.b, f); }
  fclose(f);
}
int main(int, char** v) {
  std::string d = v[1];
  UiState s;
  strcpy(s.apPass, "48213377");
  s.setupMode = true; s.reading.status = Status::Open;
  save(d + "/setup.ppm", s);
  strcpy(s.ssid, "HomeNetwork"); strcpy(s.ip, "192.168.100.142");
  s.wifiConnected = true; s.setupMode = false; s.logging = true; s.count = 1234; s.elapsed = 24660;
  s.reading = {1187, Status::Ok};
  for (int i = 0; i < 150; i++) s.trend[i] = i > 60 && i < 70 ? TREND_GAP : 700 + 480 * sin(i / 95.0);
  s.trendCount = 150;
  save(d + "/logging.ppm", s);
  s.reading = {-213, Status::Low}; s.logging = false; s.storageFull = true;
  save(d + "/low.ppm", s);
}
