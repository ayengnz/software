# Sensor protocol (firmware 2.0)

Every sensor streams text lines to the web app over Bluetooth Low Energy (BLE) or USB serial. The same commands work on both links.

## Links

### BLE
| Item | Rotary | Ultrasonic | Force |
| --- | --- | --- | --- |
| Service | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` | `84668c16-9bf4-4832-894d-69a409b9569c` | `2e65c672-8114-4efd-8f4f-e217cfd95b15` |
| Notify characteristic (device to app) | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` | `28c5000a-0b04-47cd-985d-610cb7c3d068` | `1e678eca-3f66-4e0d-9c6f-ad489c473067` |
| Command characteristic (app to device, write) | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` | `9a15f3e6-d92d-4421-b12f-9b98e18965fd` | `bc095a95-efb1-4037-84a3-3e71d19d703d` |

- The device advertises the service UUID. The web app filters its Bluetooth picker on the known service UUIDs.
- Each notification is one whole line (about 55 bytes for data), UTF-8, with no newline. MTU is requested at 185 bytes.
- Commands are written as UTF-8 with no newline (for example `START`).
- Only data lines and the ID reply are sent over BLE. `#` log lines go to USB serial only.

### USB serial
- 115200 baud, 8N1.
- Device output is newline-terminated text lines. Commands are sent as `<command>\n`.
- Data lines, `#` log lines and the ID reply all appear here.

## Commands
| Command | Effect |
| --- | --- |
| `START` | Zero the time base and sequence number, begin streaming a sample every 50 ms (force: one per HX711 sample, 10 or 80 per second). |
| `STOP` | Stop streaming. |
| `RESET` | Rotary: zero the angle and count at the current position. Ultrasonic: no effect on the data (distance is always measured from the sensor face); replies `# RESET`. Force: zero (tare), the force now becomes 0 N. |
| `CAL <grams>` | Force only. Calibrate with a known hanging mass after zeroing with no load, for example `CAL 1000`. Saved in flash. `CAL CLEAR` goes back to the built-in estimate. |
| `NAME <1-20 chars>` | Save a new device name and restart. BLE advertises the new name after the restart. |
| `ID` | (firmware 2.0) Reply with one ID line. |

Unknown commands produce `# unknown command: <cmd>` on USB serial. Firmware before 2.0 answers `ID` this way (USB) or not at all (BLE), and the app treats that as a legacy rotary sensor.

## Data line (rotary)
One JSON object per line:

```
{"t":150,"n":3,"angle":0.0262,"angularVelocity":0.5236,"count":10}
```

| Field | Meaning |
| --- | --- |
| `t` | Milliseconds since `START` |
| `n` | Sample sequence number, starts at 0 on `START` (gaps mean dropped notifications) |
| `angle` | Radians since the last `RESET` (4 decimals) |
| `angularVelocity` | rad/s, least squares over the last 5 samples (4 decimals) |
| `count` | Encoder counts since the last `RESET` (2400 per revolution) |

## Data line (ultrasonic)
One JSON object per line, every 50 ms:

```
{"t":150,"n":3,"distance":0.4521,"velocity":0.0123,"acceleration":-0.0456,"raw":0.6521,"temp":21,"ok":1}
```

| Field | Meaning |
| --- | --- |
| `t` | Milliseconds since `START` |
| `n` | Sample sequence number, starts at 0 on `START` |
| `distance` | Metres from the sensor face (4 decimals) |
| `velocity` | m/s, least squares slope over the last 5 valid samples |
| `acceleration` | m/s², 2c from a quadratic least squares fit over the last 9 valid samples |
| `raw` | Same as `distance` (kept for older app versions) |
| `temp` | °C from the US-100, read once a second; `null` until the first read |
| `ok` | 1 when this sample is a fresh valid reading, 0 when the reading was out of range (0.02 to 4.5 m) or timed out and the last valid distance is repeated |

ID reply: `{"type":"ultrasonic","fw":"2.0","name":"US-1"}`. The default name before `NAME` is `US-?`.

## Data line (force)
One JSON object per HX711 sample (10 per second, or 80 with the module's RATE pin tied to VCC):

```
{"t":150,"n":3,"force":4.9031,"counts":107345,"cal":1}
```

| Field | Meaning |
| --- | --- |
| `t` | Milliseconds since `START` |
| `n` | Sample sequence number, starts at 0 on `START` |
| `force` | Newtons (4 decimals). Positive when the load cell is pulled, negative when pushed |
| `counts` | Load cell counts since the last zero (`RESET` or power on) |
| `cal` | 1 when the sensor has been calibrated with `CAL`, 0 while it uses the built-in estimate (about 215 counts per gram, within about 20 %) |

ID reply: `{"type":"force","fw":"2.0","name":"FS-1"}`. The default name before `NAME` is `FS-?`.

Commands sent over BLE are queued and run in `loop()`. `RESET` and `CAL` average the next readings in the background (10 and 20 readings), so streaming never pauses and `RESET` can be sent while streaming. The web app sends `START` on connect so the live reading shows straight away; its Start/Stop recording only decides which samples it keeps.

## Log lines
Lines starting with `#` are status messages for people, not data. Examples (ultrasonic adds `# sensor timeout` and `# sensor ok, distance mm: <n>`): `# START`, `# STOP`, `# RESET`, `# device connected`, `# name saved: RS-2 - restarting`, `# unknown command: ID`.

## ID reply (firmware 2.0)
```
{"type":"rotary","fw":"2.0","name":"RS-1"}
```

- `type`: sensor type string. The web app opens the view for this type. An unrecognised type shows "This sensor isn't supported yet".
- `fw`: firmware version string.
- `name`: the saved device name.
- Sent on USB serial and via the notify characteristic.

The app sends `ID` after connecting and waits 1.5 s. With no reply it falls back to: BLE device with a known service UUID is that sensor (no notice); USB assumes rotary and shows a notice asking for a firmware update.

## Adding a new sensor type
1. Pick a type string, lower case, for example `ultrasonic`.
2. Firmware:
   - Give it its own BLE service UUID (generate a new random UUID; keep notify and command characteristic UUIDs distinct from the other sensors' services). Rotary keeps the UUIDs above.
   - Use the same commands where they make sense (`START`, `STOP`, `RESET`, `NAME`, `ID`).
   - Reply to `ID` with `{"type":"<type>","fw":"<version>","name":"<name>"}` on serial and via notify.
   - Stream data as one JSON object per line with `t` (ms) and `n`, plus the sensor's own fields.
3. Web app (`src/lib/sensors` and `src/components/software`):
   - Add the type string to `SensorType` in `types.ts` and `KNOWN_SENSOR_TYPES` in `detect.ts`.
   - Add the BLE service to `SENSOR_BLE_SERVICES` in `ble.ts`.
   - Add a data parser branch in `protocol.ts` and a sample type.
   - Add a view component and register it for the type.
