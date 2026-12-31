// Reads the sensor, stores readings in flash and owns the logging state.
// All functions are safe to call from any task.
#pragma once
#include <FS.h>

#include <vector>

#include "core.h"

struct RunInfo {
  uint32_t id = 0;
  uint32_t startEpoch = 0;  // 0 = clock unknown
  uint32_t count = 0;
  bool active = false;
};

struct LoggerState {
  Reading reading;
  bool logging = false;
  bool storageFull = false, storageError = false;
  uint32_t runId = 0, count = 0, elapsed = 0;
  uint32_t usedBytes = 0, totalBytes = 0;
};

namespace logger {
void begin();
LoggerState state();
bool start();
void stop();
Calibration calibration();
// Tells the logger what the temperature at the probe really is right now.
// Returns null, or what went wrong. Affects later readings only.
const char* calibrate(float actual);
void clearCalibration();
int copyTrend(int16_t* out);  // TREND_LEN values, oldest first; returns count
std::vector<RunInfo> runs();
bool runInfo(uint32_t id, RunInfo& out);
File openRun(uint32_t id);
bool removeRun(uint32_t id);  // false if missing or active
bool clockValid();
}  // namespace logger
