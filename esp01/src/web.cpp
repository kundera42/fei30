#include <ArduinoJson.h>
#include <ESP8266WiFi.h>
#include <Updater.h>
#include "box.h"
#include "page.h"   // made from web/index.html by tools/embed_page.py

unsigned long watched_at;
static String upload_error;
static bool upload_ok;
static uint32_t file_crc, want_crc;

bool someoneWatches() { return watched_at && millis() - watched_at < 10000; }

static const char* password() { return box.password[0] ? box.password : setup_pass.c_str(); }

static bool allowed() { return server.authenticate("fei30", password()); }

// Changes also need our own header. Another website can't add it, so it can't use the browser's login.
static bool allowedChange() { return allowed() && server.header("X-FEI30") == "1"; }

static bool refuse(bool ok) {
  if (!ok) server.requestAuthentication(DIGEST_AUTH, "FEI-30", F("User fei30, password on the label"));
  return !ok;
}

static void handlePage() {
  if (refuse(allowed())) return;
  server.sendHeader(F("Content-Encoding"), F("gzip"));
  server.sendHeader(F("Cache-Control"), F("no-cache"));
  server.sendHeader(F("X-Frame-Options"), F("DENY"));
  server.send_P(200, PSTR("text/html"), (PGM_P)PAGE, sizeof(PAGE));
}

static void handleState() {
  if (refuse(allowed())) return;
  watched_at = millis() | 1;
  bool alive = stm.at && millis() - stm.at < 5000;

  JsonDocument d;
  d["alive"] = alive;
  d["state"] = alive ? stm.state : 0;
  d["fault"] = stm.fault;
  d["left"] = stm.minutes_left;
  if (stm.env_ok) {
    d["temp"] = stm.temp_dc / 10.0;
    d["press"] = stm.press_pa / 100.0;
  }
  d["uptime"] = stm.uptime;
  d["reset"] = stm.reset;
  d["loader"] = stm.loader;
  d["board"] = stm.power_board;
  d["stm"] = stm.version;
  d["esp"] = FW_VERSION;
  d["rssi"] = WiFi.RSSI();
  d["heap"] = ESP.getFreeHeap();
  d["scene"] = box.scene;
  d["range"] = box.range;
  d["sleep"] = box.sleep_min;
  d["text"] = box.text;
  d["receiver"] = box.receiver;
  if (planes_error) d["planes_error"] = planes_error;
  if (planes_at) {
    d["planes_total"] = planes_total;
    JsonArray list = d["planes"].to<JsonArray>();
    for (int i = 0; i < nplanes; i++) {
      const plane_t& p = planes[i].p;
      JsonObject o = list.add<JsonObject>();
      o["call"] = p.call;
      o["type"] = p.type;
      o["airline"] = p.airline;
      o["dist"] = p.dist / 10.0;
      o["bearing"] = p.bearing;
      o["track"] = p.track;
      o["alt"] = p.alt;
      o["speed"] = p.speed;
    }
  }
  if (alive && stm.state == 2) d["tube"] = tube;

  String out;
  out.reserve(2600);
  serializeJson(d, out);
  server.sendHeader(F("Cache-Control"), F("no-store"));
  server.send(200, F("application/json"), out);
}

static void handleSet() {
  if (refuse(allowedChange())) return;
  BoxSettings n = box;
  long v;
  const char* error = nullptr;

  if (server.hasArg("scene")) {
    v = server.arg("scene").toInt();
    if (v < 0 || v >= SCENE_COUNT) error = "Unknown scene"; else n.scene = v;
  }
  if (server.hasArg("range")) {
    v = server.arg("range").toInt();
    if (v < 2 || v > 250) error = "The range is 2 to 250 nautical miles"; else n.range = v;
  }
  if (server.hasArg("sleep")) {
    v = server.arg("sleep").toInt();
    if (v < 5 || v > 720) error = "The sleep timer is 5 to 720 minutes"; else n.sleep_min = v;
  }
  if (server.hasArg("text")) {
    String t = server.arg("text");
    // '|' starts a new line
    for (char c : t) if (c != '|' && (c < ' ' || c > 'z')) error = "The tube can't show one of these characters";
    if (t.length() > TEXT_MAX) error = "The text is too long";
    strlcpy(n.text, t.c_str(), sizeof(n.text));
  }
  if (server.hasArg("receiver")) {
    String r = server.arg("receiver");
    if (!cleanReceiver(r)) error = "Enter an address such as 192.168.1.10";
    else strlcpy(n.receiver, r.c_str(), sizeof(n.receiver));
  }
  if (server.hasArg("password")) {
    String p = server.arg("password");
    if (p.length() < 8 || p.length() > 32) error = "The password has 8 to 32 characters";
    for (char c : p) if (c <= ' ' || c > '~') error = "Use letters, digits and signs without spaces";
    strlcpy(n.password, p.c_str(), sizeof(n.password));
  }
  if (error) { server.send(400, F("text/plain"), error); return; }

  bool receiver_changed = strcmp(n.receiver, box.receiver) != 0;
  if (memcmp(&n, &box, sizeof(n)) != 0) {
    box = n;
    saveBoxSettings();
    stmSendSettings();
  }
  if (receiver_changed) planesRestart();
  if (server.hasArg("on")) stmSend(server.arg("on") == "1" ? "D1" : "D0");
  server.send(200, F("text/plain"), F("ok"));
}

// ---- Updates: POST /update?chip=esp|stm&size=…&crc=… with the file as form data ----

static void handleUpload() {
  HTTPUpload& up = server.upload();
  bool esp = server.arg("chip") == "esp";

  if (up.status == UPLOAD_FILE_START) {
    upload_ok = false;
    upload_error = "";
    if (!allowedChange()) { upload_error = F("Not logged in"); return; }
    uint32_t size = strtoul(server.arg("size").c_str(), nullptr, 10);
    uint32_t crc = strtoul(server.arg("crc").c_str(), nullptr, 16);
    if (esp) {
      if (Update.isRunning()) Update.end();
      if (!Update.begin(size)) { upload_error = Update.getErrorString(); return; }
      file_crc = 0;
      want_crc = crc;
    } else if (!stmUpdateBegin(size, crc, upload_error)) {
      return;
    }
    upload_ok = true;
  } else if (up.status == UPLOAD_FILE_WRITE && upload_ok) {
    if (esp) {
      // Only a file for this chip: it starts with E9 (or 1F 8B when compressed)
      if (up.totalSize == 0 && up.buf[0] != 0xE9 && up.buf[0] != 0x1F) {
        upload_error = F("This is not a file for the WiFi processor.");
        upload_ok = false;
      } else if (Update.write(up.buf, up.currentSize) != up.currentSize) {
        upload_error = Update.getErrorString();
        upload_ok = false;
      }
      file_crc = crc32_add(file_crc, up.buf, up.currentSize);
    } else {
      upload_ok = stmUpdateWrite(up.buf, up.currentSize, upload_error);
    }
  } else if (up.status == UPLOAD_FILE_END && upload_ok) {
    if (esp && file_crc != want_crc) {
      Update.end();                    // incomplete, so this only stops it
      upload_ok = false;
      upload_error = F("The file was damaged on the way.");
    } else if (esp) {
      upload_ok = Update.end();
      if (!upload_ok) upload_error = Update.getErrorString();
    } else {
      upload_ok = stmUpdateEnd(upload_error);
    }
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    upload_ok = false;
    if (esp) Update.end();
  }
}

extern unsigned long restart_at;

static void handleUploadDone() {
  if (refuse(allowedChange())) return;
  bool ok = upload_ok;
  upload_ok = false;
  if (!ok) { server.send(400, F("text/plain"), upload_error.length() ? upload_error : String(F("No file received"))); return; }
  server.send(200, F("text/plain"), F("ok"));
  if (server.arg("chip") == "esp") restart_at = millis() + 1500;
}

void webBegin() {
  server.collectHeaders("X-FEI30");
  server.on("/app", HTTP_GET, handlePage);
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/set", HTTP_POST, handleSet);
  server.on("/update", HTTP_POST, handleUploadDone, handleUpload);
}
