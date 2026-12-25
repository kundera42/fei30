#ifndef SCENES_H
#define SCENES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// What the tube shows. No hardware access: the same code runs in the STM32, in the tests and in the
// browser simulator.

#define FRAME_MAX   150    // about 0.2 ms per character, so this is a 30 ms frame
#define PLANES_MAX  12
#define TEXT_MAX    64
#define TUBE_BLANK  0x20
#define TUBE_DOT    0xD5
#define TUBE_CENTRE 0xE2

typedef struct { uint8_t code; int8_t x, y; } glyph_t;   // top right corner; y is positive upwards

typedef struct {
    uint16_t n;
    uint8_t  outer;            // characters far from the centre since the last rest at the centre
    glyph_t  g[FRAME_MAX];
} frame_t;

typedef struct {
    uint16_t dist;             // 0.1 nautical mile
    uint16_t bearing;          // degrees from true north
    uint16_t track;            // direction of flight in degrees, 999 = unknown
    uint16_t speed;            // knots
    int32_t  alt;              // feet
    char     call[9];
    char     type[5];
    char     airline[15];
} plane_t;

typedef enum {
    SCENE_CLOCK, SCENE_DIGITAL, SCENE_THREATS, SCENE_WEATHER, SCENE_TEXT, SCENE_PLANES, SCENE_COUNT
} scene_t;

typedef enum { PLANES_NONE, PLANES_OK, PLANES_LOST } planes_state_t;

typedef struct {
    uint8_t  scene;
    uint32_t ms;               // free-running, for movement
    bool     time_ok;
    uint8_t  hour, minute, second;
    bool     env_ok;
    int16_t  temp_dc;          // 0.1 degree C
    int32_t  press_pa;
    char     text[TEXT_MAX + 1];   // lines separated by '|'
    uint8_t  range;            // radius of the outer ring, nautical miles
    uint8_t  planes_state;     // planes_state_t
    uint8_t  nplanes;
    uint32_t planes_ms;        // value of ms when the list arrived
    plane_t  planes[PLANES_MAX];   // nearest first
} scene_in_t;

void scene_render(const scene_in_t *in, frame_t *f);

/// @brief Index of the plane whose details are shown, or -1
int scene_selected(const scene_in_t *in);

#ifdef __cplusplus
}
#endif
#endif
