#include "logger.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <esp_timer.h>

#include <algorithm>
#include <mutex>

#include "ui.h"

// Each run is two files: /<id>.run holds the start time, /<id>.dat the Records.
namespace {
constexpr uint32_t RUN_MAGIC = 0x31474C54;  // "TLG1"
constexpr uint32_t RESERVE_BYTES = 48 * 1024;
struct RunHeader { uint32_t magic, startEpoch; };

std::recursive_mutex mux;
using Lock = std::lock_guard<std::recursive_mutex>;

LoggerState st;
SensorFilter filter;
Calibration cal;
Preferences prefs;
int64_t startUs = 0;
uint32_t nextDue = 0;     // seconds since start of the next reading to store
uint32_t startEpoch = 0;
bool fsOk = false;
int16_t trendBuf[TREND_LEN];
int trendCount = 0;

String path(uint32_t id, const char* ext) { return "/" + String(id) + ext; }
uint32_t epochNow() { return logger::clockValid() ? uint32_t(time(nullptr)) : 0; }

bool writeHeader() {
  File f = LittleFS.open(path(st.runId, ".run"), "w");
  RunHeader h{RUN_MAGIC, startEpoch};
  bool ok = f && f.write((uint8_t*)&h, sizeof h) == sizeof h;
  if (f) f.close();
  return ok;
}

void updateUsage() {
  st.totalBytes = LittleFS.totalBytes();
  st.usedBytes = LittleFS.usedBytes();
  st.storageFull = st.usedBytes + RESERVE_BYTES > st.totalBytes;
}

// Average over 100 ms: a whole number of cycles of both 50 and 60 Hz mains,
// which cancels hum picked up by the probe wires.
float readMillivolts() {
  uint32_t sum = 0;
  for (int i = 0; i < 100; i++) {
    for (int k = 0; k < 4; k++) sum += analogReadMilliVolts(PIN_SENSOR);
    vTaskDelay(1);
  }
  return sum / 400.0f;
}

void addTrend(Reading r) {
  if (trendCount == TREND_LEN) {
    memmove(trendBuf, trendBuf + 1, sizeof trendBuf - sizeof trendBuf[0]);
    trendCount--;
  }
  trendBuf[trendCount++] = hasTemp(r.status) ? r.tenths : TREND_GAP;
}

void store() {
  Record rec = Record::make(st.elapsed, st.reading);
  File f = LittleFS.open(path(st.runId, ".dat"), "a", true);
  bool ok = f && f.write((uint8_t*)&rec, sizeof rec) == sizeof rec;
  if (f) f.close();  // closing commits it, so a power cut loses nothing earlier
  st.storageError = !ok;
  if (ok) st.count++;
  updateUsage();
  if (st.storageFull) logger::stop();
}

void task(void*) {
  uint32_t nextTrend = 0;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(500));
    float mv = readMillivolts();
    Lock l(mux);
    st.reading = filter.add(mv, cal);
    int64_t now = esp_timer_get_time();
    if (now / 1000000 >= nextTrend) {
      addTrend(st.reading);
      nextTrend = now / 1000000 + LOG_INTERVAL_S;
    }
    if (!st.logging) continue;
    st.elapsed = (now - startUs) / 1000000;
    if (!startEpoch && epochNow()) {
      // The clock was set after the run began: work out when that was.
      startEpoch = epochNow() - st.elapsed;
      writeHeader();
    }
    if (st.elapsed >= nextDue) {
      nextDue = (st.elapsed / LOG_INTERVAL_S + 1) * LOG_INTERVAL_S;
      store();
    }
  }
}
}  // namespace

namespace logger {
bool clockValid() { return time(nullptr) > 1700000000; }

void begin() {
  analogSetAttenuation(ADC_11db);  // measures up to about 2.45 V

  fsOk = LittleFS.begin(true, "/littlefs", 5, "readings");  // formats on first boot
  if (fsOk) updateUsage();
  else st.storageError = true;
  prefs.begin("logger");
  Calibration saved;
  if (prefs.getBytes("cal", &saved, sizeof saved) == sizeof saved && saved.plausible()) cal = saved;
  // Carry on after a power cut, as a new run because the gap is unknown.
  if (prefs.getBool("logging", false)) start();
  xTaskCreatePinnedToCore(task, "logger", 6144, nullptr, 5, nullptr, 1);
}

LoggerState state() { Lock l(mux); return st; }

bool start() {
  Lock l(mux);
  if (st.logging) return true;
  if (!fsOk) return false;
  updateUsage();
  if (st.storageFull) return false;
  uint32_t last = prefs.getUInt("lastRun", 0);  // never reuse a deleted run's number
  for (auto& r : runs()) last = std::max(last, r.id);
  st.runId = last + 1;
  startEpoch = epochNow();
  if (!writeHeader()) {
    st.storageError = true;
    return false;
  }
  prefs.putUInt("lastRun", st.runId);
  st.storageError = false;
  st.count = st.elapsed = 0;
  startUs = esp_timer_get_time();
  nextDue = 0;
  st.logging = true;
  prefs.putBool("logging", true);
  return true;
}

void stop() {
  Lock l(mux);
  if (!st.logging) return;
  st.logging = false;
  prefs.putBool("logging", false);
}

Calibration calibration() { Lock l(mux); return cal; }

const char* calibrate(float actual) {
  Lock l(mux);
  if (!hasTemp(st.reading.status) || !filter.steady())
    return "There is no steady reading to calibrate. Check the probe and try again.";
  if (!cal.add(filter.raw(), actual))
    return "That is too far from the sensor's own reading. Check the wiring and the number.";
  prefs.putBytes("cal", &cal, sizeof cal);
  return nullptr;
}

void clearCalibration() {
  Lock l(mux);
  cal = Calibration();
  prefs.remove("cal");
}

int copyTrend(int16_t* out) {
  Lock l(mux);
  memcpy(out, trendBuf, trendCount * sizeof trendBuf[0]);
  return trendCount;
}

bool runInfo(uint32_t id, RunInfo& out) {
  Lock l(mux);
  if (!fsOk || !LittleFS.exists(path(id, ".run"))) return false;
  File f = LittleFS.open(path(id, ".run"), "r");
  RunHeader h{};
  if (!f || f.read((uint8_t*)&h, sizeof h) != sizeof h || h.magic != RUN_MAGIC) return false;
  f.close();
  out = RunInfo();
  out.id = id;
  out.startEpoch = h.startEpoch;
  out.active = st.logging && id == st.runId;
  if (LittleFS.exists(path(id, ".dat"))) {
    File d = LittleFS.open(path(id, ".dat"), "r");
    out.count = d.size() / sizeof(Record);
  }
  return true;
}

std::vector<RunInfo> runs() {
  Lock l(mux);
  std::vector<uint32_t> ids;
  if (fsOk) {
    File root = LittleFS.open("/");
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      String n = f.name();
      if (n.endsWith(".run")) ids.push_back(n.toInt());
    }
  }
  std::sort(ids.rbegin(), ids.rend());  // newest first
  std::vector<RunInfo> v;
  RunInfo i;
  for (uint32_t id : ids)
    if (runInfo(id, i)) v.push_back(i);
  return v;
}

File openRun(uint32_t id) {
  if (!LittleFS.exists(path(id, ".dat"))) return File();
  return LittleFS.open(path(id, ".dat"), "r");
}

bool removeRun(uint32_t id) {
  Lock l(mux);
  if (!LittleFS.exists(path(id, ".run")) || (st.logging && id == st.runId)) return false;
  LittleFS.remove(path(id, ".dat"));
  bool ok = LittleFS.remove(path(id, ".run"));
  updateUsage();
  return ok;
}
}  // namespace logger
