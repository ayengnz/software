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
