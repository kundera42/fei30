#include "box.h"

StmStatus stm;
String tube;
static char update_reply[24];

void stmSend(const char* payload) {
  char line[LINK_MAX];
  size_t n = link_wrap(line, sizeof(line), payload);
  if (n) Serial.write((const uint8_t*)line, n);
}

void stmSendSettings() {
  char s[TEXT_MAX + 2];
  snprintf(s, sizeof(s), "V%u", box.scene);      stmSend(s);
  snprintf(s, sizeof(s), "R%u", box.range);      stmSend(s);
  snprintf(s, sizeof(s), "L%u", box.sleep_min);  stmSend(s);
  snprintf(s, sizeof(s), "T%s", box.text);       stmSend(s);
}

// S<state>,<fault>,<scene>,<range>,<minutes left>,<temp>,<pressure>,<uptime>,<loader>,<board>,<version>,<reset>
static void status(char* p) {
  char* f[12];
  int n = 0;
  for (char* q = p; q && n < 12; n++) {
    f[n] = q;
    if ((q = strchr(q, ','))) *q++ = 0;
  }
  if (n < 12) return;

  unsigned long uptime = strtoul(f[7], nullptr, 10);
  bool restarted = !stm.at || uptime < stm.uptime;
  stm.state = atoi(f[0]);
  stm.fault = atoi(f[1]);
  stm.scene = atoi(f[2]);
  stm.range = atoi(f[3]);
  stm.minutes_left = atoi(f[4]);
  stm.env_ok = f[5][0] != 0;
  stm.temp_dc = atoi(f[5]);
  stm.press_pa = atol(f[6]);
  stm.uptime = uptime;
  stm.loader = f[8][0] == '1';
  stm.power_board = f[9][0] == '1';
  strlcpy(stm.version, f[10], sizeof(stm.version));
  strlcpy(stm.reset, f[11], sizeof(stm.reset));
  stm.at = millis();

  // After a restart, or when a command got lost
  if (restarted || stm.scene != box.scene || stm.range != box.range) {
    stmSendSettings();
    planesSend();
  }
}

void stmLine(char* line) {
  char* p = link_check(line);
  if (!p) return;
  if (p[0] == 'S') status(p + 1);
  else if (p[0] == 'F') tube = p + 1;
  else if (p[0] == 'U') strlcpy(update_reply, p, sizeof(update_reply));
}

void stmLoop() {
  static unsigned long last;
  if (someoneWatches() && millis() - last > 2000) {
    last = millis();
    stmSend("W");
  }
}

// ---- Update of the STM32 ----

// Send a command until the expected answer comes. Blocks, but the network keeps running.
static bool ask(const char* cmd, const char* expect, unsigned long timeout, String& error) {
  unsigned long start = millis();
  while (millis() - start < timeout) {
    update_reply[0] = 0;
    stmSend(cmd);
    // Erasing takes about 1.3 s; a repeated "begin" would start it again
    unsigned long wait = cmd[1] == 'B' ? 5000 : 400;
    for (unsigned long t = millis(); millis() - t < wait;) {
      serialLoop();
      if (strcmp(update_reply, expect) == 0) return true;
      if (update_reply[0] == 'U' && update_reply[1] == 'X') {
        error = String(F("The display processor refused the file: ")) + (update_reply + 2);
        return false;
      }
      yield();
    }
  }
  error = F("The display processor did not answer.");
  return false;
}

static uint32_t up_size, up_at;
static uint8_t up_buf[128];
static size_t up_n;

bool stmUpdateBegin(uint32_t size, uint32_t crc, String& error) {
  if (!stm.at || millis() - stm.at > 5000) { error = F("The display processor does not answer."); return false; }
  if (!stm.loader) { error = F("Install the version with the loader over USB first."); return false; }
  up_size = size;
  up_at = up_n = 0;
  stmSend("D0");
  delay(100);
  char cmd[32];
  snprintf(cmd, sizeof(cmd), "UB%u,%08x", size, crc);
  return ask(cmd, "UR0", 15000, error);
}

static bool flush(String& error) {
  char cmd[LINK_MAX], expect[16];
  int k = snprintf(cmd, sizeof(cmd), "UD%u,", up_at);
  base64_encode(cmd + k, up_buf, up_n);
  up_at += up_n;
  up_n = 0;
  snprintf(expect, sizeof(expect), "UR%u", up_at);
  return ask(cmd, expect, 4000, error);
}

bool stmUpdateWrite(const uint8_t* data, size_t n, String& error) {
  while (n--) {
    up_buf[up_n++] = *data++;
    if ((up_n == sizeof(up_buf) || up_at + up_n == up_size) && !flush(error)) return false;
  }
  return true;
}

bool stmUpdateEnd(String& error) {
  if (up_at != up_size) { error = F("The file did not arrive completely."); return false; }
  return ask("UE", "UI", 4000, error);
}
