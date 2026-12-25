#ifndef ADSB_H
#define ADSB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "scenes.h"

#ifdef __cplusplus
extern "C" {
#endif

// Reads the JSON files of a PiAware / dump1090 / readsb receiver byte by byte. aircraft.json is 50 KB or
// more, so the ESP-01 can never hold it: only one aircraft at a time is kept.

#define ADSB_OBJECT_MAX 1100

typedef struct {
    char    hex[8];
    plane_t p;
} adsb_plane_t;

typedef struct {
    // Set by the caller
    float   lat, lon;                    // position of the receiver
    uint8_t range;                       // nautical miles
    // Result: the nearest ones, nearest first
    adsb_plane_t near[PLANES_MAX];
    uint8_t  n;
    uint16_t total;                      // in the file
    bool     done;                       // the file was complete
    // Parser
    int8_t   depth;
    bool     in_string, escaped, too_long;
    uint16_t len;
    char     obj[ADSB_OBJECT_MAX + 1];
} adsb_t;

void adsb_start(adsb_t *a);
void adsb_feed(adsb_t *a, char c);

/// @brief Read a number or text from a piece of JSON. False if the key is missing or has another type.
bool json_number(const char *json, const char *key, float *v);
bool json_string(const char *json, const char *key, char *out, size_t size);

// Looks up one aircraft in the database files of SkyAware: db/4.json, and if that says so db/48.json, ...
typedef struct {
    char    key[8];       // what is left of the hex code after the file name, e.g. "840D6"
    char    child[8];     // name of the next file, e.g. "48"
    char    type[5];      // result
    bool    found, next;  // found = finished, next = continue in file 'child'
    int8_t  depth;
    bool    in_string, match;
    uint8_t len;
    char    word[12];
    uint8_t vlen;
    char    value[8];
    char    field[3];
} typedb_t;

void typedb_start(typedb_t *d, const char *hex, int level);  // level = length of the file name
void typedb_feed(typedb_t *d, char c);

/// @brief Airline name for a callsign such as "KLM1684", or an empty string
void airline_name(const char *call, char *out, size_t size);

#ifdef __cplusplus
}
#endif
#endif
