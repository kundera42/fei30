#include "link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t sum(const char *s, size_t n)
{
    uint8_t x = 0;
    while (n--) x ^= (uint8_t)*s++;
    return x;
}

size_t link_wrap(char *out, size_t size, const char *payload)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = strlen(payload);
    if (n + 6 > size) return 0;
    uint8_t x = sum(payload, n);
    out[0] = '$';
    memcpy(out + 1, payload, n);
    out[n + 1] = '*';
    out[n + 2] = hex[x >> 4];
    out[n + 3] = hex[x & 15];
    out[n + 4] = '\n';
    out[n + 5] = 0;
    return n + 5;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

char *link_check(char *line)
{
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\r' || line[n - 1] == '\n')) line[--n] = 0;
    if (n < 4 || line[0] != '$' || line[n - 3] != '*') return NULL;
    int hi = hex_digit(line[n - 2]), lo = hex_digit(line[n - 1]);
    if (hi < 0 || lo < 0 || sum(line + 1, n - 4) != (hi << 4 | lo)) return NULL;
    line[n - 3] = 0;
    return line + 1;
}

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t base64_encode(char *out, const uint8_t *in, size_t n)
{
    char *p = out;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? in[i + 1] : 0) << 8 | (i + 2 < n ? in[i + 2] : 0);
        *p++ = b64[v >> 18];
        *p++ = b64[v >> 12 & 63];
        *p++ = i + 1 < n ? b64[v >> 6 & 63] : '=';
        *p++ = i + 2 < n ? b64[v & 63] : '=';
    }
    *p = 0;
    return (size_t)(p - out);
}

int base64_decode(uint8_t *out, size_t size, const char *in)
{
    size_t len = strlen(in), n = 0;
    if (len % 4) return -1;
    for (size_t i = 0; i < len; i += 4) {
        uint32_t v = 0;
        int pad = 0;
        for (int k = 0; k < 4; k++) {
            char c = in[i + k];
            const char *d = c && c != '=' ? strchr(b64, c) : NULL;
            if (c == '=' && i + 4 == len && k >= 2) pad++;
            else if (!d || pad) return -1;
            v = v << 6 | (d ? (uint32_t)(d - b64) : 0);
        }
        for (int k = 0; k < 3 - pad; k++) {
            if (n >= size) return -1;
            out[n++] = (uint8_t)(v >> (16 - 8 * k));
        }
    }
    return (int)n;
}

uint32_t crc32_add(uint32_t crc, const uint8_t *data, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *data++;
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

void link_init(link_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->power = -1;
    s->scene.range = 20;
    strcpy(s->scene.text, "FERRANTI|FE130");
}

static bool number(const char **p, long lo, long hi, long *v)
{
    char *end;
    *v = strtol(*p, &end, 10);
    if (end == *p || *v < lo || *v > hi || (*end && *end != ',')) return false;
    *p = *end ? end + 1 : end;
    return true;
}

static void field(const char **p, char *out, size_t size)
{
    size_t n = 0;
    while (**p && **p != ',') {
        if (n < size - 1) out[n++] = **p;
        (*p)++;
    }
    out[n] = 0;
    if (**p) (*p)++;
}

static bool plane_command(link_state_t *s, const char *p, uint32_t now)
{
    long k, n, v[5];
    if (*p == 'X') {             // the receiver does not answer
        s->scene.planes_state = PLANES_LOST;
        s->scene.nplanes = 0;
        return true;
    }
    if (!number(&p, 0, PLANES_MAX, &k) || !number(&p, 0, PLANES_MAX, &n)) return false;
    if (n > 0) {
        static const int32_t lo[5] = {0, 0, 0, -2000, 0}, hi[5] = {9999, 359, 999, 100000, 5000};
        if (k == 0) s->pending_n = 0;
        if (k != s->pending_n || k >= n) return false;   // one got lost: keep the old list
        for (int i = 0; i < 5; i++) {
            if (!number(&p, lo[i], hi[i], &v[i])) return false;
        }
        plane_t *a = &s->pending[k];
        a->dist = (uint16_t)v[0];
        a->bearing = (uint16_t)v[1];
        a->track = (uint16_t)v[2];
        a->alt = v[3];
        a->speed = (uint16_t)v[4];
        field(&p, a->call, sizeof(a->call));
        field(&p, a->type, sizeof(a->type));
        field(&p, a->airline, sizeof(a->airline));
        if (++s->pending_n < n) return true;
    }
    memcpy(s->scene.planes, s->pending, sizeof(plane_t) * (size_t)n);
    s->scene.nplanes = (uint8_t)n;
    s->scene.planes_state = PLANES_OK;
    s->scene.planes_ms = now;
    return true;
}

bool link_command(link_state_t *s, const char *p, uint32_t now)
{
    long v;
    switch (*p++) {
    case 'D':
        if (!number(&p, 0, 1, &v)) return false;
        s->power = (int8_t)v;
        return true;
    case 'V':
        if (!number(&p, 0, SCENE_COUNT - 1, &v)) return false;
        s->scene.scene = (uint8_t)v;
        return true;
    case 'R':
        if (!number(&p, 2, 250, &v)) return false;
        s->scene.range = (uint8_t)v;
        return true;
    case 'L':
        if (!number(&p, 5, 720, &v)) return false;
        s->sleep_min = (uint16_t)v;
        return true;
    case 'T':
        if (strlen(p) > TEXT_MAX) return false;
        strcpy(s->scene.text, p);
        return true;
    case 'A':
        return plane_command(s, p, now);
    case 'W':
        s->watch_until = now + 5000;
        return true;
    default:
        return false;
    }
}

void link_plane(char *out, size_t size, int k, int n, const plane_t *a)
{
    snprintf(out, size, "A%d,%d,%u,%u,%u,%ld,%u,%s,%s,%s", k, n, a->dist, a->bearing, a->track,
             (long)a->alt, a->speed, a->call, a->type, a->airline);
}
