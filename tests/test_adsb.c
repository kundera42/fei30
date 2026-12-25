#include "adsb.h"
#include "check.h"
#include <math.h>
#include <string.h>

static adsb_t a;
static void feed(const char *s) { while (*s) adsb_feed(&a, *s++); }

static const char *type_of(typedb_t *d, const char *hex, int level, const char *json)
{
    typedb_start(d, hex, level);
    while (*json) typedb_feed(d, *json++);
    return d->type;
}

int main(void)
{
    // Invented position and planes, in the format of dump1090-fa 6.0
    a.lat = 50.0f; a.lon = 5.0f; a.range = 30;
    adsb_start(&a);
    feed("{ \"now\" : 1798214400.1,\n  \"messages\" : 12345,\n  \"aircraft\" : [\n"
         "{\"hex\":\"4840d6\",\"flight\":\"KLM1684 \",\"alt_baro\":8900,\"alt_geom\":9475,\"gs\":318.7,\"track\":100.9,"
         "\"nav_modes\":[\"autopilot\",\"tcas\"],\"lat\":50.166667,\"lon\":5.0,\"seen_pos\":5.2,\"mlat\":[],\"rssi\":-4.9},\n"
         "{\"hex\":\"4ba902\",\"alt_baro\":5600,\"mlat\":[],\"rssi\":-13.5},\n"                       // no position
         "{\"hex\":\"~2b0001\",\"flight\":\"D}{E\\\"F,G\",\"alt_baro\":-75,\"lat\":49.95,\"lon\":5.0,\"seen_pos\":1},\n"
         "{\"hex\":\"484f01\",\"alt_baro\":\"ground\",\"lat\":50.01,\"lon\":5.0},\n"
         "{\"hex\":\"484f02\",\"alt_baro\":100,\"lat\":50.01,\"lon\":5.0,\"seen_pos\":45.0},\n"
         "{\"hex\":\"484f03\",\"alt_baro\":100,\"lat\":51.0,\"lon\":5.0}\n");                         // 60 NM
    CHECK(!a.done);
    feed("  ]\n}\n");
    CHECK(a.done && a.total == 6 && a.n == 2);
    CHECK(strcmp(a.near[0].hex, "2b0001") == 0 && strcmp(a.near[0].p.call, "DEFG") == 0);
    CHECK(a.near[0].p.dist == 30 && a.near[0].p.bearing == 180 && a.near[0].p.track == 999 && a.near[0].p.alt == -75);
    CHECK(strcmp(a.near[1].p.call, "KLM1684") == 0 && strcmp(a.near[1].p.airline, "KLM") == 0);
    CHECK(a.near[1].p.dist == 100 && a.near[1].p.bearing == 0 && a.near[1].p.track == 101 && a.near[1].p.speed == 318);

    // More planes than fit: the nearest ones stay, in order. Range and bearing against a sphere.
    adsb_start(&a);
    feed("{\"aircraft\":[");
    for (int i = 0; i < 40; i++) {
        char s[120];
        int k = i * 17 % 40;
        snprintf(s, sizeof(s), "%s{\"hex\":\"%06x\",\"lat\":%.6f,\"lon\":%.6f}", i ? "," : "", k, 50 + k * 0.005, 5 + k * 0.01);
        feed(s);
    }
    feed("]}");
    CHECK(a.n == PLANES_MAX && a.total == 40);
    for (int i = 0; i < a.n; i++) {
        char hex[8];
        snprintf(hex, sizeof(hex), "%06x", i);
        CHECK(strcmp(a.near[i].hex, hex) == 0);
        double r = M_PI / 180, la = 50 * r, lb = (50 + i * 0.005) * r, dl = i * 0.01 * r;
        double d = acos(fmin(1, sin(la) * sin(lb) + cos(la) * cos(lb) * cos(dl))) / r * 60;
        double b = fmod(atan2(sin(dl) * cos(lb), cos(la) * sin(lb) - sin(la) * cos(lb) * cos(dl)) / r + 360, 360);
        CHECK(fabs(a.near[i].p.dist / 10.0 - d) < 0.11);
        CHECK(i < 3 || fabs(a.near[i].p.bearing - b) < 1.5);
    }

    // An aircraft that is too long is skipped, the next one is not
    adsb_start(&a);
    feed("{\"aircraft\":[{\"hex\":\"");
    for (int i = 0; i < 3000; i++) feed("a");
    feed("\"},{\"hex\":\"000001\",\"lat\":50.01,\"lon\":5}]}");
    CHECK(a.done && a.n == 1);

    typedb_t d;
    const char *db = "{\"0D6\":{\"desc\":\"L2J\",\"r\":\"PH-EXA\",\"t\":\"E190\"},\"40D6\":{\"r\":\"PH-B\",\"t\":\"B738\"},"
                     "\"40D7\":{\"r\":\"t\"},\"children\":[\"484\",\"485\"]}";
    CHECK(strcmp(type_of(&d, "4840d6", 2, db), "B738") == 0 && d.found);
    CHECK(strcmp(type_of(&d, "4840d7", 2, db), "") == 0 && d.found);
    CHECK(strcmp(type_of(&d, "484abc", 2, db), "") == 0 && !d.found && d.next);
    CHECK(strcmp(type_of(&d, "489abc", 2, db), "") == 0 && !d.found && !d.next);

    char s[15];
    airline_name("TRA85K", s, sizeof(s)); CHECK(strcmp(s, "TRANSAVIA") == 0);
    airline_name("WZZ1", s, sizeof(s));   CHECK(strcmp(s, "WIZZ AIR") == 0);
    airline_name("PHABC", s, sizeof(s));  CHECK(s[0] == 0);
    airline_name("ZZZ123", s, sizeof(s)); CHECK(s[0] == 0);
    airline_name("", s, sizeof(s));       CHECK(s[0] == 0);
    return failures != 0;
}
