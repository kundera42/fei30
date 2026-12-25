#include "adsb.h"
#include <math.h>
#include <string.h>

// ---- JSON --------------------------------------------------------------------------------------

static const char *find(const char *json, const char *key)
{
    size_t n = strlen(key);
    for (const char *p = json; (p = strchr(p, '"')); p++) {
        if (strncmp(p + 1, key, n) == 0 && p[n + 1] == '"') {
            p += n + 2;
            while (*p == ' ') p++;
            if (*p != ':') continue;     // it was a value
            p++;
            while (*p == ' ') p++;
            return p;
        }
    }
    return NULL;
}

bool json_number(const char *json, const char *key, float *v)
{
    const char *p = find(json, key);
    if (!p) return false;
    bool neg = *p == '-';
    if (neg) p++;
    if (*p < '0' || *p > '9') return false;
    // An integer first: a float has too few digits for 52.123456
    int32_t whole = 0, frac = 0, scale = 1;
    while (*p >= '0' && *p <= '9' && whole < 100000000) whole = whole * 10 + (*p++ - '0');
    if (*p == '.') {
        for (p++; *p >= '0' && *p <= '9'; p++) {
            if (scale < 1000000) { frac = frac * 10 + (*p - '0'); scale *= 10; }
        }
    }
    float r = (float)whole + (float)frac / (float)scale;
    *v = neg ? -r : r;
    return true;
}

bool json_string(const char *json, const char *key, char *out, size_t size)
{
    const char *p = find(json, key);
    if (!p || *p != '"') return false;
    size_t n = 0;
    for (p++; *p && *p != '"'; p++) {
        if (*p == '\\' && p[1]) { p++; continue; }
        // Only characters that the tube and the serial link can take
        bool ok = (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z');
        if (ok && n < size - 1) out[n++] = *p;
    }
    out[n] = 0;
    return true;
}

// ---- aircraft.json -----------------------------------------------------------------------------

void adsb_start(adsb_t *a)
{
    a->n = 0;
    a->total = 0;
    a->done = false;
    a->depth = 0;
    a->in_string = a->escaped = a->too_long = false;
    a->len = 0;
}

static void aircraft(adsb_t *a)
{
    float lat, lon, v;
    adsb_plane_t e;
    memset(&e, 0, sizeof(e));
    a->total++;

    if (!json_number(a->obj, "lat", &lat) || !json_number(a->obj, "lon", &lon)) return;
    if (json_number(a->obj, "seen_pos", &v) && v > 30) return;
    if (!json_number(a->obj, "alt_baro", &v)) {
        char s[8];
        if (json_string(a->obj, "alt_baro", s, sizeof(s))) return;   // "ground"
        if (!json_number(a->obj, "alt_geom", &v)) v = 0;
    }
    e.p.alt = (int32_t)v;

    // A flat earth is good to about 0.1 NM at the ranges a receiver has
    const float rad = 0.01745329f;
    float dx = lon - a->lon;
    if (dx > 180) dx -= 360;
    if (dx < -180) dx += 360;
    dx *= 60 * cosf((lat + a->lat) / 2 * rad);
    float dy = (lat - a->lat) * 60;
    float dist = sqrtf(dx * dx + dy * dy);
    if (dist > a->range) return;
    int bearing = (int)(atan2f(dx, dy) / rad + 360.5f) % 360;

    e.p.dist = (uint16_t)(dist * 10 + 0.5f);
    e.p.bearing = (uint16_t)bearing;
    e.p.track = json_number(a->obj, "track", &v) ? (uint16_t)((int)(v + 0.5f) % 360) : 999;
    e.p.speed = json_number(a->obj, "gs", &v) && v < 5000 ? (uint16_t)v : 0;
    json_string(a->obj, "hex", e.hex, sizeof(e.hex));
    json_string(a->obj, "flight", e.p.call, sizeof(e.p.call));
    json_string(a->obj, "t", e.p.type, sizeof(e.p.type));       // readsb with a database has it
    airline_name(e.p.call, e.p.airline, sizeof(e.p.airline));

    int i = a->n;
    while (i > 0 && a->near[i - 1].p.dist > e.p.dist) i--;
    if (i == PLANES_MAX) return;
    int last = a->n < PLANES_MAX ? a->n++ : PLANES_MAX - 1;
    memmove(&a->near[i + 1], &a->near[i], sizeof(e) * (size_t)(last - i));
    a->near[i] = e;
}

// The file is {"now":…,"aircraft":[{…},{…}]}: every aircraft is an object at the third level
void adsb_feed(adsb_t *a, char c)
{
    if (a->depth >= 3) {
        if (a->len < ADSB_OBJECT_MAX) a->obj[a->len++] = c;
        else a->too_long = true;
    }
    if (a->in_string) {
        if (a->escaped) a->escaped = false;
        else if (c == '\\') a->escaped = true;
        else if (c == '"') a->in_string = false;
        return;
    }
    switch (c) {
    case '"':
        a->in_string = true;
        break;
    case '{':
    case '[':
        if (a->depth < 100) a->depth++;
        if (a->depth == 3) { a->len = 0; a->too_long = false; }
        break;
    case '}':
    case ']':
        if (a->depth == 3 && !a->too_long) {
            a->obj[a->len] = 0;
            aircraft(a);
        }
        if (a->depth > 0 && --a->depth == 0) a->done = true;
        break;
    default:
        break;
    }
}

// ---- Aircraft types ----------------------------------------------------------------------------

static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

void typedb_start(typedb_t *d, const char *hex, int level)
{
    memset(d, 0, sizeof(*d));
    size_t n = strlen(hex);
    if (n != 6 || level < 1 || level > 5) return;
    for (int i = level; i < 6; i++) d->key[i - level] = upper(hex[i]);
    for (int i = 0; i <= level; i++) d->child[i] = upper(hex[i]);
}

// {"0D6":{"r":"PH-EXA","t":"E190"},…,"children":["48","4B"]}
void typedb_feed(typedb_t *d, char c)
{
    if (d->found) return;
    if (d->in_string) {
        if (c != '"') {
            if (d->len < sizeof(d->word) - 1) d->word[d->len++] = c;
            return;
        }
        d->in_string = false;
        d->word[d->len] = 0;
        if (d->depth == 1) {
            d->match = strcmp(d->word, d->key) == 0;
        } else if (d->depth == 3) {
            if (strcmp(d->word, d->child) == 0) d->next = true;
        } else if (d->depth == 2 && d->match) {
            if (!d->field[0]) {                       // name of a field
                strncpy(d->field, d->word, sizeof(d->field) - 1);
            } else {
                if (strcmp(d->field, "t") == 0) strncpy(d->type, d->word, sizeof(d->type) - 1);
                d->field[0] = 0;
            }
        }
        return;
    }
    if (c == '"') {
        d->in_string = true;
        d->len = 0;
    } else if (c == '{') {
        d->depth++;
        memset(d->field, 0, sizeof(d->field));
    } else if (c == '[') {
        d->depth = 3;
    } else if (c == ']') {
        d->depth = 1;
    } else if (c == '}') {
        if (d->depth == 2 && d->match) d->found = true;
        d->depth--;
    }
}

// ---- Airlines ----------------------------------------------------------------------------------

#ifdef ARDUINO
#include <pgmspace.h>
#else
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t *)(p))
#endif

// ICAO code and a name of at most 14 characters
static const char airlines[] PROGMEM =
    "AAL AMERICAN;ABW AIRBRIDGE;ACA AIR CANADA;AEA AIR EUROPA;AEE AEGEAN;AFL AEROFLOT;AFR AIR FRANCE;"
    "AIC AIR INDIA;ANA ALL NIPPON;ASL AIR SERBIA;AUA AUSTRIAN;BAW BRITISH AIRW;"
    "BCS EUROPEAN AIR;BEL BRUSSELS;BOX AEROLOGIC;BTI AIR BALTIC;CAL CHINA AIRLINES;CCA AIR CHINA;"
    "CES CHINA EASTERN;CFE BA CITYFLYER;CFG CONDOR;CKS KALITTA;CLX CARGOLUX;CPA CATHAY PACIF;"
    "CSN CHINA SOUTHERN;CTN CROATIA;DAL DELTA;DHK DHL AIR;DLH LUFTHANSA;EIN AER LINGUS;EJU EASYJET EUROPE;"
    "ELY EL AL;ETD ETIHAD;ETH ETHIOPIAN;EVA EVA AIR;EWG EUROWINGS;EXS JET2;EZS EASYJET SWISS;EZY EASYJET;"
    "FDX FEDEX;FIN FINNAIR;GEC LH CARGO;GFA GULF AIR;GTI ATLAS AIR;IBE IBERIA;IBS IBERIA EXPRESS;"
    "ICE ICELANDAIR;ITY ITA AIRWAYS;JAL JAPAN AIRLINES;KAC KUWAIT;KAL KOREAN AIR;KLM KLM;LGL LUXAIR;"
    "LOT LOT POLISH;MPH MARTINAIR;MSR EGYPTAIR;NAX NORWEGIAN;NJE NETJETS;NOZ NORWEGIAN;NSZ NORWEGIAN;"
    "PGT PEGASUS;PIA PAKISTAN INTL;QTR QATAR;RAM AIR MAROC;RJA R JORDANIAN;ROT TAROM;RYR RYANAIR;"
    "SAS SAS;SIA SINGAPORE;SVA SAUDIA;SWR SWISS;TAP TAP PORTUGAL;TAR TUNISAIR;TAY ASL BELGIUM;TFL TUI FLY NL;"
    "THA THAI AIRWAYS;THY TURKISH;TKJ AJET;TOM TUI AIRWAYS;TRA TRANSAVIA;TUI TUIFLY;TVF TRANSAVIA FR;"
    "UAE EMIRATES;UAL UNITED;UPS UPS;VIR VIRGIN;VLG VUELING;WIF WIDEROE;WMT WIZZ AIR MALTA;"
    "WUK WIZZ AIR UK;WZZ WIZZ AIR;";

void airline_name(const char *call, char *out, size_t size)
{
    out[0] = 0;
    // Airline flights: three letters, then a digit. Others use their registration.
    for (int i = 0; i < 3; i++) {
        if (call[i] < 'A' || call[i] > 'Z') return;
    }
    if (call[3] < '0' || call[3] > '9') return;

    for (const char *p = airlines; pgm_read_byte(p);) {
        bool hit = true;
        for (int i = 0; i < 3; i++) hit = hit && (char)pgm_read_byte(p + i) == call[i];
        size_t n = 0;
        char c;
        for (p += 4; (c = (char)pgm_read_byte(p)) != ';'; p++) {
            if (hit && n < size - 1) out[n++] = c;
        }
        p++;
        if (hit) {
            out[n] = 0;
            return;
        }
    }
}
