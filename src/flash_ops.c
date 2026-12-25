#include "flash_ops.h"
#include "flash_map.h"
#include "stm32l4xx.h"
#include <string.h>

#define FLASH_ERRORS (FLASH_SR_PROGERR | FLASH_SR_WRPERR | FLASH_SR_PGAERR | FLASH_SR_SIZERR | \
                      FLASH_SR_PGSERR | FLASH_SR_MISERR | FLASH_SR_FASTERR)

static bool finish(void)
{
    while (FLASH->SR & FLASH_SR_BSY) {
        IWDG->KR = 0xAAAA;
    }
    bool ok = !(FLASH->SR & FLASH_ERRORS);
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;   // cleared by writing 1; PEMPTY is not touched
    return ok;
}

static void unlock(void)
{
    if (FLASH->CR & FLASH_CR_LOCK) {
        FLASH->KEYR = 0x45670123u;
        FLASH->KEYR = 0xCDEF89ABu;
    }
    finish();   // clear old errors, they block the next operation
}

bool flash_erase_page(uint32_t addr)
{
    // Never the loader, whatever the caller asks for
    if (addr < APP_ADDR || addr >= FLASH_BASE + 256u * 1024u) return false;
    unlock();
    FLASH->CR = (FLASH->CR & ~FLASH_CR_PNB) | FLASH_CR_PER |
                ((addr - FLASH_BASE) / FLASH_PAGE_BYTES) << FLASH_CR_PNB_Pos;
    FLASH->CR |= FLASH_CR_STRT;
    bool ok = finish();
    FLASH->CR &= ~(FLASH_CR_PER | FLASH_CR_PNB);
    FLASH->CR |= FLASH_CR_LOCK;

    // The data cache may still hold the old contents (RM0394 3.3.3)
    if (FLASH->ACR & FLASH_ACR_DCEN) {
        FLASH->ACR &= ~FLASH_ACR_DCEN;
        FLASH->ACR |= FLASH_ACR_DCRST;
        FLASH->ACR &= ~FLASH_ACR_DCRST;
        FLASH->ACR |= FLASH_ACR_DCEN;
    }
    return ok;
}

bool flash_write(uint32_t addr, const uint8_t *data, size_t n)
{
    if (addr < APP_ADDR || addr % 8 || n % 8) return false;
    bool ok = true;
    unlock();
    for (size_t i = 0; i < n && ok; i += 8) {
        uint32_t w[2];
        memcpy(w, data + i, 8);
        FLASH->CR |= FLASH_CR_PG;
        *(volatile uint32_t *)(addr + i) = w[0];
        __ISB();
        *(volatile uint32_t *)(addr + i + 4) = w[1];
        ok = finish();
        FLASH->CR &= ~FLASH_CR_PG;
    }
    FLASH->CR |= FLASH_CR_LOCK;
    return ok && memcmp((const void *)addr, data, n) == 0;
}

const uint8_t *flash_ptr(uint32_t addr) { return (const uint8_t *)addr; }
