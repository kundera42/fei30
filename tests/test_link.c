#include "link.h"
#include "check.h"
#include <string.h>

static link_state_t s;

int main(void)
{
    char out[LINK_MAX], line[LINK_MAX];
    CHECK(link_wrap(out, sizeof(out), "D1") == 7 && strcmp(out, "$D1*75\n") == 0);
    CHECK(strcmp(link_check(strcpy(line, out)), "D1") == 0);
    CHECK(link_check(strcpy(line, "$D0*75\n")) == NULL);
    CHECK(link_check(strcpy(line, "$*")) == NULL && link_check(strcpy(line, "")) == NULL);
    CHECK(link_wrap(out, 6, "D1") == 0);

    for (int n = 0; n < 130; n++) {
        uint8_t a[130], b[130];
        char t[200];
        for (int i = 0; i < n; i++) a[i] = (uint8_t)(i * 37 + n);
        base64_encode(t, a, (size_t)n);
        CHECK(base64_decode(b, sizeof(b), t) == n && memcmp(a, b, (size_t)n) == 0);
    }
    uint8_t b[4];
    CHECK(base64_decode(b, 4, "A") == -1 && base64_decode(b, 4, "A===") == -1 && base64_decode(b, 4, "AA=A") == -1);
    CHECK(base64_decode(b, 2, "AAAA") == -1);
    CHECK(crc32_add(crc32_add(0, (const uint8_t *)"1234", 4), (const uint8_t *)"56789", 5) == 0xCBF43926u);

    link_init(&s);
    CHECK(s.power == -1);
    CHECK(link_command(&s, "D0", 0) && s.power == 0);
    CHECK(!link_command(&s, "D2", 0) && !link_command(&s, "D", 0) && !link_command(&s, "", 0));
    CHECK(link_command(&s, "V5", 0) && s.scene.scene == SCENE_PLANES && !link_command(&s, "V6", 0));
    CHECK(link_command(&s, "R40", 0) && s.scene.range == 40 && !link_command(&s, "R0", 0));
    CHECK(link_command(&s, "L120", 0) && s.sleep_min == 120 && !link_command(&s, "L721", 0));
    CHECK(link_command(&s, "THELLO, WORLD", 0) && strcmp(s.scene.text, "HELLO, WORLD") == 0);
    char longer[80] = "T";
    memset(longer + 1, 'x', 65); longer[66] = 0;
    CHECK(!link_command(&s, longer, 0) && strcmp(s.scene.text, "HELLO, WORLD") == 0);

    // A list only appears when it is complete
    plane_t a = {.dist = 85, .bearing = 274, .track = 999, .speed = 183, .alt = -100, .call = "KLM1684", .type = "E190"};
    link_plane(line, sizeof(line), 0, 2, &a);
    CHECK(link_command(&s, line, 7) && s.scene.nplanes == 0);
    link_plane(line, sizeof(line), 1, 2, &a);
    CHECK(link_command(&s, line, 9) && s.scene.nplanes == 2 && s.scene.planes_ms == 9);
    CHECK(memcmp(&s.scene.planes[1], &a, sizeof(a)) == 0 || strcmp(s.scene.planes[1].call, "KLM1684") == 0);
    CHECK(s.scene.planes[1].alt == -100 && s.scene.planes[1].airline[0] == 0);
    CHECK(!link_command(&s, "A3,4,1,1,1,1,1,X,Y,Z", 0) && s.scene.nplanes == 2);
    CHECK(!link_command(&s, "A0,1,1,360,1,1,1,X,Y,Z", 0));
    CHECK(link_command(&s, "A0,1,1,1,1,1,1,TOOLONGCALLSIGN,TOOLONG,NAMETHATISMUCHTOOLONG", 0));
    CHECK(strcmp(s.scene.planes[0].call, "TOOLONGC") == 0 && strlen(s.scene.planes[0].airline) == 14);
    CHECK(link_command(&s, "A0,0", 0) && s.scene.nplanes == 0 && s.scene.planes_state == PLANES_OK);
    CHECK(link_command(&s, "AX", 0) && s.scene.planes_state == PLANES_LOST);
    return failures != 0;
}
