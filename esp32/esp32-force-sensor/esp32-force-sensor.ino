/*
 * A&Y Engineering - Force sensor (ESP32 DevKit + HX711 + 10 kg bar load cell)
 * Protocol: see PROTOCOL.md (firmware 2.0), type "force"
 *
 * Wiring:
 *   Load cell red   -> HX711 E+      Load cell black -> HX711 E-
 *   Load cell green -> HX711 A+      Load cell white -> HX711 A-
 *   HX711 VCC -> ESP32 3V3           HX711 GND -> ESP32 GND
 *   HX711 DT  -> ESP32 GPIO18 (D18)  HX711 SCK -> ESP32 GPIO19 (D19)
 *   HX711 B+ / B- not connected.
 *
 * Library: "HX711 Arduino Library" by Bogdan Necula (Library Manager).
 *
 * Sample rate: the HX711 gives 10 samples/s, or 80 samples/s with its RATE pin
 * tied to VCC (a change on the module). Every sample is streamed as it arrives.
 *
 * RESET (zero) can be sent at any time, also while streaming: it averages the next
 * few readings in the background, so the data never pauses.
 *
 * Force is positive when the load cell is pulled. If pulling reads negative before
 * calibration, flip SWAPPED_SIGNAL_WIRES. After CAL the sign is handled anyway.
 */

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <Preferences.h>
#include "HX711.h"

#define PIN_DOUT 18
#define PIN_SCK  19

// Green and white swapped (green -> A-, white -> A+)? Set to true.
// Only affects the sign before calibration.
#define SWAPPED_SIGNAL_WIRES false

// Estimate used until the sensor is calibrated: a 10 kg cell at ~1 mV/V into the
// HX711 at gain 128 gives about 215 counts per gram. Real cells vary by +/-20 %.
#define DEFAULT_COUNTS_PER_GRAM 214.7f

#define GRAVITY 9.80665f       // N per kg
#define TARE_SAMPLES 10        // readings averaged for RESET (zero) and at boot
#define CAL_SAMPLES  20        // readings averaged for CAL

// Firmware version, reported by the ID command
#define FW_VERSION "2.0"

// BLE UUIDs (force, distinct from rotary and ultrasonic)
#define SERVICE_UUID            "2e65c672-8114-4efd-8f4f-e217cfd95b15"
#define NOTIFY_CHARACTERISTIC   "1e678eca-3f66-4e0d-9c6f-ad489c473067"
#define COMMAND_CHARACTERISTIC  "bc095a95-efb1-4037-84a3-3e71d19d703d"

HX711 hx;

// device naming and calibration (saved in flash)
Preferences prefs;
char devName[24];
float countsPerGram = DEFAULT_COUNTS_PER_GRAM;
bool calibrated = false;

long offsetCounts = 0;     // zero point (counts), set by RESET and at boot

// Zero and calibration run in the background on the next readings, so streaming
// never pauses (RESET can be sent at any time, also while recording).
int  tareLeft = 0;         // readings still to collect for a zero
long long tareSum = 0;
int  calLeft = 0;          // readings still to collect for a calibration
long long calSum = 0;
float calGrams = 0;

// streaming state (only touched in loop())
bool streamingEnabled = false;
unsigned long streamStartMs = 0;
unsigned long sampleSeq = 0;

// BLE stuff
BLEServer* pServer = nullptr;
BLECharacteristic* pNotifyCharacteristic = nullptr;
BLECharacteristic* pCommandCharacteristic = nullptr;

// Commands from BLE arrive on the BLE task. They are copied here and run in loop(),
// so the zero and calibration state is only touched from one place.
portMUX_TYPE cmdMux = portMUX_INITIALIZER_UNLOCKED;
char pendingCmd[64];
volatile bool cmdPending = false;

void notifyLine(const char* line) {
  if (pNotifyCharacteristic == nullptr) return;
  pNotifyCharacteristic->setValue((uint8_t*)line, strlen(line));
  pNotifyCharacteristic->notify();
}

void loadSettings() {
  prefs.begin("sensor", true);   // true = read-only
  String stored = prefs.getString("name", "FS-?");
  calibrated = prefs.getBool("cal", false);
  countsPerGram = prefs.getFloat("cpg", DEFAULT_COUNTS_PER_GRAM);
  prefs.end();
  stored.toCharArray(devName, sizeof(devName));
  if (!calibrated || countsPerGram == 0 || isnan(countsPerGram)) {
    calibrated = false;
    countsPerGram = SWAPPED_SIGNAL_WIRES ? -DEFAULT_COUNTS_PER_GRAM : DEFAULT_COUNTS_PER_GRAM;
  }
}

// Starts a zero (tare) over the next TARE_SAMPLES readings.
void startTare() {
  tareSum = 0;
  tareLeft = TARE_SAMPLES;
}

// Feeds one reading to a running zero or calibration.
void backgroundJobs(long raw) {
  if (tareLeft > 0) {
    tareSum += raw;
    if (--tareLeft == 0) {
      offsetCounts = (long)(tareSum / TARE_SAMPLES);
      Serial.printf("# zeroed, offset counts: %ld\n", offsetCounts);
    }
  }
  if (calLeft > 0) {
    calSum += raw;
    if (--calLeft == 0) {
      long net = (long)(calSum / CAL_SAMPLES) - offsetCounts;
      if (labs(net) < 1000) {
        Serial.println("# CAL failed: almost no change in reading. Zero with no load, then hang the mass.");
        return;
      }
      countsPerGram = (float)net / calGrams;
      calibrated = true;
      prefs.begin("sensor", false);
      prefs.putFloat("cpg", countsPerGram);
      prefs.putBool("cal", true);
      prefs.end();
      Serial.printf("# calibrated with %.1f g, counts per gram: %.4f\n", calGrams, countsPerGram);
    }
  }
}

/**
 * Handles START / STOP / RESET / CAL / NAME / ID. Shared by BLE and USB serial.
 * Always called from loop().
 */
void handleCommand(String cmd) {
  cmd.trim();

  if (cmd == "START") {
    streamStartMs = millis();
    sampleSeq = 0;
    streamingEnabled = true;
    Serial.println("# START");
  }
  else if (cmd == "STOP") {
    streamingEnabled = false;
    Serial.println("# STOP");
  }
  else if (cmd == "RESET") {
    // Zero (tare): the force right now becomes 0 N (over the next few readings)
    startTare();
    Serial.println("# RESET");
  }
  else if (cmd.startsWith("CAL")) {
    String arg = cmd.substring(3);
    arg.trim();
    if (arg == "CLEAR") {
      prefs.begin("sensor", false);
      prefs.putBool("cal", false);
      prefs.end();
      calibrated = false;
      countsPerGram = SWAPPED_SIGNAL_WIRES ? -DEFAULT_COUNTS_PER_GRAM : DEFAULT_COUNTS_PER_GRAM;
      Serial.println("# calibration cleared, using the estimate");
      return;
    }
    float grams = arg.toFloat();
    if (grams <= 0) {
      Serial.println("# CAL needs the hanging mass in grams, e.g. CAL 1000");
      return;
    }
    // Averaged over the next CAL_SAMPLES readings, after any zero in progress
    calGrams = grams;
    calSum = 0;
    calLeft = CAL_SAMPLES;
    Serial.printf("# calibrating with %.1f g, keep the mass still\n", grams);
  }
  else if (cmd == "ID") {
    // One JSON line so the web app can tell what kind of sensor this is
    char json[96];
    snprintf(json, sizeof(json),
             "{\"type\":\"force\",\"fw\":\"%s\",\"name\":\"%s\"}",
             FW_VERSION, devName);
    Serial.println(json);
    notifyLine(json);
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

// Command callback: queue the command for loop()
class CommandCallback : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *pCharacteristic) override {
    String value;

    #if defined(ARDUINO_ESP32_MAJOR_VERSION) && ARDUINO_ESP32_MAJOR_VERSION >= 2
      std::string rxData = pCharacteristic->getValue();
      value = String(rxData.c_str());
    #else
      value = pCharacteristic->getValue();
    #endif

    portENTER_CRITICAL(&cmdMux);
    size_t len = value.length();
    if (len >= sizeof(pendingCmd)) len = sizeof(pendingCmd) - 1;
    memcpy(pendingCmd, value.c_str(), len);
    pendingCmd[len] = '\0';
    cmdPending = true;
    portEXIT_CRITICAL(&cmdMux);
  }
};

void setup() {
  Serial.begin(115200);
  delay(100);

  loadSettings();
  Serial.printf("# device name: %s\n", devName);
  Serial.printf("# %s, counts per gram: %.4f\n", calibrated ? "calibrated" : "NOT calibrated (estimate)", countsPerGram);

  hx.begin(PIN_DOUT, PIN_SCK);
  if (!hx.wait_ready_timeout(2000)) {
    Serial.println("# HX711 not responding: check VCC/GND/DT/SCK wiring");
  }
  startTare();   // zero on power up (nothing should be hanging on the sensor)

  Serial.println("# initializing BLE");
  BLEDevice::init(devName);

  // Data lines are ~60 bytes; the default 23 byte MTU would truncate them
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
  Serial.println("# ready, send START to begin streaming");
}

void loop() {
  // Commands from USB serial
  if (Serial.available()) {
    handleCommand(Serial.readStringUntil('\n'));
  }

  // Commands from BLE (queued by the callback)
  if (cmdPending) {
    char buf[sizeof(pendingCmd)];
    portENTER_CRITICAL(&cmdMux);
    memcpy(buf, pendingCmd, sizeof(buf));
    cmdPending = false;
    portEXIT_CRITICAL(&cmdMux);
    handleCommand(String(buf));
  }

  // Every HX711 reading (10 or 80 per second) feeds a running zero or calibration,
  // and becomes a data line while streaming.
  if (hx.is_ready()) {
    long raw = hx.read();
    // A calibration waits until a zero in progress has finished
    if (tareLeft > 0) backgroundJobs(raw);
    else if (calLeft > 0) backgroundJobs(raw);
    if (!streamingEnabled) return;
    long net = raw - offsetCounts;
    float force = (float)net / countsPerGram / 1000.0f * GRAVITY;   // N
    unsigned long tMs = millis() - streamStartMs;

    char json[128];
    snprintf(json, sizeof(json),
             "{\"t\":%lu,\"n\":%lu,\"force\":%.4f,\"counts\":%ld,\"cal\":%d}",
             tMs, sampleSeq++, force, net, calibrated ? 1 : 0);
    notifyLine(json);
    Serial.println(json);
  }

  delay(1);
}
