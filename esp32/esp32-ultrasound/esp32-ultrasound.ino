// Ultrasonic distance sensor, protocol 2.0 (see PROTOCOL.md)
// BLE overview: https://devzone.nordicsemi.com/guides/short-range-guides/b/bluetooth-low-energy/posts/ble-characteristics-a-beginners-tutorial
// ESP32 BLE tutorial: https://randomnerdtutorials.com/esp32-bluetooth-low-energy-ble-arduino-ide/

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <Preferences.h>

// Firmware version, reported by the ID command
#define FW_VERSION "2.0"
#define SENSOR_TYPE "ultrasonic"

// BLE UUIDs. Service and notify UUIDs unchanged from 1.x.
// generating UUIDs: https://www.uuidgenerator.net/
#define SERVICE_UUID            "8bac7fbb-9890-4fef-8e2a-05c75fabe512"
#define NOTIFY_CHARACTERISTIC   "85af4282-a704-4944-814d-5dc715d6bd67"
#define COMMAND_CHARACTERISTIC  "85af4283-a704-4944-814d-5dc715d6bd67"

const int ledPin  = 4;
const int ledPin2 = 2;
const int echoPin = 17;
const int trigPin = 18;

// HC-SR04 needs ~60 ms between pings so echoes don't overlap
#define SAMPLE_MS 60
// pulseIn timeout, ~5 m round trip. Stops a missed echo blocking for 1 s.
#define ECHO_TIMEOUT_US 30000UL

// device naming
Preferences prefs;
char devName[24];

// streaming state
bool streamingEnabled = false;
unsigned long nextSampleMs = 0;
unsigned long streamStartMs = 0;
unsigned long sampleSeq = 0;
float distanceOffset = 0.0f; // set by RESET

BLEServer* pServer = nullptr;
BLECharacteristic* pNotifyCharacteristic = nullptr;
BLECharacteristic* pCommandCharacteristic = nullptr;
bool bleConnected = false;

/**
 * One ping. Returns distance in metres, or -1 if no echo.
 */
float readDistanceM() {
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  unsigned long duration = pulseIn(echoPin, HIGH, ECHO_TIMEOUT_US);
  if (duration == 0) return -1.0f;
  return (duration * 343.0e-6f) / 2.0f; // speed of sound 343 m/s
}

/**
 * Sends one line on USB serial and, if connected, as one BLE notification
 */
void sendLine(const char* line) {
  Serial.println(line);
  if (bleConnected && pNotifyCharacteristic != nullptr) {
    pNotifyCharacteristic->setValue((uint8_t*)line, strlen(line));
    pNotifyCharacteristic->notify();
  }
}

/**
 * Handles START / STOP / RESET / ID / NAME. Shared by BLE and USB serial.
 */
void handleCommand(String cmd) {
  cmd.trim();

  if (cmd == "START") {
    streamStartMs = millis();
    nextSampleMs = streamStartMs;
    sampleSeq = 0;
    streamingEnabled = true;
    Serial.println("# START");
  }
  else if (cmd == "STOP") {
    streamingEnabled = false;
    Serial.println("# STOP");
  }
  else if (cmd == "RESET") {
    // zero distance at the current position
    float d = readDistanceM();
    if (d >= 0) distanceOffset = d;
    Serial.println("# RESET");
  }
  else if (cmd == "ID") {
    char json[96];
    snprintf(json, sizeof(json),
             "{\"type\":\"%s\",\"fw\":\"%s\",\"name\":\"%s\"}",
             SENSOR_TYPE, FW_VERSION, devName);
    sendLine(json);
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
  void onConnect(BLEServer* s) override {
    bleConnected = true;
    digitalWrite(ledPin, HIGH);
    Serial.println("# device connected");
  }
  void onDisconnect(BLEServer* s) override {
    bleConnected = false;
    streamingEnabled = false;
    digitalWrite(ledPin, LOW);
    Serial.println("# device disconnected, restarting advertising");
    s->startAdvertising();
  }
};

class CommandCallback : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    String value;
    #if defined(ARDUINO_ESP32_MAJOR_VERSION) && ARDUINO_ESP32_MAJOR_VERSION >= 2
      std::string rxData = c->getValue();
      value = String(rxData.c_str());
    #else
      value = c->getValue();
    #endif
    handleCommand(value);
  }
};

void setup() {
  pinMode(ledPin, OUTPUT);
  pinMode(ledPin2, OUTPUT);
  pinMode(trigPin, OUTPUT);
  pinMode(echoPin, INPUT);

  Serial.begin(115200);
  delay(100);

  // Read the board's name from flash. Set once with NAME.
  prefs.begin("sensor", true);
  String stored = prefs.getString("name", "US-?");
  prefs.end();
  stored.toCharArray(devName, sizeof(devName));

  Serial.println("# initializing BLE");
  BLEDevice::init(devName);
  Serial.print("# device name: ");
  Serial.println(devName);
  BLEDevice::setMTU(185);

  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  BLEService* pService = pServer->createService(SERVICE_UUID);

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

  BLEAdvertising* pAdvertising = pServer->getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->start();
  Serial.println("# BLE advertising started");

  Serial.println("# ready, send START to begin streaming");
}

void loop() {
  if (Serial.available()) {
    handleCommand(Serial.readStringUntil('\n'));
  }

  if (streamingEnabled && (long)(millis() - nextSampleMs) >= 0) {
    nextSampleMs += SAMPLE_MS;
    if ((long)(millis() - nextSampleMs) > (long)(4 * SAMPLE_MS)) {
      nextSampleMs = millis() + SAMPLE_MS;
    }

    unsigned long tMs = millis() - streamStartMs;
    float d = readDistanceM();
    if (d < 0) {
      // no echo: skip the sample, n still advances so the app sees a gap
      sampleSeq++;
      return;
    }

    char json[96];
    snprintf(json, sizeof(json),
             "{\"t\":%lu,\"n\":%lu,\"distance\":%.4f}",
             tMs, sampleSeq++, d - distanceOffset);
    sendLine(json);
  }
}
