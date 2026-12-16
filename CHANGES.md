# Force sensor, firmware 2.0 (esp32-force-sensor.ino)

New sketch: `esp32/esp32-force-sensor/esp32-force-sensor.ino`.

## What it does
- Same structure and protocol as the other sensors: BLE and USB serial at 115200, commands `START`, `STOP`, `RESET`, `NAME`, `ID`, one JSON line per sample, `#` log lines on USB only.
- Type string `force`, its own BLE service UUIDs (see PROTOCOL.md), default name `FS-?`.
- HX711 on GPIO 18 (DT) and 19 (SCK). Streams every sample (10 or 80 per second) as force in newtons, pull positive.
- `RESET` zeroes (tares) the force, in the background over the next 10 readings, so it works while streaming. Also zeroed at power on.
- New `CAL <grams>` command calibrates with a hanging mass and saves it in flash; `CAL CLEAR` forgets it. Until calibrated the sensor uses an estimate and reports `"cal":0`.
- BLE commands are queued and handled in `loop()`, so the HX711 is only read from one place.

## How to flash
Same steps as the rotary firmware below, opening `esp32-force-sensor.ino`, after installing the "HX711 Arduino Library" by Bogdan Necula (Library Manager). After upload, open the Serial Monitor at 115200 baud, send `NAME FS-1`, then calibrate: hang nothing and send `RESET`, hang a known mass and send `CAL <grams>`. If pulling reads negative before calibration, set `SWAPPED_SIGNAL_WIRES` to `true`.

# Ultrasonic motion sensor, firmware 2.0 (esp32-ultrasonic-sensor.ino)

New sketch: `esp32/esp32-ultrasonic-sensor/esp32-ultrasonic-sensor.ino`, with wiring diagram `wiring-esp32-us100.svg`. Replaces the older `esp32-ultrasound` and `esp32-ultrasound-just-serial` sketches (kept for reference; they use a binary float format the new app does not read).

## What it does
- Same structure and protocol as the rotary sensor firmware 2.0: BLE and USB serial at 115200, commands `START`, `STOP`, `RESET`, `NAME`, `ID`, one JSON line per sample, `#` log lines on USB only.
- Type string `ultrasonic`, its own BLE service UUIDs (see PROTOCOL.md), default name `US-?`.
- US-100 in UART mode on UART2 (GPIO 16/17) at 9600 baud: `0x55` reads distance in mm, `0x50` reads temperature.
- 20 Hz. Distance in metres, velocity and acceleration computed on the ESP32 by least squares, temperature once a second.
- Distance is always the actual distance from the sensor face. `RESET` does not change it (it only replies `# RESET`).

## How to flash
Same steps as the rotary firmware below, opening `esp32-ultrasonic-sensor.ino`. After upload, open the Serial Monitor at 115200 baud: it prints `# sensor ok, distance mm: <n>` on boot, then send `NAME US-1` to name the unit.

# Changes in firmware 2.0 (esp32-rotary-motion-sensor.ino)

Base: `esp32/esp32-rotary-motion-sensor/esp32-rotary-motion-sensor.ino` from ayengnz/software.

## What changed
- Added `#define FW_VERSION "2.0"`.
- `handleCommand` has a new `ID` command. It replies with one line, `{"type":"rotary","fw":"2.0","name":"<devName>"}`, on USB serial and through the notify characteristic.
- Updated the comment above `handleCommand`.

Nothing else changed: UUIDs, pins, sample rate, data format, other commands and log lines are identical, so the old web app and firmware 1.x keep working with each other. Firmware 1.x answers `ID` with `# unknown command: ID` on USB (and silently on BLE), which the new web app treats as a legacy rotary sensor.

## How to flash
The original repository has no flashing instructions, so these are the usual ESP32 Arduino settings. Check them against your working setup.

1. Install the Arduino IDE and the "esp32 by Espressif Systems" board package (Boards Manager). The BLE and Preferences libraries come with it.
2. Open `esp32-rotary-motion-sensor.ino`.
3. Tools menu: Board "ESP32 Dev Module" (or your board's entry), Upload Speed 921600 (use 115200 if uploads fail), Partition Scheme "Default 4MB with spiffs" (choose "Huge APP" if the sketch is too large).
4. Plug in the board by USB, pick its port under Tools > Port, and click Upload. Hold the BOOT button if the upload stalls at "Connecting...".
5. Open the Serial Monitor at 115200 baud, send `ID`, and check the reply shows `"fw":"2.0"`.

The saved device name lives in flash (Preferences), so it survives the upgrade.

## Known limitation
A device name containing a double quote or backslash would make the ID reply invalid JSON. The app then treats it as no reply and falls back to legacy detection. Avoid those characters in `NAME`.
