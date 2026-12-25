#include "scenes.h"
#include <string.h>

// ---- Drawing -----------------------------------------------------------------------------------

#define OUTER_RADIUS 85
#define OUTER_RUN    4     // times 0.2 ms: stays under the 1 ms limit for full deflection
#define TEXT_PITCH   12

static void put_raw(frame_t *f, uint8_t code, int x, int y)
{
    if (f->n < FRAME_MAX) {
        f->g[f->n++] = (glyph_t){code, (int8_t)x, (int8_t)y};
    }
}

static void put(frame_t *f, uint8_t code, int x, int y)
{
    if (x < -127 || x > 127 || y < -127 || y > 127) {
        return;
    }
    if (x * x + y * y > OUTER_RADIUS * OUTER_RADIUS) {
        if (f->outer == OUTER_RUN) {
            put_raw(f, TUBE_BLANK, 0, 0);  // let the deflection amplifiers rest
            f->outer = 0;
        }
        f->outer++;
    } else {
        f->outer = 0;
    }
    put_raw(f, code, x, y);
}

static void text_at(frame_t *f, const char *s, int x, int y)
{
    for (; *s; s++, x += TEXT_PITCH) {
        if (*s > ' ' && *s <= 'z') {
            put(f, (uint8_t)*s, x, y);
        }
    }
}

static void text_centre(frame_t *f, const char *s, int y)
{
    text_at(f, s, -((int)strlen(s) - 1) * TEXT_PITCH / 2, y);
}

// sin() in 1/16384, without a maths library
static int sine(int deg)
{
    static const int16_t quarter[19] = {     // every 5 degrees
        0, 1428, 2845, 4240, 5604, 6924, 8192, 9397, 10531, 11585,
        12551, 13421, 14189, 14849, 15396, 15826, 16135, 16322, 16384};
    deg %= 360;
    if (deg < 0) deg += 360;
    int sign = deg >= 180 ? -1 : 1;
    deg %= 180;
    if (deg > 90) deg = 180 - deg;
    int i = deg / 5;
    int v = quarter[i];
    if (deg % 5) v += (quarter[i + 1] - v) * (deg % 5) / 5;
    return sign * v;
}

static int scaled(int r, int s) { int v = r * s; return (v + (v < 0 ? -8192 : 8192)) / 16384; }

// Compass angles: 0 = up, clockwise
static int px(int deg, int r) { return scaled(r, sine(deg)); }
static int py(int deg, int r) { return scaled(r, sine(deg + 90)); }

static void ring(frame_t *f, int cy, int r, int step)
{
    for (int a = 0; a < 360; a += step) {
        put(f, TUBE_DOT, px(a, r), cy + py(a, r));
    }
}

static void hand(frame_t *f, int cy, int deg, int from, int to, int step)
{
    for (int r = from; r <= to; r += step) {
        put(f, TUBE_DOT, px(deg, r), cy + py(deg, r));
    }
}

// Small replacements for snprintf, which costs several KB
static char *add_text(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }

static char *add_num(char *p, long v, int digits)
{
    char t[12];
    int n = 0;
    if (v < 0) { *p++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v || n < digits);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}

static char *add_tenths(char *p, long v)
{
    if (v < 0) { *p++ = '-'; v = -v; }
    p = add_num(p, v / 10, 1);
    *p++ = '.';
    return add_num(p, v % 10, 1);
}

// ---- Clocks ------------------------------------------------------------------------------------

static void clock_face(const scene_in_t *in, frame_t *f)
{
    for (int h = 1; h <= 12; h++) {
        char s[3];
        add_num(s, h, 1);
        text_at(f, s, px(h * 30, 100) - (h > 9 ? TEXT_PITCH / 2 : 0), py(h * 30, 100));
    }
    if (in->time_ok) {
        hand(f, 0, in->minute * 6, 5, 80, 5);
        hand(f, 0, in->hour % 12 * 30 + in->minute / 2, 5, 50, 5);
        put(f, TUBE_DOT, px(in->second * 6, 86), py(in->second * 6, 86));
    }
    put(f, TUBE_CENTRE, 0, 0);
}

// Large digits built from line characters of the display. 0x0a and 0x20 are empty.
static const uint8_t digits[10][6][3] = {
    {{0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x9d}, {0x9c, 0x0a, 0x9d}, {0x9c, 0x0a, 0x9d}, {0x9c, 0x0a, 0x9d}, {0xa9, 0x9a, 0xaa}},
    {{0x20, 0xd9, 0x20}, {0x9a, 0x95, 0x20}, {0x20, 0x95, 0x20}, {0x20, 0x95, 0x20}, {0x20, 0x95, 0x20}, {0x20, 0x9a, 0x20}},
    {{0xaa, 0x9b, 0xa9}, {0x20, 0x0a, 0x9d}, {0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x20}, {0x9c, 0x0a, 0x20}, {0xa0, 0xa1, 0xa2}},
    {{0xaa, 0x9b, 0xa9}, {0x20, 0x0a, 0x9d}, {0xaa, 0x9b, 0xa9}, {0x20, 0x0a, 0x9d}, {0x20, 0x0a, 0x9d}, {0xa0, 0xa1, 0xa2}},
    {{0x20, 0x20, 0x20}, {0x9c, 0x0a, 0x9d}, {0xaa, 0x9b, 0xa9}, {0x20, 0x0a, 0x9d}, {0x20, 0x0a, 0x9d}, {0x20, 0x20, 0x20}},
    {{0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x0a}, {0x9c, 0x96, 0x0a}, {0x0a, 0x0a, 0x9d}, {0x0a, 0x0a, 0x9d}, {0xa9, 0x9a, 0xaa}},
    {{0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x20}, {0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x9d}, {0x9c, 0x0a, 0x9d}, {0xa0, 0xa1, 0xa2}},
    {{0xaa, 0x9b, 0xa9}, {0x20, 0x0a, 0x9d}, {0x20, 0x0a, 0x9d}, {0x20, 0x0a, 0x9d}, {0x20, 0x0a, 0x9d}, {0x20, 0x20, 0x20}},
    {{0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x9d}, {0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x9d}, {0x9c, 0x0a, 0x9d}, {0xa0, 0xa1, 0xa2}},
    {{0xaa, 0x9b, 0xa9}, {0x9c, 0x0a, 0x9d}, {0x9c, 0x96, 0x9d}, {0x0a, 0x0a, 0x9d}, {0x0a, 0x0a, 0x9d}, {0xa9, 0x9a, 0xaa}},
};

static void digital(const scene_in_t *in, frame_t *f)
{
    static const int8_t left[4] = {-80, -40, 27, 67};
    if (!in->time_ok) {
        text_centre(f, "WAITING", 8);
        text_centre(f, "FOR TIME", -8);
        return;
    }
    const uint8_t d[4] = {in->hour / 10, in->hour % 10, in->minute / 10, in->minute % 10};
    for (int row = 0; row < 6; row++) {
        for (int k = 0; k < 4; k++) {
            for (int col = 0; col < 3; col++) {
                uint8_t c = digits[d[k]][row][col];
                if (c != 0x20 && c != 0x0a) put(f, c, left[k] + col * 10, 30 - row * 10);
            }
        }
    }
    if (in->second % 2 == 0) {
        put(f, 0xec, 5, 20);
        put(f, 0xee, 5, -10);
    }
}

// ---- Radar warning demo ------------------------------------------------------------------------

static void threats(const scene_in_t *in, frame_t *f)
{
    // Symbol, start bearing, degrees per minute, radius it moves between, period in seconds
    static const struct { char s[3]; int16_t a, turn; uint8_t near_r, far_r, period; } t[] = {
        {"29", 40, 20, 45, 95, 40}, {"6", 130, 0, 60, 60, 60}, {"8", 205, 0, 88, 88, 60},
        {"F4", 300, -35, 35, 80, 28}, {"A", 340, 0, 72, 72, 60}};
    ring(f, 0, 30, 45);
    ring(f, 0, 105, 15);
    put(f, '+', 0, 0);

    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        uint32_t s10 = in->ms / 100 % 36000;     // tenths of a second, repeats every hour
        uint32_t phase = s10 % (t[i].period * 10u) * 360 / (t[i].period * 10u);
        int r = t[i].near_r + (t[i].far_r - t[i].near_r) * (16384 + sine((int)phase + 90)) / 32768;
        int a = t[i].a + (int)(t[i].turn * (int)s10 / 600);
        int x = px(a, r), y = py(a, r);
        text_at(f, t[i].s, x - (t[i].s[1] ? TEXT_PITCH / 2 : 0), y);
        // The closest one has locked on: flashing brackets
        if (t[i].turn && r < t[i].near_r + 15 && in->ms / 200 % 2) {
            put(f, '<', x - 18, y);
            put(f, '>', x + 18, y);
        }
    }
}

// ---- Weather and text --------------------------------------------------------------------------

static void weather(const scene_in_t *in, frame_t *f)
{
    char s[20];
    if (!in->env_ok) {
        text_centre(f, "NO SENSOR", 0);
        return;
    }
    ring(f, 0, 100, 20);
    text_centre(f, "TEMP IN BOX", 50);
    add_text(add_tenths(s, in->temp_dc), " C");
    text_centre(f, s, 30);
    text_centre(f, "PRESSURE", -10);
    add_text(add_tenths(s, (in->press_pa + 5) / 10), " hPa");
    text_centre(f, s, -30);
}

static void own_text(const scene_in_t *in, frame_t *f)
{
    char line[17];
    int lines = 1;
    for (const char *p = in->text; *p; p++) lines += *p == '|';
    int y = (lines - 1) * 9;
    const char *p = in->text;
    for (;;) {
        unsigned n = 0;
        while (*p && *p != '|') {
            if (n < sizeof(line) - 1) line[n++] = *p;
            p++;
        }
        line[n] = 0;
        text_centre(f, line, y);
        y -= 18;
        if (!*p++) break;
    }
}

// ---- Planes ------------------------------------------------------------------------------------

#define RADAR_Y  24      // centre of the radar; the details are below it
#define RADAR_R  78
#define SELECT_MS 6000u  // details of each plane in turn

int scene_selected(const scene_in_t *in)
{
    if (in->planes_state != PLANES_OK || in->nplanes == 0) return -1;
    return (int)(in->ms / SELECT_MS % in->nplanes);
}

static void planes(const scene_in_t *in, frame_t *f)
{
    char s[24], *p;
    int range = in->range ? in->range : 1;

    ring(f, RADAR_Y, RADAR_R, 15);
    ring(f, RADAR_Y, RADAR_R / 2, 30);
    put(f, '+', 0, RADAR_Y);
    put(f, 'N', 0, RADAR_Y + RADAR_R + 12);
    hand(f, RADAR_Y, (int)(in->ms / 10 % 400 * 9 / 10), 13, RADAR_R - 13, 13);   // one turn in 4 s

    if (in->planes_state != PLANES_OK) {
        text_centre(f, in->planes_state == PLANES_LOST ? "NO RECEIVER" : "WAITING", -82);
        return;
    }

    int sel = scene_selected(in);
    // The list is a few seconds old at most; move the planes on in between
    uint32_t age = in->ms - in->planes_ms;
    if (age > 10000) age = 10000;

    for (int i = 0; i < in->nplanes && i < PLANES_MAX; i++) {
        const plane_t *a = &in->planes[i];
        int r = a->dist * RADAR_R / (range * 10);
        int x = px(a->bearing, r), y = py(a->bearing, r);
        if (a->track < 360) {
            // knots * ms / 3600000 = nautical miles; in 1/256 screen units to keep the fraction
            int moved = (int)((uint32_t)a->speed * age / 1000 * RADAR_R * 256 / 3600 / range);
            x += px(a->track, moved) / 256;
            y += py(a->track, moved) / 256;
        }
        if (x * x + y * y > RADAR_R * RADAR_R) continue;
        y += RADAR_Y;
        put(f, '*', x, y);
        if (a->track < 360) put(f, TUBE_DOT, x + px(a->track, 10), y + py(a->track, 10));
        if (i == sel) {
            put(f, '[', x - 10, y);
            put(f, ']', x + 10, y);
        }
    }

    if (sel < 0) {
        text_centre(f, "NO PLANES", -82);
        return;
    }
    const plane_t *a = &in->planes[sel];
    p = add_text(s, a->call[0] ? a->call : "NO CALLSIGN");
    if (a->type[0] && a->call[0]) add_text(add_text(p, " "), a->type);
    text_centre(f, s, -70);
    text_centre(f, a->airline, -86);
    p = add_num(s, (a->dist + 5) / 10, 1);
    p = add_text(p, "NM ");
    add_num(p, a->bearing, 3);
    text_centre(f, s, -102);
}

void scene_render(const scene_in_t *in, frame_t *f)
{
    f->n = 0;
    f->outer = 0;
    switch (in->scene) {
    case SCENE_DIGITAL: digital(in, f); break;
    case SCENE_THREATS: threats(in, f); break;
    case SCENE_WEATHER: weather(in, f); break;
    case SCENE_TEXT:    own_text(in, f); break;
    case SCENE_PLANES:  planes(in, f); break;
    default:            clock_face(in, f); break;
    }
}
