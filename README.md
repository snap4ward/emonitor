# emonitor

Temperature logger for the ESP32-2432S028 "Cheap Yellow Display" (CYD), using a K-type
thermocouple and an [Adafruit AD8495 breakout](https://www.adafruit.com/product/1778).

- Records a reading every 20 seconds, over -20 to +120 °C. Readings outside that range are kept and marked.
- Shows the temperature, the last hour and a start/stop button on the LCD.
- Serves a web page with the same button, a chart of each run, and CSV download.
- Stores about 55 days of readings on the board. It stops when full rather than overwrite anything.
- Carries on in a new run if the power goes out while logging.

## Wiring

Power the CYD off first. CN1 and P3 are the 4-pin 1.25 mm sockets on the CYD.

| AD8495 breakout | CYD |
|---|---|
| V+ | 3V3 on CN1 |
| GND | GND on CN1 |
| OUT | IO35 on P3 |

Use **3.3 V, not 5 V**: with 5 V the output can exceed what the ESP32 pin tolerates.
Go by the labels printed on the board, because cable colors and pin order vary.

Thermocouple: with US colors, the yellow wire goes to `Ylw+` and the red one to `Red-`.
The breakout's header pins and screw terminal need soldering if that isn't already done.
A 100 nF capacitor between OUT and GND is optional and reduces noise.

## Installing the firmware

**Ready-made file, no tools needed.** In Chrome or Edge, open
[esptool-js](https://espressif.github.io/esptool-js/), connect the board by USB, and write
`firmware.factory.bin` at address `0x0`. If it can't connect, hold BOOT while you click Connect.
The USB-C socket on these boards often fails with a C-to-C cable; use an A-to-C cable or the micro-USB socket.

**From source.** Install [PlatformIO](https://platformio.org/) and run `pio run -t upload`.

To update later without losing Wi-Fi settings or calibration, write `firmware.bin` at `0x10000`
instead, or use `pio run -t upload`. Recorded readings survive either way.

## First start

1. The LCD shows a network name, `TempLogger-Setup`, and a password. Join it with a phone or laptop.
2. Open `http://192.168.4.1` and enter your Wi-Fi name and password. It must be a 2.4 GHz network.
3. The LCD then shows the logger's address on your network. `http://templogger.local` usually works too.

If your network is unreachable for 30 seconds, the setup network comes back. Logging continues meanwhile.
Anyone on your network can open the page; there is no login.

## Calibration

Do this before trusting the numbers. The AD8495 gives only 5 mV per °C and the ESP32 measures
voltage roughly, so an uncalibrated reading can be several degrees off.

On the web page, under Calibration, enter the true temperature shown by a thermometer you trust at
the same spot. Do it at two temperatures at least 20 °C apart, such as ice water and hot water.
Only later readings change; stored ones are not altered.

## If something looks wrong

| What you see | Likely cause |
|---|---|
| Screen completely dark, no backlight | The firmware is not running. Flash `firmware.factory.bin` again, making sure the address is `0x0` (esptool-js suggests a different one) |
| No sensor | V+, GND or OUT not connected |
| No probe | Thermocouple unplugged or broken |
| Temperature moves the wrong way | Thermocouple wires swapped |
| Touch does nothing | Use the BOOT button, which also starts and stops logging, or the web page |

The LCD type (ILI9341 or ST7789, which differ between CYD versions) is worked out at startup. If the
chip does not answer, ST7789 is used. The choice is printed on the serial port at 115200 baud.

## Development

Settings such as the pin, range and interval are in `src/config.h`.

- `src/core.h`: conversion, calibration, CSV and chart logic, with no hardware dependencies
- `src/logger.cpp`: sensor reading and storage
- `src/web.cpp`, `src/index.html`: Wi-Fi, web API and page
- `src/ui.h`, `src/main.cpp`: LCD and touch

Tests: `g++ -std=c++17 -Isrc test/host/core_test.cpp -o /tmp/core_test && /tmp/core_test`
