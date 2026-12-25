#ifndef FLASH_OPS_H
#define FLASH_OPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The only code that changes flash, used by the program and by the loader.
// The tests replace it with a simulated flash.

bool flash_erase_page(uint32_t addr);                                  // about 22 ms
bool flash_write(uint32_t addr, const uint8_t *data, size_t n);        // addr and n: multiples of 8
const uint8_t *flash_ptr(uint32_t addr);

#endif
