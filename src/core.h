// Hardware-independent logic, also compiled by the host tests in test/host.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "config.h"

enum class Status : uint8_t {
  Ok = 0,
  Low = 1,      // below MIN_TEMP_C, value is still recorded
  High = 2,     // above MAX_TEMP_C, value is still recorded
  Open = 3,     // no probe connected
  NoChip = 4,   // no signal from the AD8495 board
};

inline bool hasTemp(Status s) { return s <= Status::High; }

// Fixed words: they appear in the CSV and in the web API.
inline const char* statusName(Status s) {
  switch (s) {
    case Status::Ok: return "ok";
    case Status::Low: return "low";
    case Status::High: return "high";
    case Status::Open: return "no_probe";
    default: return "no_sensor";
  }
}

struct Reading {
  int16_t tenths = 0;  // temperature in 0.1 C, valid only if hasTemp(status)
  Status status = Status::NoChip;
};

// Turns the temperature worked out from the sensor's nominal formula into the
// true one, using up to two points measured against a trusted thermometer.
// One point corrects the offset; two also correct the slope.
struct Calibration {
  struct Point { float raw, actual; };
  uint32_t count = 0;
  Point p[2] = {};

  static constexpr float MIN_SPACING_C = 20;

  float apply(float raw) const {
    if (count == 0) return raw;
    if (count == 1) return raw + p[0].actual - p[0].raw;
    return p[0].actual + (raw - p[0].raw) * (p[1].actual - p[0].actual) / (p[1].raw - p[0].raw);
  }

  // Replaces a nearby point if there is one, otherwise adds a second. False,
  // with nothing changed, if the result would be implausible.
  bool add(float raw, float actual) {
    Calibration c = *this;
    int at = -1;
    for (uint32_t i = 0; i < c.count; i++)
      if (fabsf(raw - c.p[i].raw) < MIN_SPACING_C) at = i;
    if (at < 0 && c.count == 2) at = fabsf(raw - c.p[0].raw) < fabsf(raw - c.p[1].raw) ? 0 : 1;
    if (at < 0) at = c.count++;
    c.p[at] = {raw, actual};
    if (!c.plausible()) return false;
    *this = c;
    return true;
  }

  bool plausible() const {
    if (count > 2) return false;
    for (uint32_t i = 0; i < count; i++)
      if (!(fabsf(p[i].raw - p[i].actual) <= 30)) return false;
    if (count < 2) return true;
    if (fabsf(p[1].raw - p[0].raw) < MIN_SPACING_C) return false;
    float slope = (p[1].actual - p[0].actual) / (p[1].raw - p[0].raw);
    return slope > 0.8f && slope < 1.25f;
  }
};

inline Status rangeStatus(int tenths) {
  if (tenths < MIN_TEMP_C * 10) return Status::Low;
  if (tenths > MAX_TEMP_C * 10) return Status::High;
  return Status::Ok;
}

// Far outside anything the supported range can produce (1150 to 1850 mV).
constexpr float NO_SENSOR_BELOW_MV = 900;  // -70 C: no power, or OUT not connected (floats near 0.4 V)
constexpr float OPEN_ABOVE_MV = 2600;      // the AD8495 output goes high without a probe

// Averages the last few measurements to steady the reading.
class SensorFilter {
 public:
  Reading add(float mv, const Calibration& cal) {
    if (mv < NO_SENSOR_BELOW_MV) return fault(Status::NoChip);
    if (mv > OPEN_ABOVE_MV) return fault(Status::Open);
    buf_[next_] = mv;
    next_ = (next_ + 1) % N;
    if (count_ < N) count_++;
    float sum = 0;
    for (int i = 0; i < count_; i++) sum += buf_[i];
    raw_ = (sum / count_ - SENSOR_REF_MV) / SENSOR_MV_PER_C;
    Reading r;
    r.tenths = int16_t(lroundf(cal.apply(raw_) * 10));
    r.status = rangeStatus(r.tenths);
    return r;
  }
  float raw() const { return raw_; }     // uncalibrated temperature
  bool steady() const { return count_ == N; }

 private:
  static constexpr int N = 6;
  Reading fault(Status s) {
    next_ = count_ = 0;
    Reading r;
    r.status = s;
    return r;
  }
  float buf_[N] = {};
  float raw_ = 0;
  int next_ = 0, count_ = 0;
};

// One stored reading. Written to flash as is.
struct __attribute__((packed)) Record {
  uint32_t t;  // seconds since the run started
  int16_t tenths;
  uint8_t status;
  uint8_t check;  // simple checksum, to skip a record damaged by power loss

  static uint8_t sum(const Record& r) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&r);
    uint8_t c = 0x5A;
    for (int i = 0; i < 7; i++) c = (c << 1 | c >> 7) ^ p[i];
    return c;
  }
  static Record make(uint32_t t, Reading v) {
    Record r{t, hasTemp(v.status) ? v.tenths : int16_t(0), uint8_t(v.status), 0};
    r.check = sum(r);
    return r;
  }
  bool valid() const { return check == sum(*this) && status <= uint8_t(Status::NoChip); }
  bool hasValue() const { return hasTemp(Status(status)); }
};
static_assert(sizeof(Record) == 8, "Record is stored on flash");

inline const char* CSV_HEADER = "local_time,utc_time,elapsed_s,temp_c,status\r\n";

inline void formatTenths(char* out, size_t n, int tenths) {
  int a = tenths < 0 ? -tenths : tenths;
  snprintf(out, n, "%s%d.%d", tenths < 0 ? "-" : "", a / 10, a % 10);
}

inline void formatTime(char* out, size_t n, int64_t epoch, const char* fmt) {
  time_t t = time_t(epoch);
  struct tm tm;
  gmtime_r(&t, &tm);
  strftime(out, n, fmt, &tm);
}

// startEpoch 0 means the clock was never set during the run: times stay blank.
// tzMinutes is local time minus UTC.
inline int formatCsv(char* out, size_t n, const Record& r, uint32_t startEpoch, int tzMinutes) {
  char local[24] = "", utc[24] = "", temp[12] = "";
  if (startEpoch) {
    int64_t e = int64_t(startEpoch) + r.t;
    formatTime(utc, sizeof utc, e, "%Y-%m-%dT%H:%M:%SZ");
    formatTime(local, sizeof local, e + tzMinutes * 60, "%Y-%m-%d %H:%M:%S");
  }
  if (r.hasValue()) formatTenths(temp, sizeof temp, r.tenths);
  return snprintf(out, n, "%s,%s,%lu,%s,%s\r\n", local, utc, (unsigned long)r.t, temp,
                  statusName(Status(r.status)));
}

// Reduces a run of any length to a bounded number of chart points, keeping the
// lowest and highest reading of each group so short spikes stay visible.
class Downsampler {
 public:
  explicit Downsampler(uint32_t total, uint32_t maxPoints)
      : stride_(maxPoints ? (total + maxPoints - 1) / maxPoints : 1) {
    if (!stride_) stride_ = 1;
  }
  // Returns true when a point is ready in t/lo/hi/avg/gap.
  bool add(const Record& r) {
    if (!seen_) { first_ = r.t; sum_ = 0; n_ = 0; }
    seen_++;
    last_ = r.t;
    if (r.hasValue()) {
      if (!n_ || r.tenths < lo_) lo_ = r.tenths;
      if (!n_ || r.tenths > hi_) hi_ = r.tenths;
      sum_ += r.tenths;
      n_++;
    }
    return seen_ == stride_ && finish();
  }
  bool finish() {
    if (!seen_) return false;
    seen_ = 0;
    t = first_ + (last_ - first_) / 2;
    gap = n_ == 0;
    if (!gap) { lo = lo_; hi = hi_; avg = int(sum_ / n_); }
    return true;
  }
  uint32_t t = 0;
  int lo = 0, hi = 0, avg = 0;
  bool gap = false;

 private:
  uint32_t stride_, seen_ = 0, first_ = 0, last_ = 0, n_ = 0;
  int64_t sum_ = 0;
  int lo_ = 0, hi_ = 0;
};

inline void formatDuration(char* out, size_t n, uint32_t s) {
  if (s >= 86400)
    snprintf(out, n, "%lud %02lu:%02lu", (unsigned long)(s / 86400), (unsigned long)(s / 3600 % 24),
             (unsigned long)(s / 60 % 60));
  else
    snprintf(out, n, "%02lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60),
             (unsigned long)(s % 60));
}
