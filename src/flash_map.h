#ifndef FLASH_MAP_H
#define FLASH_MAP_H

#include <stdint.h>

// Flash use with the loader (build option LOADER). 256 KB in pages of 2 KB.
//   loader 16 KB | running program 112 KB | incoming program 112 KB | install record 2 KB | free 14 KB
#define FLASH_PAGE_BYTES  2048u
#define APP_ADDR          0x08004000u
#define APP_MAX           (112u * 1024u)
#define STAGE_ADDR        0x08020000u
#define RECORD_ADDR       0x0803C000u
#define RECORD_MAGIC      0x46454933u   // "FEI3"

typedef struct {
    uint32_t magic;
    uint32_t size;      // bytes, a multiple of 8
    uint32_t crc;       // CRC-32 of the program
    uint32_t check;     // magic ^ size ^ crc
} install_record_t;

#endif
