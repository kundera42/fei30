#include "install.h"
#include "flash_map.h"
#include "flash_ops.h"
#include "link.h"
#include <string.h>

bool app_looks_valid(const uint8_t *image)
{
    uint32_t v[2];   // first two vectors: stack pointer and start address
    memcpy(v, image, sizeof(v));
    return v[0] > 0x20000000u && v[0] <= 0x20010000u && v[0] % 8 == 0 &&
           v[1] % 2 == 1 && v[1] > APP_ADDR && v[1] < APP_ADDR + APP_MAX;
}

void install_if_needed(void)
{
    install_record_t r;
    memcpy(&r, flash_ptr(RECORD_ADDR), sizeof(r));
    if (r.magic != RECORD_MAGIC || r.check != (r.magic ^ r.size ^ r.crc) ||
        r.size == 0 || r.size > APP_MAX || r.size % 8) {
        return;
    }

    const uint8_t *stage = flash_ptr(STAGE_ADDR);
    if (crc32_add(0, stage, r.size) == r.crc && app_looks_valid(stage)) {
        bool done = false;
        for (int attempt = 0; attempt < 3 && !done; attempt++) {
            bool ok = true;
            for (uint32_t at = 0; at < r.size && ok; at += FLASH_PAGE_BYTES) {
                uint32_t n = r.size - at < FLASH_PAGE_BYTES ? r.size - at : FLASH_PAGE_BYTES;
                ok = flash_erase_page(APP_ADDR + at) && flash_write(APP_ADDR + at, stage + at, n);
            }
            done = ok && crc32_add(0, flash_ptr(APP_ADDR), r.size) == r.crc;
        }
        if (!done) {
            // Don't start a damaged program. The record stays, so the next start tries again.
            flash_erase_page(APP_ADDR);
            return;
        }
    }
    flash_erase_page(RECORD_ADDR);
}
