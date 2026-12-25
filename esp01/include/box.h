#pragma once
#include <Arduino.h>
#include <ESP8266WebServer.h>
#include "adsb.h"
#include "link.h"

#define FW_VERSION "3.0"

// Settings of the web app, kept in EEPROM. The STM32 gets them again after every restart.
struct BoxSettings {
  uint8_t magic;
  uint8_t scene;
  uint8_t range;                 // nautical miles
  uint16_t sleep_min;
  char text[TEXT_MAX + 1];
  char receiver[64];             // e.g. "192.168.1.10/skyaware", empty = no receiver
  char password[33];             // empty = the setup password on the label
};
extern BoxSettings box;
void saveBoxSettings();

// The last status the STM32 sent; see docs/esp01-protocol.md
struct StmStatus {
  unsigned long at;              // millis() of the last one, 0 = never
  int state, fault, scene, range, minutes_left, temp_dc;
  long press_pa;
  bool env_ok, loader, power_board;
  unsigned long uptime;
  char version[12], reset[16];
};
extern StmStatus stm;
extern String tube;              // last picture of the tube, base64
extern String setup_pass;
extern bool wifi_connected;

// stm_link.cpp
void stmSend(const char* payload);
void stmLine(char* line);        // a line that starts with '$'
void stmLoop();
void stmSendSettings();
bool stmUpdateBegin(uint32_t size, uint32_t crc, String& error);
bool stmUpdateWrite(const uint8_t* data, size_t n, String& error);
bool stmUpdateEnd(String& error);
void serialLoop();               // main.cpp: read the serial port, handle complete lines

// planes.cpp
extern adsb_plane_t planes[PLANES_MAX];
extern uint8_t nplanes;
extern uint16_t planes_total;
extern const char* planes_error; // nullptr = fine
extern unsigned long planes_at;  // millis() of the last good list, 0 = none
void planesLoop();
void planesRestart();            // after a change of the settings
void planesSend();
bool cleanReceiver(String& address);

// web.cpp
extern ESP8266WebServer server;
extern unsigned long watched_at; // last time a browser asked for the state
void webBegin();
bool someoneWatches();
