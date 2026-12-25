#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <EEPROM.h>
#include <ArduinoJson.h>
#include <time.h>

#include "box.h"
#include "local_time.h"

// Configuration
#define EEPROM_SIZE 1024
#define SSID_ADDR 0
#define PASS_ADDR 64
#define MAGIC_ADDR 128
#define MAGIC_VALUE 0xAA55
#define CONFIG_ADDR 256

#define TZ_ADDR 300
#define TZ_SIZE 64
#define SETUP_PASS_ADDR 364
#define SETUP_PASS_LEN 10
#define BOX_ADDR 384
#define BOX_MAGIC 0x31

// No WiFi names or passwords in this file or in the build: every module gets them at run time.

#define NTP_SERVER "pool.ntp.org"  // re-synced every hour by the SDK
#define DEFAULT_TZ "CET-1CEST,M3.5.0,M10.5.0/3"  // Netherlands, POSIX format

#define CONNECT_TIMEOUT 20000     // ms per attempt to join the stored network
#define RETRY_INTERVAL 60000      // ms between attempts while the setup network is up

#define UART_BAUD 115200

// Binary time packet format for DMA
#define SYNC_MARKER 0xAA55AA55
#pragma pack(push, 1)
struct BinaryTimePacket {
  uint32_t sync_marker;     // 0xAA55AA55
  uint32_t epoch_seconds;   // Unix timestamp
  uint32_t microseconds;    // Microseconds within current second
  uint16_t year;
  uint8_t month;
  uint8_t day;
  uint8_t hour;
  uint8_t minute;
  uint8_t second;
  uint8_t checksum;         // Simple 8-bit sum of all bytes
};
#pragma pack(pop)

// Transmission modes
enum TransmissionMode {
  MODE_JSON = 0,
  MODE_BINARY = 1,
  MODE_BOTH = 2
};

// Configuration structure
struct Config {
  uint8_t tx_mode;          // TransmissionMode
  uint16_t sync_interval;   // Sync interval in seconds
};

Config default_config = {MODE_JSON, 10};

// Global variables
String stored_ssid = "";
String stored_pass = "";
String setup_ssid = "";
String setup_pass = "";
String time_zone = DEFAULT_TZ;
bool wifi_configured = false;
bool wifi_connected = false;
bool ap_mode = false;
bool attempting = false;           // trying to join the stored network
unsigned long attempt_at = 0;      // start of the last attempt, or moment the link was lost
unsigned long restart_at = 0;      // 0 = no restart planned
unsigned long last_status_send = 0;
bool time_synced = false;
Config current_config = {MODE_JSON, 10};

ESP8266WebServer server(80);
BoxSettings box;

// Shown while the box is not on a network. The page has no secrets in it.
const char SETUP_PAGE[] PROGMEM = R"html(<!DOCTYPE html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>FEI-30 setup</title><style>
body{font:18px sans-serif;background:#111;color:#eee;max-width:22em;margin:2em auto;padding:0 1em}
label{display:block;margin:1em 0}input,select,button{font:inherit;width:100%;box-sizing:border-box;padding:.6em;margin-top:.3em}
button{background:#3c6;border:0}</style></head><body><h1>FEI-30 setup</h1><form method="post" action="/setup">
<label>WiFi name<input name="ssid" maxlength="32" required autocapitalize="none"></label>
<label>WiFi password<input name="pass" type="password" maxlength="63"></label>
<label>Time zone<select name="tz"><option value="CET-1CEST,M3.5.0,M10.5.0/3">Netherlands, Germany, France</option>
<option value="GMT0BST,M3.5.0/1,M10.5.0">United Kingdom</option>
<option value="EET-2EEST,M3.5.0/3,M10.5.0/4">Finland, Greece</option>
<option value="EST5EDT,M3.2.0,M11.1.0">US Eastern</option><option value="CST6CDT,M3.2.0,M11.1.0">US Central</option>
<option value="PST8PDT,M3.2.0,M11.1.0">US Pacific</option><option value="UTC0">UTC</option></select></label>
<button>Save</button></form></body></html>)html";

void saveWiFiCredentials(const String& ssid, const String& pass) {
  EEPROM.write(MAGIC_ADDR, MAGIC_VALUE & 0xFF);
  EEPROM.write(MAGIC_ADDR + 1, (MAGIC_VALUE >> 8) & 0xFF);

  for (int i = 0; i < 64; i++) {
    EEPROM.write(SSID_ADDR + i, i < ssid.length() ? ssid[i] : 0);
    EEPROM.write(PASS_ADDR + i, i < pass.length() ? pass[i] : 0);
  }
  EEPROM.commit();
}

bool loadWiFiCredentials() {
  int magic = EEPROM.read(MAGIC_ADDR) | (EEPROM.read(MAGIC_ADDR + 1) << 8);
  if (magic != MAGIC_VALUE) {
    return false;
  }

  char ssid[65] = {0};
  char pass[65] = {0};

  for (int i = 0; i < 64; i++) {
    ssid[i] = EEPROM.read(SSID_ADDR + i);
    pass[i] = EEPROM.read(PASS_ADDR + i);
  }

  stored_ssid = String(ssid);
  stored_pass = String(pass);

  return (stored_ssid.length() > 0);
}

bool validCredentials(const String& ssid, const String& pass) {
  // WPA2 passwords have 8 to 63 characters; empty means an open network
  return ssid.length() >= 1 && ssid.length() <= 32 &&
         (pass.length() == 0 || (pass.length() >= 8 && pass.length() <= 63));
}

bool validTimeZone(const String& tz) {
  if (tz.length() < 4 || tz.length() >= TZ_SIZE || !isAlpha(tz[0])) return false;
  for (size_t i = 0; i < tz.length(); i++) {
    if (!isAlphaNumeric(tz[i]) && !strchr("+-,./:<>", tz[i])) return false;
  }
  return true;
}

void saveTimeZone(const String& tz) {
  for (unsigned i = 0; i < TZ_SIZE; i++) {
    EEPROM.write(TZ_ADDR + i, i < tz.length() ? tz[i] : 0);
  }
  EEPROM.commit();
  time_zone = tz;
}

void loadTimeZone() {
  char tz[TZ_SIZE + 1] = {0};
  for (int i = 0; i < TZ_SIZE; i++) {
    tz[i] = EEPROM.read(TZ_ADDR + i);
  }
  if (validTimeZone(tz)) {
    time_zone = tz;
  }
}

/// @brief Setup network name and password. The password is random, made once per module, and kept in
///        EEPROM. It is only sent over the serial link, so it can be put on a label.
void loadSetupNetwork() {
  static const char chars[] = "abcdefghjkmnpqrstuvwxyz23456789";  // no 0/o, 1/i/l
  const int n = sizeof(chars) - 1;

  char ssid[16];
  snprintf(ssid, sizeof(ssid), "FEI30-%06X", ESP.getChipId());
  setup_ssid = ssid;

  char pass[SETUP_PASS_LEN + 1] = {0};
  bool valid = true;
  for (int i = 0; i < SETUP_PASS_LEN; i++) {
    pass[i] = EEPROM.read(SETUP_PASS_ADDR + i);
    valid = valid && pass[i] && strchr(chars, pass[i]);
  }

  if (!valid) {
    for (int i = 0; i < SETUP_PASS_LEN; i++) {
      pass[i] = chars[secureRandom(n)];
      EEPROM.write(SETUP_PASS_ADDR + i, pass[i]);
    }
    EEPROM.commit();
  }
  setup_pass = pass;
}

void saveConfig() {
  EEPROM.write(CONFIG_ADDR, current_config.tx_mode);
  EEPROM.write(CONFIG_ADDR + 1, current_config.sync_interval & 0xFF);
  EEPROM.write(CONFIG_ADDR + 2, (current_config.sync_interval >> 8) & 0xFF);
  EEPROM.commit();
}

void loadConfig() {
  uint8_t mode = EEPROM.read(CONFIG_ADDR);
  uint16_t interval = EEPROM.read(CONFIG_ADDR + 1) | (EEPROM.read(CONFIG_ADDR + 2) << 8);

  // Validate loaded values
  if (mode <= MODE_BOTH && interval > 0 && interval <= 3600) {
    current_config.tx_mode = mode;
    current_config.sync_interval = interval;
  } else {
    current_config = default_config;
  }
}

void saveBoxSettings() {
  EEPROM.put(BOX_ADDR, box);
  EEPROM.commit();
}

void loadBoxSettings() {
  static_assert(BOX_ADDR + sizeof(BoxSettings) <= EEPROM_SIZE, "settings don't fit");
  EEPROM.get(BOX_ADDR, box);
  box.text[TEXT_MAX] = box.receiver[sizeof(box.receiver) - 1] = box.password[sizeof(box.password) - 1] = 0;
  if (box.magic != BOX_MAGIC || box.scene >= SCENE_COUNT) {
    memset(&box, 0, sizeof(box));
    box.magic = BOX_MAGIC;
    box.range = 20;
    box.sleep_min = 120;
    strcpy(box.text, "FERRANTI|FE130");
  }
}

void sendStatus(const char* status) {
  JsonDocument doc;
  doc["status"] = status;
  serializeJson(doc, Serial);
  Serial.println();
}

void handleSetup() {
  // On the home network WiFi is only set over the setup network, which has its own password
  if (!ap_mode) {
    server.send(403, "text/plain", "Only available on the setup network.");
    return;
  }
  String ssid = server.arg("ssid");
  String pass = server.arg("pass");
  String tz = server.arg("tz");

  if (!validCredentials(ssid, pass) || !validTimeZone(tz)) {
    server.send(400, "text/plain", "Check the name and password. A WiFi password has at least 8 characters.");
    return;
  }

  saveWiFiCredentials(ssid, pass);
  saveTimeZone(tz);
  server.send(200, "text/plain", "Saved. The box now joins your WiFi. If that fails, its setup network comes back.");
  sendStatus("credentials_saved");
  restart_at = millis() + 1500;  // leaves time to send the answer
}

/// @brief Try to join the stored network, without waiting for the result
void beginStation() {
  WiFi.mode(ap_mode ? WIFI_AP_STA : WIFI_STA);
  WiFi.begin(stored_ssid.c_str(), stored_pass.c_str());
  attempting = true;
  attempt_at = millis();
}

void startAPMode() {
  WiFi.mode(wifi_configured ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(setup_ssid.c_str(), setup_pass.c_str());
  server.begin();
  ap_mode = true;

  JsonDocument doc;
  doc["status"] = "ap_mode";
  doc["ssid"] = setup_ssid;
  doc["pass"] = setup_pass;
  doc["ip"] = WiFi.softAPIP().toString();
  serializeJson(doc, Serial);
  Serial.println();
}

void stopAPMode() {
  server.stop();
  WiFi.softAPdisconnect(true);
  ap_mode = false;
}

/// @brief Keeps the WiFi link up. If the stored network can't be reached, opens the setup network and
///        keeps trying in the background, so a slow router needs no restart of the box.
void handleNetwork() {
  if (ap_mode || wifi_connected) {
    server.handleClient();
  }

  bool up = WiFi.status() == WL_CONNECTED;

  if (up) {
    if (!wifi_connected) {
      wifi_connected = true;
      attempting = false;
      if (ap_mode) stopAPMode();
      server.begin();
      MDNS.begin(setup_ssid);          // http://fei30-xxxxxx.local
      MDNS.addService("http", "tcp", 80);

      JsonDocument doc;
      doc["status"] = "connected";
      doc["ssid"] = stored_ssid;
      doc["ip"] = WiFi.localIP().toString();
      doc["rssi"] = WiFi.RSSI();
      serializeJson(doc, Serial);
      Serial.println();

      configTime(time_zone.c_str(), NTP_SERVER);
    }
    return;
  }

  if (wifi_connected) {
    server.stop();
    MDNS.end();
    // The SDK reconnects by itself; the setup network opens if that takes too long
    wifi_connected = false;
    attempting = true;
    attempt_at = millis();
    sendStatus("disconnected");
  }

  if (!wifi_configured) return;

  unsigned long elapsed = millis() - attempt_at;
  bool in_use = ap_mode && WiFi.softAPgetStationNum() > 0;

  if (attempting && (elapsed > CONNECT_TIMEOUT || in_use)) {
    // Stop scanning: it makes the setup network drop out while someone is typing
    WiFi.disconnect();
    attempting = false;
    attempt_at = millis();
    if (!ap_mode) {
      JsonDocument doc;
      doc["status"] = "connect_failed";
      doc["ssid"] = stored_ssid;
      serializeJson(doc, Serial);
      Serial.println();
      startAPMode();
    }
  } else if (!attempting && elapsed > RETRY_INTERVAL && !in_use) {
    beginStation();
  }
}

uint8_t calculateChecksum(const uint8_t* data, size_t len) {
  uint8_t sum = 0;
  for (size_t i = 0; i < len; i++) {
    sum += data[i];
  }
  return sum;
}

void sendBinaryTimeData() {
  if (!time_synced) return;

  time_t now = time(nullptr);
  struct tm* timeinfo = gmtime(&now);

  // Get microsecond precision (ESP8266 uses micros())
  unsigned long current_micros = micros();
  uint32_t microseconds = current_micros % 1000000;

  BinaryTimePacket packet;
  packet.sync_marker = SYNC_MARKER;
  packet.epoch_seconds = (uint32_t)now;
  packet.microseconds = microseconds;
  packet.year = timeinfo->tm_year + 1900;
  packet.month = timeinfo->tm_mon + 1;
  packet.day = timeinfo->tm_mday;
  packet.hour = timeinfo->tm_hour;
  packet.minute = timeinfo->tm_min;
  packet.second = timeinfo->tm_sec;

  // Calculate checksum (excluding checksum field itself)
  packet.checksum = calculateChecksum((uint8_t*)&packet, sizeof(packet) - 1);

  // Send binary packet
  Serial.write((uint8_t*)&packet, sizeof(packet));
  Serial.flush();
}

void sendJsonTimeData() {
  if (!time_synced) return;

  time_t now = time(nullptr);
  struct tm* timeinfo = gmtime(&now);

  char time_str[32];
  strftime(time_str, sizeof(time_str), "%Y-%m-%dT%H:%M:%S", timeinfo);

  JsonDocument doc;
  doc["type"] = "time";
  doc["epoch"] = now;
  doc["utc"] = time_str;
  doc["year"] = timeinfo->tm_year + 1900;
  doc["month"] = timeinfo->tm_mon + 1;
  doc["day"] = timeinfo->tm_mday;
  doc["hour"] = timeinfo->tm_hour;
  doc["minute"] = timeinfo->tm_min;
  doc["second"] = timeinfo->tm_sec;
  doc["offset"] = utcOffsetMinutes(now);  // minutes from UTC to local time

  serializeJson(doc, Serial);
  Serial.println();
}

void sendTimeData() {
  if (!time_synced) return;

  switch (current_config.tx_mode) {
    case MODE_JSON:
      sendJsonTimeData();
      break;
    case MODE_BINARY:
      sendBinaryTimeData();
      break;
    case MODE_BOTH:
      sendJsonTimeData();
      sendBinaryTimeData();
      break;
  }
}

/// @brief A JSON command, typed by a person or sent by a program on the PC
void handleCommand(const char* input)
{
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, input);

  if (error) {
    JsonDocument resp;
    resp["error"] = "invalid_json";
    resp["message"] = error.c_str();
    serializeJson(resp, Serial);
    Serial.println();
    return;
  }

  const char* cmd = doc["cmd"];

  if (cmd == nullptr) {
    JsonDocument resp;
    resp["error"] = "missing_cmd";
    serializeJson(resp, Serial);
    Serial.println();
    return;
  }

  if (strcmp(cmd, "set_wifi") == 0) {
    const char* ssid = doc["ssid"];
    const char* pass = doc["pass"];

    if (ssid && pass && !validCredentials(ssid, pass)) {
      JsonDocument resp;
      resp["error"] = "invalid_ssid_or_pass";
      serializeJson(resp, Serial);
      Serial.println();
    } else if (ssid && pass) {
      saveWiFiCredentials(String(ssid), String(pass));

      JsonDocument resp;
      resp["status"] = "credentials_saved";
      resp["action"] = "rebooting";
      serializeJson(resp, Serial);
      Serial.println();

      delay(1000);
      ESP.restart();
    } else {
      JsonDocument resp;
      resp["error"] = "missing_ssid_or_pass";
      serializeJson(resp, Serial);
      Serial.println();
    }
  }
  else if (strcmp(cmd, "set_tz") == 0) {
    const char* tz = doc["tz"];
    JsonDocument resp;
    if (tz && validTimeZone(tz)) {
      saveTimeZone(tz);
      setTZ(time_zone.c_str());
      resp["status"] = "tz_updated";
      resp["tz"] = time_zone;
    } else {
      resp["error"] = "invalid_tz";
    }
    serializeJson(resp, Serial);
    Serial.println();
  }
  else if (strcmp(cmd, "get_time") == 0) {
    sendTimeData();
  }
  else if (strcmp(cmd, "get_status") == 0) {
    JsonDocument resp;
    resp["wifi_connected"] = wifi_connected;
    resp["ap_mode"] = ap_mode;
    resp["time_synced"] = time_synced;
    if (wifi_connected) {
      resp["ip"] = WiFi.localIP().toString();
      resp["rssi"] = WiFi.RSSI();
    }
    serializeJson(resp, Serial);
    Serial.println();
  }
  else if (strcmp(cmd, "restart") == 0) {
    JsonDocument resp;
    resp["status"] = "restarting";
    serializeJson(resp, Serial);
    Serial.println();
    delay(500);
    ESP.restart();
  }
  else if (strcmp(cmd, "set_mode") == 0) {
    const char* mode_str = doc["mode"];
    if (mode_str) {
      uint8_t mode = MODE_JSON;
      if (strcmp(mode_str, "json") == 0) {
        mode = MODE_JSON;
      } else if (strcmp(mode_str, "binary") == 0) {
        mode = MODE_BINARY;
      } else if (strcmp(mode_str, "both") == 0) {
        mode = MODE_BOTH;
      } else {
        JsonDocument resp;
        resp["error"] = "invalid_mode";
        resp["valid_modes"] = "json, binary, both";
        serializeJson(resp, Serial);
        Serial.println();
        return;
      }

      current_config.tx_mode = mode;
      saveConfig();

      JsonDocument resp;
      resp["status"] = "mode_updated";
      resp["mode"] = mode_str;
      serializeJson(resp, Serial);
      Serial.println();
    } else {
      JsonDocument resp;
      resp["error"] = "missing_mode";
      serializeJson(resp, Serial);
      Serial.println();
    }
  }
  else if (strcmp(cmd, "set_interval") == 0) {
    int interval = doc["interval"];
    if (interval > 0 && interval <= 3600) {
      current_config.sync_interval = interval;
      saveConfig();

      JsonDocument resp;
      resp["status"] = "interval_updated";
      resp["interval"] = interval;
      serializeJson(resp, Serial);
      Serial.println();
    } else {
      JsonDocument resp;
      resp["error"] = "invalid_interval";
      resp["message"] = "Interval must be 1-3600 seconds";
      serializeJson(resp, Serial);
      Serial.println();
    }
  }
  else if (strcmp(cmd, "get_config") == 0) {
    JsonDocument resp;
    resp["tx_mode"] = current_config.tx_mode;
    resp["tx_mode_name"] = (current_config.tx_mode == MODE_JSON) ? "json" :
                           (current_config.tx_mode == MODE_BINARY) ? "binary" : "both";
    resp["sync_interval"] = current_config.sync_interval;
    resp["tz"] = time_zone;
    serializeJson(resp, Serial);
    Serial.println();
  }
  else {
    JsonDocument resp;
    resp["error"] = "unknown_command";
    resp["cmd"] = cmd;
    serializeJson(resp, Serial);
    Serial.println();
  }
}

/// @brief Collect the characters from the serial port into lines, without waiting for them
void serialLoop() {
  static char line[700];      // a picture of the tube is the longest
  static size_t len = 0;
  static bool bad = false;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      line[len] = 0;
      if (len && !bad) {
        if (line[0] == '$') stmLine(line);
        else if (line[0] == '{') handleCommand(line);
      }
      len = 0;
      bad = false;
    } else if (len >= sizeof(line) - 1) {
      bad = true;
    } else {
      line[len++] = c;
    }
  }
}

void setup() {
  Serial.setRxBufferSize(1024);
  Serial.begin(UART_BAUD);
  delay(100);

  EEPROM.begin(EEPROM_SIZE);

  // Load configuration
  loadConfig();

  JsonDocument doc;
  doc["status"] = "boot";
  doc["version"] = FW_VERSION;
  doc["tx_mode"] = (current_config.tx_mode == MODE_JSON) ? "json" :
                   (current_config.tx_mode == MODE_BINARY) ? "binary" : "both";
  doc["sync_interval"] = current_config.sync_interval;
  serializeJson(doc, Serial);
  Serial.println();

  WiFi.persistent(false);  // our EEPROM is the only place that holds the credentials
  loadTimeZone();
  setTZ(time_zone.c_str());
  loadSetupNetwork();
  loadBoxSettings();

  server.on("/", HTTP_GET, []() {
    if (ap_mode) {
      server.send_P(200, PSTR("text/html"), SETUP_PAGE);
    } else {
      server.sendHeader("Location", "/app");
      server.send(302);
    }
  });
  webBegin();
  server.on("/setup", HTTP_POST, handleSetup);

  wifi_configured = loadWiFiCredentials();
  if (wifi_configured) {
    beginStation();
  } else {
    startAPMode();
  }

  last_status_send = millis();
}

void loop() {
  serialLoop();
  handleNetwork();
  if (wifi_connected) MDNS.update();
  stmLoop();
  planesLoop();

  if (!time_synced && time(nullptr) > 1700000000) {
    time_synced = true;

    JsonDocument doc;
    doc["status"] = "ntp_synced";
    doc["server"] = NTP_SERVER;
    serializeJson(doc, Serial);
    Serial.println();
  }

  // Periodic time broadcast. Goes on without WiFi, so the STM32 also hears about daylight saving then.
  unsigned long sync_interval_ms = (unsigned long)current_config.sync_interval * 1000UL;
  if (time_synced && millis() - last_status_send > sync_interval_ms) {
    sendTimeData();
    last_status_send = millis();
  }

  if (restart_at && (long)(millis() - restart_at) >= 0) {
    ESP.restart();
  }

  yield();
}
