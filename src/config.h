// Settings you may want to change. Everything else follows from these.
#pragma once
#include <stdint.h>

// OUT of the AD8495 board. IO35 is on socket P3 and keeps working with Wi-Fi on.
constexpr int PIN_SENSOR = 35;

// Adafruit 1778: OUT = 1.25 V + 5 mV per degree C.
constexpr float SENSOR_REF_MV = 1250.0f;
constexpr float SENSOR_MV_PER_C = 5.0f;

constexpr int PIN_BOOT_BUTTON = 0;  // the BOOT button also starts/stops logging

// Supported range. Readings outside it are still recorded, but marked.
constexpr int MIN_TEMP_C = -20;
constexpr int MAX_TEMP_C = 120;

constexpr uint32_t LOG_INTERVAL_S = 20;

// The web page is at http://<HOSTNAME>.local
constexpr const char* HOSTNAME = "templogger";
// Network the logger creates when it can't join yours.
constexpr const char* SETUP_AP_NAME = "TempLogger-Setup";
