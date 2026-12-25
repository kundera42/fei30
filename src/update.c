#include "update.h"
#include "flash_map.h"
#include "flash_ops.h"
#include "install.h"
#include "link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK_MAX   128
#define TIMEOUT_MS  20000u

update_state_t update_state = UPDATE_IDLE;

static uint32_t size, padded, crc, at, last;

static void stop(char *reply, const char *reason)
{
    update_state = UPDATE_IDLE;
    sprintf(reply, "UX%s", reason);
}

static void begin(const char *p, char *reply)
{
    char *end;
    size = strtoul(p, &end, 10);
    if (*end != ',') { stop(reply, "command"); return; }
    crc = strtoul(end + 1, NULL, 16);
    if (size < 1024 || size > APP_MAX) { stop(reply, "size"); return; }
    padded = (size + 7) & ~7u;
    // The record goes first, so a half-received program can never be installed
    if (!flash_erase_page(RECORD_ADDR)) { stop(reply, "flash"); return; }
    at = 0;
    update_state = UPDATE_ERASING;
}

static void data(const char *p, char *reply)
{
    uint8_t buf[CHUNK_MAX + 8];
    char *end;
    uint32_t offset = strtoul(p, &end, 10);
    if (update_state != UPDATE_RECEIVING || *end != ',') { stop(reply, "command"); return; }

    int n = base64_decode(buf, CHUNK_MAX, end + 1);
    // Sent twice because our answer got lost: just answer again
    if (offset != at || n <= 0) { sprintf(reply, "UR%lu", (unsigned long)at); return; }

    bool last_one = at + (uint32_t)n == size;
    if (at + (uint32_t)n > size || (n % 8 && !last_one)) { stop(reply, "data"); return; }
    if (at == 0 && (n < 8 || !app_looks_valid(buf))) { stop(reply, "wrong file"); return; }
    while (n % 8) buf[n++] = 0xFF;
    if (!flash_write(STAGE_ADDR + at, buf, (size_t)n)) { stop(reply, "flash"); return; }
    at = last_one ? size : at + (uint32_t)n;
    sprintf(reply, "UR%lu", (unsigned long)at);
}

static void finish(char *reply)
{
    if (update_state == UPDATE_READY) { strcpy(reply, "UI"); return; }
    if (update_state != UPDATE_RECEIVING || at != size) { stop(reply, "incomplete"); return; }
    if (crc32_add(0, flash_ptr(STAGE_ADDR), size) != crc) { stop(reply, "checksum"); return; }

    install_record_t r = {RECORD_MAGIC, padded, crc32_add(0, flash_ptr(STAGE_ADDR), padded), 0};
    r.check = r.magic ^ r.size ^ r.crc;
    if (!flash_write(RECORD_ADDR, (const uint8_t *)&r, sizeof(r))) { stop(reply, "flash"); return; }
    update_state = UPDATE_READY;
    strcpy(reply, "UI");
}

void update_command(const char *p, uint32_t now, char *reply)
{
    reply[0] = 0;
    last = now;
    switch (p[1]) {
    case 'B': begin(p + 2, reply); break;
    case 'D': data(p + 2, reply); break;
    case 'E': finish(reply); break;
    default:  stop(reply, "command"); break;
    }
}

void update_poll(uint32_t now, char *reply)
{
    reply[0] = 0;
    if (update_state == UPDATE_ERASING) {
        if (!flash_erase_page(STAGE_ADDR + at)) { stop(reply, "flash"); return; }
        at += FLASH_PAGE_BYTES;
        last = now;
        if (at >= padded) {
            at = 0;
            update_state = UPDATE_RECEIVING;
            strcpy(reply, "UR0");
        }
    } else if (update_state == UPDATE_RECEIVING && now - last > TIMEOUT_MS) {
        stop(reply, "timeout");
    }
}
