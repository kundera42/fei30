#include "scenes.h"
#include "check.h"
#include <stdlib.h>
#include <string.h>

static scene_in_t in;
static frame_t f;

// The limits that keep the display safe and steady, for every scene and moment
static void limits(void)
{
    int run = 0;
    CHECK(f.n < FRAME_MAX);          // full means that something was left out
    for (int i = 0; i < f.n; i++) {
        int x = f.g[i].x, y = f.g[i].y;
        run = x * x + y * y > 85 * 85 ? run + 1 : 0;
        CHECK(run <= 4);             // 4 times about 0.2 ms at full deflection
        // The position is the top right corner of a character of about 9 by 13
        int w = abs(x - 5) + 5, h = abs(y - 5) + 7;
        CHECK(f.g[i].code == TUBE_BLANK || w * w + h * h <= 115 * 115);   // on the glass, which has a radius of about 125
    }
}

static bool shows(const char *s)     // is this text somewhere in the frame?
{
    char all[FRAME_MAX + 1];
    int n = 0;
    for (int i = 0; i < f.n; i++) if (f.g[i].code > ' ' && f.g[i].code <= 'z') all[n++] = (char)f.g[i].code;
    all[n] = 0;
    return strstr(all, s) != NULL;
}

int main(void)
{
    in.range = 20;
    in.env_ok = true;
    in.temp_dc = -123;
    in.press_pa = 102964;
    strcpy(in.text, "FERRANTI|FE130");
    in.planes_state = PLANES_OK;
    in.nplanes = PLANES_MAX;
    for (int i = 0; i < PLANES_MAX; i++) {
        plane_t *a = &in.planes[i];
        a->dist = (uint16_t)(i * 16);
        a->bearing = (uint16_t)(i * 31 % 360);
        a->track = (uint16_t)(i * 77 % 360);
        a->speed = 450;
        a->alt = 34000;
        strcpy(a->call, "KLM1684W");
        strcpy(a->type, "B738");
        strcpy(a->airline, "EASYJET EUROPE");
    }

    int longest = 0;
    for (in.scene = 0; in.scene < SCENE_COUNT; in.scene++) {
        for (int known = 0; known < 2; known++) {
            in.time_ok = known;
            for (int k = 0; k < 24 * 60; k++) {
                in.hour = (uint8_t)(k / 60);
                in.minute = (uint8_t)(k % 60);
                in.second = (uint8_t)(k * 7 % 60);
                in.ms = 0xFFFF0000u + (uint32_t)k * 777u;   // passes the wrap of the counter
                in.planes_ms = in.ms - 3000;
                scene_render(&in, &f);
                limits();
                if (f.n > longest) longest = f.n;
            }
        }
    }
    printf("longest frame: %d characters\n", longest);

    // 3 o'clock: the hour hand points right
    in.scene = SCENE_CLOCK; in.hour = 15; in.minute = 0; in.second = 0;
    scene_render(&in, &f);
    bool right = false;
    for (int i = 0; i < f.n; i++) right |= f.g[i].code == TUBE_DOT && f.g[i].x == 50 + 5 && abs(f.g[i].y - 5) <= 1;
    CHECK(right);

    // 08:08 is made of block characters only: 4 digits of 13 or 12 parts and the colon
    in.scene = SCENE_DIGITAL; in.hour = 8; in.minute = 8;
    scene_render(&in, &f);
    CHECK(f.n == 2 * 12 + 2 * 13 + 2);
    for (int i = 0; i < f.n; i++) CHECK(f.g[i].code == TUBE_BLANK || (f.g[i].code >= 0x9a && f.g[i].code <= 0xac));

    in.scene = SCENE_WEATHER;
    scene_render(&in, &f);
    CHECK(shows("-12.3C") && shows("1029.6hPa"));

    // A plane 10 NM to the east is halfway to the right edge
    in.scene = SCENE_PLANES;
    in.nplanes = 1;
    in.planes[0] = (plane_t){100, 90, 0, 0, 1000, "KLM1684", "B738", "KLM"};
    in.ms = in.planes_ms = 5000;
    scene_render(&in, &f);
    CHECK(shows("KLM1684B738") && shows("10NM090"));
    int x = 0, y = 0;
    for (int i = 0; i < f.n; i++) if (f.g[i].code == '*') { x = f.g[i].x; y = f.g[i].y; }
    CHECK(x == 35 + 5 && y == 26 + 5);

    // 600 knots to the north for 9 s is 1.5 NM, or 5 units
    in.planes[0].speed = 600;
    in.ms += 9000;
    scene_render(&in, &f);
    for (int i = 0; i < f.n; i++) if (f.g[i].code == '*') y = f.g[i].y;
    CHECK(y == 31 + 5);

    in.nplanes = 0;
    scene_render(&in, &f);
    CHECK(shows("NOPLANES"));
    in.planes_state = PLANES_LOST;
    scene_render(&in, &f);
    CHECK(shows("NORECEIVER"));
    return failures != 0;
}
