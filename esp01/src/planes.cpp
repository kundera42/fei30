// Fetches the planes from a PiAware / dump1090-fa / readsb receiver on the home network.
// Everything is read in small pieces between other work, because aircraft.json is larger than the memory.
#include <ESP8266WiFi.h>
#include "box.h"

#define POLL_INTERVAL 3000
#define JOB_TIMEOUT   8000
#define RETRY_AFTER   15000

adsb_plane_t planes[PLANES_MAX];
uint8_t nplanes;
uint16_t planes_total;
const char* planes_error;
unsigned long planes_at;

enum Job { IDLE, RECEIVER, AIRCRAFT, TYPE };
static Job job = IDLE;
static WiFiClient client;
static unsigned long job_start, next_poll;
static bool in_body, http_ok;
static uint8_t head_match, head_len;
static char head[16];

static adsb_t reader;
static typedb_t db;
static bool have_position;
static char small[256];
static size_t small_len;

// Types that were looked up before, also when nothing was found
static struct { uint32_t hex; char type[5]; } cache[32];
static uint8_t cache_next;
static uint32_t lookup;
static int lookup_level;

static uint32_t hexValue(const char* s) { return strtoul(s, nullptr, 16); }

static const char* cached(uint32_t hex) {
  for (auto& c : cache) if (c.hex == hex) return c.type;
  return nullptr;
}

bool cleanReceiver(String& a) {
  a.trim();
  if (a.startsWith("http://")) a.remove(0, 7);
  while (a.endsWith("/")) a.remove(a.length() - 1);
  if (a.length() == 0) return true;
  if (a.indexOf('/') < 0) a += "/skyaware";
  if (a.length() >= sizeof(box.receiver)) return false;
  for (char c : a) if (!isAlphaNumeric(c) && !strchr(".-_:/", c)) return false;
  return true;
}

static void finish(const char* error) {
  client.stop();
  if (job == AIRCRAFT || job == RECEIVER) {
    if (error) {
      planes_error = error;
      if (!planes_at || millis() - planes_at > 20000) {
        nplanes = 0;
        planes_at = 0;
        stmSend("AX");
      }
    }
    next_poll = millis() + (error ? RETRY_AFTER : POLL_INTERVAL);
  }
  job = IDLE;
}

static void open(Job j, const char* path) {
  job = j;
  job_start = millis();
  in_body = http_ok = false;
  head_match = head_len = 0;
  small_len = 0;

  String host = box.receiver;
  int slash = host.indexOf('/');
  String base = host.substring(slash);
  host.remove(slash);
  uint16_t port = 80;
  String name = host;
  int colon = host.indexOf(':');
  if (colon >= 0) {
    port = host.substring(colon + 1).toInt();
    name = host.substring(0, colon);
  }
  client.setTimeout(1000);
  if (!client.connect(name, port)) {
    finish("The receiver does not answer");
    return;
  }
  client.printf_P(PSTR("GET %s%s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n"), base.c_str(), path, host.c_str());
}

static void openType() {
  char hex[8], path[24];
  snprintf(hex, sizeof(hex), "%06x", lookup);
  typedb_start(&db, hex, lookup_level);
  char block[8];
  strlcpy(block, hex, lookup_level + 1);
  for (char* p = block; *p; p++) *p = toupper(*p);
  snprintf(path, sizeof(path), "/db/%s.json", block);
  open(TYPE, path);
}

static void typeDone() {
  finish(nullptr);
  if (!db.found && db.next && lookup_level < 4) {
    lookup_level++;
    openType();
    return;
  }
  auto& c = cache[cache_next++ % 32];
  c.hex = lookup;
  strlcpy(c.type, db.type, sizeof(c.type));
  for (int i = 0; i < nplanes; i++) {
    if (hexValue(planes[i].hex) == lookup) strlcpy(planes[i].p.type, db.type, sizeof(planes[i].p.type));
  }
}

static void aircraftDone() {
  if (!reader.done) { finish("The list of planes was cut off"); return; }
  nplanes = reader.n;
  planes_total = reader.total;
  memcpy(planes, reader.near, sizeof(planes[0]) * nplanes);
  for (int i = 0; i < nplanes; i++) {
    const char* t = planes[i].p.type[0] ? nullptr : cached(hexValue(planes[i].hex));
    if (t) strlcpy(planes[i].p.type, t, sizeof(planes[i].p.type));
  }
  planes_at = millis();
  planes_error = nullptr;
  finish(nullptr);
  planesSend();
}

static void receiverDone() {
  small[small_len] = 0;
  have_position = json_number(small, "lat", &reader.lat) && json_number(small, "lon", &reader.lon);
  finish(have_position ? nullptr : "The receiver does not share its position");
  if (have_position) next_poll = millis();
}

static void body(char c) {
  if (job == AIRCRAFT) adsb_feed(&reader, c);
  else if (job == TYPE) typedb_feed(&db, c);
  else if (small_len < sizeof(small) - 1) small[small_len++] = c;
}

static void done() {
  if (!http_ok) {
    // A missing database file only means that the type stays unknown
    if (job == TYPE) typeDone(); else finish("There is no plane data at this address");
  }
  else if (job == AIRCRAFT) aircraftDone();
  else if (job == TYPE) typeDone();
  else receiverDone();
}

static void work() {
  uint8_t buf[256];
  unsigned long start = millis();
  while (millis() - start < 6) {
    int n = client.available();
    if (n <= 0) {
      if (!client.connected()) { done(); return; }
      break;
    }
    n = client.read(buf, min(n, (int)sizeof(buf)));
    for (int i = 0; i < n; i++) {
      char c = buf[i];
      if (in_body) { body(c); continue; }
      if (head_len < sizeof(head) - 1) {
        head[head_len++] = c;
        head[head_len] = 0;
        if (head_len == 12) http_ok = strcmp(head + 8, " 200") == 0;   // "HTTP/1.1 200"
      }
      head_match = c == '\n' ? head_match + 1 : c == '\r' ? head_match : 0;
      in_body = head_match == 2;
    }
    // Everything needed is in, so don't wait for the receiver to close the connection
    if ((job == TYPE && db.found) || (job == AIRCRAFT && reader.done) ||
        (job == RECEIVER && small_len && small[small_len - 1] == '}')) { done(); return; }
  }
  if (millis() - job_start > JOB_TIMEOUT) {
    if (job == TYPE) { memset(&db, 0, sizeof(db)); typeDone(); }
    else finish("The receiver is too slow");
  }
}

void planesSend() {
  char s[LINK_MAX];
  if (!planes_at) return;
  if (!nplanes) stmSend("A0,0");
  for (int i = 0; i < nplanes; i++) {
    link_plane(s, sizeof(s), i, nplanes, &planes[i].p);
    stmSend(s);
  }
}

void planesRestart() {
  if (job != IDLE) { client.stop(); job = IDLE; }
  have_position = false;
  nplanes = 0;
  planes_at = 0;
  planes_error = nullptr;
  next_poll = millis();
}

void planesLoop() {
  if (job != IDLE) { work(); return; }
  if (!wifi_connected || !box.receiver[0]) return;
  // Only while the planes are on the tube or somebody has the app open
  if (!(box.scene == SCENE_PLANES && stm.state == 2) && !someoneWatches()) return;

  if ((long)(millis() - next_poll) >= 0) {
    if (!have_position) {
      open(RECEIVER, "/data/receiver.json");
    } else {
      reader.range = box.range;
      adsb_start(&reader);
      open(AIRCRAFT, "/data/aircraft.json");
    }
    return;
  }
  for (int i = 0; i < nplanes; i++) {
    uint32_t hex = hexValue(planes[i].hex);
    if (!planes[i].p.type[0] && hex && !cached(hex)) {
      lookup = hex;
      lookup_level = 1;
      openType();
      return;
    }
  }
}
