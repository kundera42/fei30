// The update from the first message to the installed program, on a simulated flash that can lose power
#include "check.h"
#include "flash_map.h"
#include "flash_ops.h"
#include "install.h"
#include "link.h"
#include "update.h"
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#define BASE 0x08000000u
static uint8_t mem[256 * 1024];
static jmp_buf power_cut;
static long budget = -1;            // flash operations until the power fails, -1 = never

static void tick(void) { if (budget == 0) longjmp(power_cut, 1); if (budget > 0) budget--; }

bool flash_erase_page(uint32_t addr)
{
    CHECK(addr % FLASH_PAGE_BYTES == 0 && addr >= APP_ADDR && addr < BASE + sizeof(mem));
    // Half-erased when the power fails here
    if (budget == 0) memset(mem + (addr - BASE), 0xA5, FLASH_PAGE_BYTES / 2);
    tick();
    memset(mem + (addr - BASE), 0xFF, FLASH_PAGE_BYTES);
    return true;
}

bool flash_write(uint32_t addr, const uint8_t *data, size_t n)
{
    CHECK(addr % 8 == 0 && n % 8 == 0 && addr >= APP_ADDR && addr + n <= BASE + sizeof(mem));
    for (size_t i = 0; i < n; i += 8) {
        tick();
        for (int k = 0; k < 8; k++) if (mem[addr - BASE + i + k] != 0xFF) return false;   // not erased
        memcpy(mem + (addr - BASE) + i, data + i, 8);
    }
    return true;
}

const uint8_t *flash_ptr(uint32_t addr) { return mem + (addr - BASE); }

static uint8_t image[60001];
static char reply[64];

static bool say(const char *cmd, const char *expect)
{
    update_command(cmd, 0, reply);
    for (int i = 0; i < 100 && !reply[0]; i++) update_poll(0, reply);
    return strcmp(reply, expect) == 0;
}

static bool chunk(uint32_t at, uint32_t n, const char *expect)
{
    char b[200], cmd[256];
    base64_encode(b, image + at, n);
    snprintf(cmd, sizeof(cmd), "UD%u,%s", at, b);
    CHECK(strlen(cmd) + 6 <= LINK_MAX);
    return say(cmd, expect);
}

static void start(uint32_t size)
{
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "UB%u,%08x", size, crc32_add(0, image, size));
    CHECK(say(cmd, "UR0"));
}

static void transfer(uint32_t size)
{
    char want[16];
    start(size);
    for (uint32_t at = 0; at < size;) {
        uint32_t n = size - at < 128 ? size - at : 128;
        snprintf(want, sizeof(want), "UR%u", at + n);
        CHECK(chunk(at, n, want));
        if (at % 1280 == 0) CHECK(chunk(at, n, want));   // the answer got lost: same chunk again
        at += n;
    }
}

int main(void)
{
    memset(mem, 0xFF, sizeof(mem));
    for (size_t i = 0; i < sizeof(image); i++) image[i] = (uint8_t)(rand() >> 7);
    uint32_t v[2] = {0x20010000u, APP_ADDR + 0x201};
    memcpy(image, v, sizeof(v));

    CHECK(say("UB100,0", "UXsize") && say("UB200000,0", "UXsize") && say("UD0,AAAA", "UXcommand") && say("UE", "UXincomplete"));

    // A program built without the loader starts at another address
    v[1] = 0x08000201; memcpy(image, v, sizeof(v));
    start(sizeof(image));
    CHECK(chunk(0, 128, "UXwrong file"));
    v[1] = APP_ADDR + 0x201; memcpy(image, v, sizeof(v));

    // Wrong checksum, and an end that comes too early: nothing gets installed
    static uint8_t before[sizeof(mem)];
    start(sizeof(image));
    CHECK(chunk(0, 128, "UR128") && say("UE", "UXincomplete"));
    transfer(sizeof(image));
    mem[STAGE_ADDR - BASE + 5000] ^= 1;
    CHECK(say("UE", "UXchecksum"));
    memcpy(before, mem, sizeof(mem));
    install_if_needed();
    CHECK(memcmp(before, mem, sizeof(mem)) == 0);

    // Silence for too long
    start(sizeof(image));
    update_poll(30000, reply);
    CHECK(strcmp(reply, "UXtimeout") == 0 && update_state == UPDATE_IDLE);

    // The real thing; the size is not a multiple of 8 on purpose
    transfer(sizeof(image));
    CHECK(say("UE", "UI") && say("UE", "UI"));
    memcpy(before, mem, sizeof(mem));
    install_if_needed();
    CHECK(memcmp(flash_ptr(APP_ADDR), image, sizeof(image)) == 0);
    CHECK(*(const uint32_t *)flash_ptr(RECORD_ADDR) == 0xFFFFFFFFu);

    // Power fails at any moment of the installation, more than once: it is always finished later
    int cuts = 0;
    for (long k = 0; k < 8000; k += 1 + k % 13) {
        memcpy(mem, before, sizeof(mem));
        for (int again = 0; again < 2; again++) {
            budget = k;
            if (setjmp(power_cut) == 0) install_if_needed();
            else cuts++;
        }
        budget = -1;
        install_if_needed();
        CHECK(memcmp(flash_ptr(APP_ADDR), image, sizeof(image)) == 0);
    }
    printf("%d power failures survived\n", cuts);
    CHECK(cuts > 1000);
    return failures != 0;
}
