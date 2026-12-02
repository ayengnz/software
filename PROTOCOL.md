# Sensor protocol (firmware 2.0)

Every sensor streams text lines to the web app over Bluetooth Low Energy (BLE) or USB serial. The same commands work on both links.

## Links

### BLE
| Item | UUID |
| --- | --- |
| Service (rotary) | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
| Notify characteristic (device to app) | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` |
| Command characteristic (app to device, write) | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` |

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
| `START` | Zero the time base and sequence number, begin streaming a sample every 50 ms. |
| `STOP` | Stop streaming. |
| `RESET` | Zero the angle and count at the current position. |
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

## Data line (ultrasonic, firmware 2.0)
`esp32-ultrasound` (BLE + USB) and `esp32-ultrasound-just-serial` (USB only). ID type `ultrasonic`, default name `US-?`.

```
{"t":120,"n":2,"distance":0.4521}
```

| Field | Meaning |
| --- | --- |
| `t` | Milliseconds since `START` |
| `n` | Sample sequence number. Skipped when no echo is received, so gaps mean missed pings |
| `distance` | Metres, minus the offset set by `RESET` (4 decimals) |

BLE: service `8bac7fbb-9890-4fef-8e2a-05c75fabe512`, notify `85af4282-a704-4944-814d-5dc715d6bd67`, command (write) `85af4283-a704-4944-814d-5dc715d6bd67`. Sample every 60 ms. 1.x sent a binary float at 9600 baud; 2.0 is text at 115200.

## Light sensor (firmware 2.0)
`esp32-sensor-light-softAP`. WiFi softAP `ESP32`, websocket `ws://192.168.4.1/ws`. ID type `light`, default name `LS-?`.
- On connect the device sends the ID line. It also answers `ID` and `NAME` sent over the websocket or USB serial.
- Data is unchanged: one plain number per message, raw ADC 0-4095, every 1 s.

## Log lines
Lines starting with `#` are status messages for people, not data. Examples: `# START`, `# STOP`, `# RESET`, `# device connected`, `# name saved: RS-2 - restarting`, `# unknown command: ID`.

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
