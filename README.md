# Educational Physics Equipment

Browser based data logging for custom built physics sensors. An ESP32 reads a sensor and streams measurements over Bluetooth Low Energy, a web page connects directly to the board using Web Bluetooth, plots the data, and can export it as CSV.

Built for classroom experiments. Rotational motion with a quadrature encoder, linear motion with an ultrasonic rangefinder, and force with a load cell.

## Hardware

All sketches are for an ESP32 development board.

The rotary encoder is a 600 PPR quadrature photoelectric encoder. 2400 counts per revolution with 4× decoding.

| Encoder | ESP32 |
| --- | --- |
| A | GPIO 25 |
| B | GPIO 26 |
| VCC | 5V |
| GND | GND |

Both inputs use the internal pull ups

### Ultrasonic motion sensor

US-100 ultrasonic rangefinder in UART mode (jumper on the back fitted). The sensor does its own temperature compensation and also reports temperature. Wiring diagram: [`esp32/esp32-ultrasonic-sensor/wiring-esp32-us100.svg`](esp32/esp32-ultrasonic-sensor/wiring-esp32-us100.svg).

| US-100 | ESP32 (30-pin DevKit) |
| --- | --- |
| VCC | 3V3 |
| Trig/TX | GPIO 17 (D17, TX2) |
| Echo/RX | GPIO 16 (D16, RX2) |
| GND | GND |

Powered from 3.3 V so no level shifting is needed. If the serial monitor shows `# sensor timeout`, swap the GPIO 16 and 17 wires.

Range 0.02 to 4.5 m. Streams distance (m), velocity (m/s), acceleration (m/s²) and temperature (°C) at 20 Hz. Velocity and acceleration are least squares fits on the ESP32. See [PROTOCOL.md](PROTOCOL.md).



### Force sensor

10 kg straight-bar load cell (4 wires) with an HX711 amplifier. Sketch: [`esp32/esp32-force-sensor/esp32-force-sensor.ino`](esp32/esp32-force-sensor/esp32-force-sensor.ino). Needs the "HX711 Arduino Library" by Bogdan Necula.

| Load cell / HX711 | ESP32 |
| --- | --- |
| Load cell red / black / green / white | HX711 E+ / E- / A+ / A- |
| HX711 VCC | 3V3 |
| HX711 GND | GND |
| HX711 DT | GPIO 18 |
| HX711 SCK | GPIO 19 |

Leave HX711 B+ and B- unconnected. Range about ±100 N (pull positive, push negative). Streams every HX711 sample: 10 per second, or 80 with the module's RATE pin tied to VCC. Zero with `RESET`, calibrate once with `CAL <grams>` (saved in flash). See [PROTOCOL.md](PROTOCOL.md).
