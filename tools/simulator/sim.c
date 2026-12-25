// The firmware's own drawing and command code, built for a web browser. See build.py.
#include "link.h"
#include <string.h>
#include <stdlib.h>

#define EXPORT(name) __attribute__((export_name(#name)))

static link_state_t link;
static frame_t frame;
static char buffer[LINK_MAX];

EXPORT(buffer) char *sim_buffer(void) { return buffer; }
EXPORT(init) void sim_init(void) { link_init(&link); }

/// @brief Handle the payload in the buffer, as it comes from the ESP-01
EXPORT(command) int sim_command(uint32_t now) { return link_command(&link, buffer, now); }

/// @brief Draw the tube. Returns the number of characters; they are in the frame as code, x, y.
EXPORT(render) int sim_render(uint32_t ms, int hour, int minute, int second, int temp_dc, int press_pa)
{
    link.scene.ms = ms;
    link.scene.time_ok = true;
    link.scene.hour = (uint8_t)hour;
    link.scene.minute = (uint8_t)minute;
    link.scene.second = (uint8_t)second;
    link.scene.env_ok = true;
    link.scene.temp_dc = (int16_t)temp_dc;
    link.scene.press_pa = press_pa;
    scene_render(&link.scene, &frame);
    return frame.n;
}
EXPORT(frame) glyph_t *sim_frame(void) { return frame.g; }

// The few library functions that this code needs
void *memset(void *d, int c, size_t n) { for (char *p = d; n--;) *p++ = (char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { char *p = d; const char *q = s; while (n--) *p++ = *q++; return d; }
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
char *strcpy(char *d, const char *s) { return memcpy(d, s, strlen(s) + 1); }
long strtol(const char *s, char **end, int base)
{
    const char *p = s + (*s == '-');
    long v = 0;
    if (*p < '0' || *p > '9') p = s;
    else while (*p >= '0' && *p <= '9') v = v * base + *p++ - '0';
    if (end) *end = (char *)p;
    return *s == '-' ? -v : v;
}
