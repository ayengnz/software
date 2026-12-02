// Ultrasonic distance sensor, USB serial only, protocol 2.0 (see PROTOCOL.md)

#include <Arduino.h>
#include <Preferences.h>

#define FW_VERSION "2.0"
#define SENSOR_TYPE "ultrasonic"

const int trigPin = 2;
const int echoPin = 16;

#define SAMPLE_MS 60
#define ECHO_TIMEOUT_US 30000UL

Preferences prefs;
char devName[24];

bool streamingEnabled = false;
unsigned long nextSampleMs = 0;
unsigned long streamStartMs = 0;
unsigned long sampleSeq = 0;
float distanceOffset = 0.0f;

float readDistanceM() {
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  unsigned long duration = pulseIn(echoPin, HIGH, ECHO_TIMEOUT_US);
  if (duration == 0) return -1.0f;
  return (duration * 343.0e-6f) / 2.0f;
}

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
    float d = readDistanceM();
    if (d >= 0) distanceOffset = d;
    Serial.println("# RESET");
  }
  else if (cmd == "ID") {
    char json[96];
    snprintf(json, sizeof(json),
             "{\"type\":\"%s\",\"fw\":\"%s\",\"name\":\"%s\"}",
             SENSOR_TYPE, FW_VERSION, devName);
    Serial.println(json);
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

void setup() {
  pinMode(trigPin, OUTPUT);
  pinMode(echoPin, INPUT);
  Serial.begin(115200);
  delay(100);

  prefs.begin("sensor", true);
  String stored = prefs.getString("name", "US-?");
  prefs.end();
  stored.toCharArray(devName, sizeof(devName));

  Serial.print("# device name: ");
  Serial.println(devName);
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
    if (d < 0) { sampleSeq++; return; }

    char json[96];
    snprintf(json, sizeof(json),
             "{\"t\":%lu,\"n\":%lu,\"distance\":%.4f}",
             tMs, sampleSeq++, d - distanceOffset);
    Serial.println(json);
  }
}
