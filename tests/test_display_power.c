#include "display_power.h"
#include <stdio.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static display_power_t dp;
static uint32_t now;

// Run for a number of milliseconds with fixed inputs
static void run(uint32_t ms, bool button, bool ok)
{
    while (ms--) {
        now++;
        dp_step(&dp, now, button, ok);
    }
}

static void press(bool ok) { run(50, true, ok); run(50, false, ok); }

static void switched_on(void)
{
    dp_init(&dp, now, false);
    press(false);
    run(500, false, false);
    run(1, false, true);
}

int main(void)
{
    // Start just before the millisecond counter wraps, so every case also covers that
    now = 0xFFFFFF00u;

    dp_init(&dp, now, false);
    run(5000, false, false);
    CHECK(dp.state == DP_OFF && !dp_enable(&dp));

    // A button held down during a reset must not switch the display on
    dp_init(&dp, now, true);
    run(5000, true, false);
    run(100, false, false);
    CHECK(dp.state == DP_OFF);

    // Contact bounce shorter than the debounce time
    run(10, true, false); run(10, false, false); run(10, true, false); run(100, false, false);
    CHECK(dp.state == DP_OFF);

    // Normal start, 650 ms as simulated for the power board
    press(false);
    CHECK(dp.state == DP_STARTING && dp_enable(&dp));
    run(550, false, false);
    CHECK(dp.state == DP_STARTING);
    run(1, false, true);
    CHECK(dp.state == DP_ON && dp_enable(&dp));

    // A short dip is ignored, a longer one switches off within 50 ms
    run(10, false, false); run(100, false, true);
    CHECK(dp.state == DP_ON);
    run(50, false, false);
    CHECK(dp.state == DP_FAULT && !dp_enable(&dp));

    // No retry by itself, also not when OK comes back
    run(60000, false, false); run(1000, false, true);
    CHECK(dp.state == DP_FAULT);
    press(false);
    CHECK(dp.state == DP_OFF);

    // Supplies never come up: off after 1 s
    press(false);
    run(1100, false, false);
    CHECK(dp.state == DP_FAULT && !dp_enable(&dp));

    // Button switches off, and cancels a start
    switched_on(); CHECK(dp.state == DP_ON); press(true); CHECK(dp.state == DP_OFF);
    dp_init(&dp, now, false); press(false); press(false); CHECK(dp.state == DP_OFF);

    // Sleep timer
    switched_on(); run(DP_MAX_ON_MS - 1000, false, true); CHECK(dp.state == DP_ON);
    run(2000, false, true); CHECK(dp.state == DP_OFF);

    printf(failures ? "FAILED\n" : "ok\n");
    // Web app: on, sleep time, off
    dp_init(&dp, now, false);
    dp.max_on_ms = 5 * 60000;
    dp_request(&dp, now, true);
    run(100, false, true);
    CHECK(dp.state == DP_ON);
    run(5 * 60000, false, true);
    CHECK(dp.state == DP_OFF);
    dp_request(&dp, now, true);
    run(100, false, true);
    dp_request(&dp, now, false);
    CHECK(!dp_enable(&dp));

    // No start time limit skipped: a request without an OK signal still ends in a fault, and stays there
    dp_request(&dp, now, true);
    run(1100, false, false);
    CHECK(dp.state == DP_FAULT && dp.fault == DP_NO_START);
    run(60000, false, true);
    CHECK(dp.state == DP_FAULT);

    // Too warm: off. A new request in a hot box fails again.
    dp_request(&dp, now, true);
    run(100, false, true);
    dp_temperature(&dp, now, 599);
    CHECK(dp.state == DP_ON && dp.fault == DP_OK);
    dp_temperature(&dp, now, 600);
    CHECK(!dp_enable(&dp) && dp.fault == DP_TOO_HOT);

    // Without a power board: no limit
    dp_init(&dp, now, false);
    dp.max_on_ms = 0;
    dp_request(&dp, now, true);
    run(3 * 60 * 60 * 1000, false, true);
    CHECK(dp.state == DP_ON);

    return failures != 0;
}
