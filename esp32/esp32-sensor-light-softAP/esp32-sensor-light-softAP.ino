/*
  ESP32 light sensor. Runs a softAP network and broadcasts data over a websocket.
  Answers ID on websocket and USB serial so the app can pick the light view.
  Data stays one plain number per message (raw ADC 0-4095), as in 1.x.
*/

#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include <ESPmDNS.h>
#include <Preferences.h>

#define FW_VERSION "2.0"
#define SENSOR_TYPE "light"

const char* ssid = "ESP32";
const char* password = "";

const int ldrPin = 34;

Preferences prefs;
char devName[24];

AsyncWebServer server(80);         // Web server on port 80
AsyncWebSocket ws("/ws");          // WebSocket endpoint at /ws

// Static IP config for AP mode
IPAddress local_IP(192, 168, 4, 1);
IPAddress gateway(192, 168, 4, 1);
IPAddress subnet(255, 255, 255, 0);

String idJson() {
  char json[96];
  snprintf(json, sizeof(json),
           "{\"type\":\"%s\",\"fw\":\"%s\",\"name\":\"%s\"}",
           SENSOR_TYPE, FW_VERSION, devName);
  return String(json);
}

/**
 * Handles ID / NAME. Returns a reply line, or "" for none.
 */
String handleCommand(String cmd) {
  cmd.trim();
  if (cmd == "ID") {
    return idJson();
  }
  if (cmd.startsWith("NAME ")) {
    String n = cmd.substring(5);
    n.trim();
    if (n.length() == 0 || n.length() > 20) return "# name must be 1-20 characters";
    prefs.begin("sensor", false);
    prefs.putString("name", n);
    prefs.end();
    Serial.println("# name saved: " + n + " - restarting");
    delay(200);
    ESP.restart();
    return "";
  }
  if (cmd.length() > 0) return "# unknown command: " + cmd;
  return "";
}

// WebSocket event handler
void onWsEvent(AsyncWebSocket * server, AsyncWebSocketClient * client,
               AwsEventType type, void * arg, uint8_t *data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    Serial.println("# client connected");
    client->text(idJson()); // announce sensor type on connect
  }
  else if (type == WS_EVT_DISCONNECT) {
    Serial.println("# client disconnected");
  }
  else if (type == WS_EVT_DATA) {
    String msg = "";
    for (size_t i = 0; i < len; i++) {
      msg += (char)data[i];
    }
    String reply = handleCommand(msg);
    if (reply.length() > 0) client->text(reply);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(ldrPin, INPUT);

  prefs.begin("sensor", true);
  String stored = prefs.getString("name", "LS-?");
  prefs.end();
  stored.toCharArray(devName, sizeof(devName));

  // Configure AP mode with static IP
  WiFi.softAPConfig(local_IP, gateway, subnet);
  WiFi.softAP(ssid, password);

  Serial.print("# ESP32 AP IP address: ");
  Serial.println(WiFi.softAPIP());

  if (MDNS.begin("esp32")) {
    Serial.println("# mDNS started: esp32.local");
  } else {
    Serial.println("# error starting mDNS");
  }

  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.begin();
}

void loop() {
  if (Serial.available()) {
    String reply = handleCommand(Serial.readStringUntil('\n'));
    if (reply.length() > 0) Serial.println(reply);
  }

  int ldrValue = analogRead(ldrPin);
  ws.textAll(String(ldrValue));
  ws.cleanupClients();
  Serial.println(ldrValue);
  delay(1000);
}
