// Run: g++ -std=c++17 -Isrc test/host/core_test.cpp -o /tmp/core_test && /tmp/core_test
#include "core.h"

static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static float mv(double c) { return 1250 + 5 * c; }
static bool near(double a, double b) { return fabs(a - b) < 0.05; }

int main() {
  { SensorFilter f; Calibration c; Reading r = f.add(mv(25), c);
    CHECK(r.tenths == 250 && r.status == Status::Ok);
    r = f.add(mv(26), c); CHECK(r.tenths == 255);
    auto settle = [&](double t) { for (int i = 0; i < 6; i++) r = f.add(mv(t), c); };
    settle(-20); CHECK(r.tenths == -200 && r.status == Status::Ok && f.steady());
    settle(-20.2); CHECK(r.tenths == -202 && r.status == Status::Low);
    settle(-0.5); CHECK(r.tenths == -5 && r.status == Status::Ok);
    settle(120); CHECK(r.tenths == 1200 && r.status == Status::Ok);
    settle(120.2); CHECK(r.status == Status::High);
    CHECK(f.add(3100, c).status == Status::Open && !f.steady());
    r = f.add(mv(20), c); CHECK(r.tenths == 200);  // old values were dropped
    CHECK(f.add(142, c).status == Status::NoChip);
    CHECK(f.add(420, c).status == Status::NoChip); }  // seen on a real board with no sensor
  { Calibration c; CHECK(c.apply(50) == 50);
    CHECK(c.add(3, 0) && c.count == 1 && near(c.apply(53), 50));
    CHECK(c.add(5, 1) && c.count == 1 && near(c.apply(5), 1));      // near: replaces
    CHECK(c.add(3, 0) && c.add(101, 100) && c.count == 2);
    CHECK(near(c.apply(3), 0) && near(c.apply(101), 100) && near(c.apply(52), 50));
    CHECK(near(c.apply(-16.6), -20));
    CHECK(!c.add(50, 200) && c.count == 2 && near(c.apply(52), 50));  // implausible: unchanged
    CHECK(!c.add(50, NAN));
    CHECK(c.add(60, 58) && c.count == 2 && near(c.apply(3), 0) && near(c.apply(60), 58)); }
  { Record r = Record::make(40, {215, Status::Ok}); CHECK(r.valid());
    char b[128]; formatCsv(b, sizeof b, r, 1798000000, -300);
    CHECK(!strcmp(b, "2026-12-22 23:27:20,2026-12-23T04:27:20Z,40,21.5,ok\r\n"));
    formatCsv(b, sizeof b, r, 0, -300); CHECK(!strcmp(b, ",,40,21.5,ok\r\n"));
    r.tenths = 999; CHECK(!r.valid());
    r = Record::make(60, {0, Status::Open}); formatCsv(b, sizeof b, r, 0, 0);
    CHECK(!strcmp(b, ",,60,,no_probe\r\n")); }
  { Downsampler d(100000, 600); int n = 0, hi = 0; uint32_t last = 0;
    for (uint32_t i = 0; i < 100000; i++) {
      Record r = Record::make(i * 20, {int16_t(i == 54321 ? 900 : 200), Status::Ok});
      if (d.add(r)) { n++; if (d.hi > hi) hi = d.hi; CHECK(d.t >= last); last = d.t; } }
    if (d.finish()) n++;
    CHECK(n <= 600 && n > 550); CHECK(hi == 900); }
  { Downsampler d(1, 600); CHECK(d.add(Record::make(0, {0, Status::Open})) && d.gap); }
  { char b[20]; formatDuration(b, 20, 3661); CHECK(!strcmp(b, "01:01:01"));
    formatDuration(b, 20, 90061); CHECK(!strcmp(b, "1d 01:01")); }
  puts(bad ? "FAILED" : "core tests passed");
  return bad;
}
