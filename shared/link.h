#ifndef LINK_H
#define LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scenes.h"

#ifdef __cplusplus
extern "C" {
#endif

// Serial messages between the ESP-01 and the STM32: "$payload*HH\n", where HH is the XOR of the payload
// in hexadecimal (as in NMEA). See docs/esp01-protocol.md.

#define LINK_MAX 256          // longest line sent to the STM32, including "$", "*HH" and "\n"

/// @brief Put the frame around a payload. Returns the length, or 0 if it does not fit.
size_t link_wrap(char *out, size_t size, const char *payload);

/// @brief Check a received line and cut off the frame. Returns the payload, or NULL if it is damaged.
char *link_check(char *line);

size_t base64_encode(char *out, const uint8_t *in, size_t n);    // adds a 0; returns the length
int    base64_decode(uint8_t *out, size_t size, const char *in); // returns the length, or -1

uint32_t crc32_add(uint32_t crc, const uint8_t *data, size_t n); // start with 0

// What the ESP-01 asked for. One-shot requests are cleared by whoever handles them.
typedef struct {
    scene_in_t scene;
    uint16_t   sleep_min;       // 0 = use the default
    int8_t     power;           // -1 = no request, 0 = off, 1 = on
    uint32_t   watch_until;     // send pictures of the tube until this time
    plane_t    pending[PLANES_MAX];
    uint8_t    pending_n;
} link_state_t;

void link_init(link_state_t *s);

/// @brief Handle one payload. Returns false if it is not a (valid) display command.
bool link_command(link_state_t *s, const char *payload, uint32_t now);

/// @brief Make the command that sends one plane. Commas in the names are not allowed.
void link_plane(char *out, size_t size, int k, int n, const plane_t *a);

#ifdef __cplusplus
}
#endif
#endif
