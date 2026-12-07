/*
 * A&Y Engineering - Ultrasonic motion sensor (ESP32 30-pin + US-100)
 * Protocol: see PROTOCOL.md (firmware 2.0), type "ultrasonic"
 *
 * Wiring (US-100 in UART mode, jumper ON):
 *   US-100 VCC      -> ESP32 3V3
 *   US-100 Trig/TX  -> ESP32 GPIO17 (TX2)
 *   US-100 Echo/RX  -> ESP32 GPIO16 (RX2)
 *   US-100 GND      -> ESP32 GND   (either US-100 GND pin)
 * If the sensor never replies ("# sensor timeout"), swap the GPIO16/17 wires.
 * Wiring diagram: wiring-esp32-us100.svg
 *
 * US-100 UART: 9600 8N1
 *   send 0x55 -> 2 bytes, distance in mm (high, low), temperature compensated
 *   send 0x50 -> 1 byte, temperature = value - 45 (deg C)
 */

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <math.h>
#include <Preferences.h>

// US-100 on UART2
#define US_RX_PIN 16   // ESP32 RX2 <- US-100 Echo/RX
#define US_TX_PIN 17   // ESP32 TX2 -> US-100 Trig/TX
#define US_BAUD   9600
HardwareSerial usSerial(2);

// Valid range of the US-100 (mm)
#define MIN_MM 20
#define MAX_MM 4500

// Reply timeouts (ms). 4.5 m round trip is ~27 ms plus processing
#define DIST_TIMEOUT_MS 40
#define TEMP_TIMEOUT_MS 10

// Read temperature every N samples (20 x 50 ms = 1 s)
#define TEMP_EVERY 20

// Firmware version, reported by the ID command
#define FW_VERSION "2.0"

// BLE UUIDs (ultrasonic, distinct from rotary)
#define SERVICE_UUID            "84668c16-9bf4-4832-894d-69a409b9569c"
#define NOTIFY_CHARACTERISTIC   "28c5000a-0b04-47cd-985d-610cb7c3d068"
#define COMMAND_CHARACTERISTIC  "9a15f3e6-d92d-4421-b12f-9b98e18965fd"

// device naming
Preferences prefs;
char devName[24];

// position offset for RESET (m)
float distOffset = 0.0f;
float lastRaw = NAN;     // last valid raw distance (m)
int   tempC = -100;      // last temperature, -100 = not read yet

// start and stop boolean
volatile bool streamingEnabled = false;
// RESET arrives on the BLE task; the US-100 is only read from loop()
volatile bool resetPending = false;

// sampling cadence
#define SAMPLE_MS 50
unsigned long nextSampleMs = 0;
unsigned long streamStartMs = 0;
unsigned long sampleSeq = 0;

/* ---------------- US-100 ---------------- */

// Returns distance in mm, or -1 on timeout
int readDistanceMM() {
  while (usSerial.available()) usSerial.read();   // drop stale bytes
  usSerial.write(0x55);
  unsigned long t0 = millis();
  while (usSerial.available() < 2) {
    if (millis() - t0 > DIST_TIMEOUT_MS) return -1;
    delayMicroseconds(200);
  }
  int hi = usSerial.read();
  int lo = usSerial.read();
  return (hi << 8) | lo;
}

// Returns temperature in deg C, or -100 on timeout
int readTemperatureC() {
  while (usSerial.available()) usSerial.read();
  usSerial.write(0x50);
  unsigned long t0 = millis();
  while (usSerial.available() < 1) {
    if (millis() - t0 > TEMP_TIMEOUT_MS) return -100;
    delayMicroseconds(200);
  }
  int v = usSerial.read();
  if (v <= 1 || v >= 130) return -100;   // outside sensor range
  return v - 45;
}

/* ---------------- Least squares fits ----------------
 * Keep the last FIT_WINDOW valid samples.
 * Velocity: linear slope over the newest VEL_WINDOW samples (same as rotary).
 * Acceleration: 2c from a quadratic fit y = a + b t + c t^2 over ACC_WINDOW.
 */
#define VEL_WINDOW 5
#define ACC_WINDOW 9
#define FIT_WINDOW ACC_WINDOW

float         fitPos[FIT_WINDOW];   // m (raw, offset does not affect derivatives)
unsigned long fitMicros[FIT_WINDOW];
int fitFill = 0;
int fitHead = 0;

void fitReset() {
  fitFill = 0;
  fitHead = 0;
}

void fitPush(float pos, unsigned long tMicros) {
  fitPos[fitHead] = pos;
  fitMicros[fitHead] = tMicros;
  fitHead = (fitHead + 1) % FIT_WINDOW;
  if (fitFill < FIT_WINDOW) fitFill++;
}

// Index of the k-th of the newest n samples (k = 0 is the oldest of those n)
int fitIndex(int n, int k) {
  return (fitHead - n + k + FIT_WINDOW) % FIT_WINDOW;
}

// m/s
float velSlope() {
  int n = min(fitFill, VEL_WINDOW);
  if (n < 2) return 0.0f;
  unsigned long t0 = fitMicros[fitIndex(n, 0)];

  double sx = 0, sy = 0, sxx = 0, sxy = 0;
  for (int k = 0; k < n; k++) {
    int i = fitIndex(n, k);
    double x = (double)(fitMicros[i] - t0) / 1000000.0;
    double y = fitPos[i];
    sx += x; sy += y; sxx += x * x; sxy += x * y;
  }
  double denom = n * sxx - sx * sx;
  if (denom == 0) return 0.0f;
  return (float)((n * sxy - sx * sy) / denom);
}

// m/s^2
float accQuad() {
  int n = min(fitFill, ACC_WINDOW);
  if (n < 3) return 0.0f;

  // centre time for numerical stability
  double tm = 0;
  unsigned long t0 = fitMicros[fitIndex(n, 0)];
  for (int k = 0; k < n; k++) tm += (double)(fitMicros[fitIndex(n, k)] - t0) / 1000000.0;
  tm /= n;

  double s0 = n, s1 = 0, s2 = 0, s3 = 0, s4 = 0, y0 = 0, y1 = 0, y2 = 0;
  for (int k = 0; k < n; k++) {
    int i = fitIndex(n, k);
    double x = (double)(fitMicros[i] - t0) / 1000000.0 - tm;
    double y = fitPos[i];
    double x2 = x * x;
    s1 += x; s2 += x2; s3 += x2 * x; s4 += x2 * x2;
    y0 += y; y1 += x * y; y2 += x2 * y;
  }

  // Solve [s0 s1 s2; s1 s2 s3; s2 s3 s4] [a b c]' = [y0 y1 y2]' for c (Cramer)
  double det = s0 * (s2 * s4 - s3 * s3) - s1 * (s1 * s4 - s3 * s2) + s2 * (s1 * s3 - s2 * s2);
  if (fabs(det) < 1e-12) return 0.0f;
  double detC = s0 * (s2 * y2 - y1 * s3) - s1 * (s1 * y2 - y1 * s2) + y0 * (s1 * s3 - s2 * s2);
  return (float)(2.0 * detC / det);
}

/* ---------------- BLE ---------------- */
BLEServer* pServer = nullptr;
BLECharacteristic* pNotifyCharacteristic = nullptr;
BLECharacteristic* pCommandCharacteristic = nullptr;

/**
 * Handles START / STOP / RESET / ID / NAME. Shared by the BLE command characteristic and
 * the USB serial port so both behave identically
 */
void handleCommand(String cmd) {
  cmd.trim();

  if (cmd == "RESET") {
    // handled in loop() so only one task talks to the US-100 UART
    resetPending = true;
  }
  else if (cmd == "START") {
    fitReset();
    streamStartMs = millis();
    nextSampleMs  = streamStartMs;
    sampleSeq = 0;               // sample 0 also reads the temperature
    streamingEnabled = true;
    Serial.println("# START");
  }
  else if (cmd == "STOP") {
    streamingEnabled = false;
    Serial.println("# STOP");
  }
  else if (cmd == "ID") {
    char json[96];
    snprintf(json, sizeof(json),
             "{\"type\":\"ultrasonic\",\"fw\":\"%s\",\"name\":\"%s\"}",
             FW_VERSION, devName);
    Serial.println(json);
    if (pNotifyCharacteristic != nullptr) {
      pNotifyCharacteristic->setValue((uint8_t*)json, strlen(json));
      pNotifyCharacteristic->notify();
    }
  }
  else if (cmd.startsWith("NAME ")) {
    String n = cmd.substring(5);
    n.trim();
    if (n.length() == 0 || n.length() > 20) {
      Serial.println("# name must be 1-20 characters");
    } else {
      prefs.begin("sensor", false);
      prefs.putString("name", n);
      prefs.end();
      Serial.println("# name saved: " + n + " - restarting");
      delay(200);
      ESP.restart();
    }
  }
  else if (cmd.length() > 0) {
    Serial.print("# unknown command: ");
    Serial.println(cmd);
  }
}

class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    Serial.println("# device connected");
  }
  void onDisconnect(BLEServer* pServer) override {
    Serial.println("# device disconnected, restarting advertising");
    streamingEnabled = false;
    pServer->startAdvertising();
  }
};

class CommandCallback : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pCharacteristic) override {
    String value;

    #if defined(ARDUINO_ESP32_MAJOR_VERSION) && ARDUINO_ESP32_MAJOR_VERSION >= 2
      std::string rxData = pCharacteristic->getValue();
      value = String(rxData.c_str());
    #else
      value = pCharacteristic->getValue();
    #endif

    handleCommand(value);
  }
};

void setup() {
  Serial.begin(115200);
  delay(100);

  // US-100 UART
  usSerial.begin(US_BAUD, SERIAL_8N1, US_RX_PIN, US_TX_PIN);

  Serial.println("# initializing BLE");

  prefs.begin("sensor", true);
  String stored = prefs.getString("name", "US-?");
  prefs.end();
  stored.toCharArray(devName, sizeof(devName));

  BLEDevice::init(devName);
  Serial.print("# device name: ");
  Serial.println(devName);

  // Data line is ~110 bytes, default MTU only allows 20
  BLEDevice::setMTU(185);

  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  BLEService *pService = pServer->createService(SERVICE_UUID);

  pNotifyCharacteristic = pService->createCharacteristic(
    NOTIFY_CHARACTERISTIC,
    BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_READ
  );
  pNotifyCharacteristic->addDescriptor(new BLE2902());

  pCommandCharacteristic = pService->createCharacteristic(
    COMMAND_CHARACTERISTIC,
    BLECharacteristic::PROPERTY_WRITE
  );
  pCommandCharacteristic->setCallbacks(new CommandCallback());

  pService->start();

  BLEAdvertising *pAdvertising = pServer->getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);
  pAdvertising->setMinPreferred(0x12);
  pAdvertising->start();
  Serial.println("# BLE advertising started");

  // sensor check
  int mm = readDistanceMM();
  if (mm < 0) Serial.println("# sensor timeout - check wiring / jumper (UART mode)");
  else { Serial.print("# sensor ok, distance mm: "); Serial.println(mm); }

  Serial.println("# ready, send START to begin streaming");
}

void loop() {
  if (Serial.available()) {
    handleCommand(Serial.readStringUntil('\n'));
  }

  if (resetPending) {
    resetPending = false;
    // zero position at the current distance
    int mm = readDistanceMM();
    if (mm >= MIN_MM && mm <= MAX_MM) lastRaw = mm / 1000.0f;
    distOffset = isnan(lastRaw) ? 0.0f : lastRaw;
    Serial.println("# RESET");
  }

  if (streamingEnabled && (long)(millis() - nextSampleMs) >= 0) {
    nextSampleMs += SAMPLE_MS;
    if ((long)(millis() - nextSampleMs) > (long)(4 * SAMPLE_MS)) {
      nextSampleMs = millis() + SAMPLE_MS;
    }

    unsigned long nowMicros = micros();
    unsigned long tMs = millis() - streamStartMs;

    int mm = readDistanceMM();
    bool ok = (mm >= MIN_MM && mm <= MAX_MM);

    if (ok) {
      lastRaw = mm / 1000.0f;
      fitPush(lastRaw, nowMicros);
    } else if (mm < 0) {
      Serial.println("# sensor timeout");
    }

    // temperature once a second, after the distance read
    if (sampleSeq % TEMP_EVERY == 0) {
      int t = readTemperatureC();
      if (t != -100) tempC = t;
    }

    float raw = isnan(lastRaw) ? 0.0f : lastRaw;
    float distance = raw - distOffset;
    float velocity = velSlope();
    float acceleration = accQuad();

    // ok:0 means this sample was out of range / timed out and the last
    // valid distance is repeated
    // temp is null until the first successful temperature read
    char tempStr[8];
    if (tempC == -100) strcpy(tempStr, "null");
    else snprintf(tempStr, sizeof(tempStr), "%d", tempC);

    char json[160];
    snprintf(json, sizeof(json),
             "{\"t\":%lu,\"n\":%lu,\"distance\":%.4f,\"velocity\":%.4f,\"acceleration\":%.4f,\"raw\":%.4f,\"temp\":%s,\"ok\":%d}",
             tMs, sampleSeq++, distance, velocity, acceleration, raw, tempStr, ok ? 1 : 0);

    pNotifyCharacteristic->setValue((uint8_t*)json, strlen(json));
    pNotifyCharacteristic->notify();

    Serial.println(json);
  }

  delay(1);
}
