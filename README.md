# Educational Physics Equipment

Browser based data logging for custom built physics sensors. An ESP32 reads a sensor and streams measurements over Bluetooth Low Energy, a web page connects directly to the board using Web Bluetooth, plots the data, and can export it as CSV.

Built for classroom experiments. Rotational motion with a quadrature encoder, and linear motion with an ultrasonic rangefinder.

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


