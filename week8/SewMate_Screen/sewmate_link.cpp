// WiFi + WebSocket link to the React interface. See sewmate_link.h for the messages.
#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoHttpClient.h>
#include "arduino_secrets.h"
#include "sewing_ui.h"
#include "sewmate_link.h"

static WiFiClient wifi;
static WebSocketClient ws(wifi, SECRET_SERVER_IP, SECRET_SERVER_PORT);
static volatile bool linkUp = false;
static volatile bool sendNow = false;   // "getState" arrived: answer right away

bool network_connected() { return linkUp; }

// ---------- device -> screen ----------
static const char *modeName(run_mode_t mode) {
  return mode == RUN_RUNNING ? "running" : (mode == RUN_PAUSED ? "paused" : "idle");
}

static const char *warningJson(warning_t w) {
  if (w == WARNING_SELECT_SPEED) return "\"selectSpeed\"";
  if (w == WARNING_BATTERY_EMPTY) return "\"batteryEmpty\"";
  return "null";
}

// Same field names as the React machine state (machine.js).
// ArduinoHttpClient sends at most 128 bytes per WebSocket message, so the state
// goes out as two short messages; the screen merges whatever fields arrive.
static String stateJsonModes(const machine_t &m) {
  char buf[128];
  snprintf(buf, sizeof(buf),
           "{\"state\":{\"isOn\":%s,\"mode\":\"%s\",\"stitchPattern\":\"%s\",\"warning\":%s}}",
           m.is_on ? "true" : "false", modeName(m.mode), machine_pattern_name(m.pattern),
           warningJson(m.warning));
  return String(buf);
}

static String stateJsonValues(const machine_t &m) {
  char buf[128];
  snprintf(buf, sizeof(buf),
           "{\"state\":{\"speed\":%.3f,\"stitchSize\":%.3f,\"battery\":%d,\"patternLocked\":%lu}}",
           m.speed, m.stitch_size, m.battery, (unsigned long)m.pattern_locked);
  return String(buf);
}

static bool sameState(const machine_t &a, const machine_t &b) {
  return a.is_on == b.is_on && a.mode == b.mode && a.pattern == b.pattern &&
         a.warning == b.warning && a.battery == b.battery &&
         a.pattern_locked == b.pattern_locked &&
         fabsf(a.speed - b.speed) < 0.001f && fabsf(a.stitch_size - b.stitch_size) < 0.005f;
}

static void sendText(const String &text) {
  ws.beginMessage(TYPE_TEXT);
  ws.print(text);
  ws.endMessage();
}

// ---------- screen -> device ----------
// tiny JSON readers: enough for {"command": "...", "value": ...}
static int valueStart(const String &msg, const char *key) {
  String quoted = String("\"") + key + "\"";
  int i = msg.indexOf(quoted);
  if (i < 0) return -1;
  i = msg.indexOf(':', i + quoted.length());
  if (i < 0) return -1;
  i++;
  while (i < (int)msg.length() && msg.charAt(i) == ' ') i++;
  return i;
}

static bool jsonString(const String &msg, const char *key, String &out) {
  int i = valueStart(msg, key);
  if (i < 0 || i >= (int)msg.length() || msg.charAt(i) != '"') return false;
  int end = msg.indexOf('"', i + 1);
  if (end < 0) return false;
  out = msg.substring(i + 1, end);
  return true;
}

static bool jsonNumber(const String &msg, const char *key, float &out) {
  int i = valueStart(msg, key);
  if (i < 0 || i >= (int)msg.length()) return false;
  char c = msg.charAt(i);
  if (!(c == '-' || c == '.' || (c >= '0' && c <= '9'))) return false;
  out = msg.substring(i).toFloat();
  return true;
}

static void handleMessage(const String &msg) {
  String command;
  if (!jsonString(msg, "command", command)) return;   // not for us (e.g. our own state)

  if (command == "power") {
    sewing_power();
  } else if (command == "startPause") {
    sewing_start_pause();
  } else if (command == "setPattern") {
    String value;
    if (jsonString(msg, "value", value)) {
      pattern_t p = value == "zigzag" ? PATTERN_ZIGZAG : (value == "button" ? PATTERN_BUTTON : PATTERN_STRAIGHT);
      network_on_remote_pattern();
      sewing_set_pattern(p);
    }
  } else if (command == "setSpeed") {
    float value;
    if (jsonNumber(msg, "value", value)) sewing_set_speed(value);
  } else if (command == "setStitchSize") {
    float value;
    if (jsonNumber(msg, "value", value)) sewing_set_size(value);
  } else if (command == "getState") {
    sendNow = true;
  }
}

// ---------- the network task ----------
static void networkTask(void *arg) {
  (void)arg;
  WiFi.mode(WIFI_STA);
  WiFi.begin(SECRET_SSID, SECRET_PASS);
  Serial.println("Connecting to WiFi...");

  bool wifiReported = false;
  unsigned long lastTry = 0;
  unsigned long lastSent = 0;
  machine_t last;
  bool haveLast = false;

  for (;;) {
    // 1. WiFi (the ESP32 reconnects by itself if it drops)
    if (WiFi.status() != WL_CONNECTED) {
      linkUp = false;
      wifiReported = false;
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    if (!wifiReported) {
      wifiReported = true;
      Serial.print("WiFi connected. Device IP: ");
      Serial.println(WiFi.localIP());
    }

    // 2. the WebSocket server on the laptop, retried every 2 s
    if (!ws.connected()) {
      if (linkUp) Serial.println("Server disconnected");
      linkUp = false;
      if (millis() - lastTry > 2000) {
        lastTry = millis();
        Serial.printf("Connecting to server %s:%d...\n", SECRET_SERVER_IP, SECRET_SERVER_PORT);
        ws.begin();
      }
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (!linkUp) {
      linkUp = true;
      sendNow = true;
      Serial.println("Server connected");
    }

    // 3. commands from the screen
    while (ws.parseMessage() > 0) {
      String msg = ws.readString();
      handleMessage(msg);
    }

    // 4. the state, whenever it changes (and once a second, so the screen knows we're here)
    machine_t m;
    sewing_get_state(&m);
    if (sendNow || !haveLast || !sameState(m, last) || millis() - lastSent > 1000) {
      sendText(stateJsonModes(m));
      sendText(stateJsonValues(m));
      last = m;
      haveLast = true;
      lastSent = millis();
      sendNow = false;
    }

    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void network_start() {
  // core 1 with the Arduino loop; LVGL runs on core 0
  xTaskCreatePinnedToCore(networkTask, "network", 8192, NULL, 1, NULL, 1);
}
