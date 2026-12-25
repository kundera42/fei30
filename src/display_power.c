#include "display_power.h"

static void enter(display_power_t *dp, dp_state_t state, uint32_t now)
{
    dp->state = state;
    dp->state_since = now;
}

static void fail(display_power_t *dp, dp_fault_t reason, uint32_t now)
{
    enter(dp, DP_FAULT, now);
    dp->fault = reason;
}

static void start(display_power_t *dp, uint32_t now)
{
    enter(dp, DP_STARTING, now);
    dp->fault = DP_OK;
}

void dp_request(display_power_t *dp, uint32_t now, bool on)
{
    if (on && !dp_enable(dp)) {
        start(dp, now);
    } else if (!on) {
        enter(dp, DP_OFF, now);
    }
}

void dp_temperature(display_power_t *dp, uint32_t now, int temperature_dc)
{
    if (dp_enable(dp) && temperature_dc >= DP_HOT_DC) {
        fail(dp, DP_TOO_HOT, now);
    }
}

void dp_init(display_power_t *dp, uint32_t now, bool button_down)
{
    enter(dp, DP_OFF, now);
    dp->fault = DP_OK;
    dp->max_on_ms = DP_MAX_ON_MS;
    dp->ok_high_at = now;
    dp->button_since = now;
    dp->button_raw = button_down;
    dp->button_stable = button_down;
}

// Returns true once per debounced press
static bool button_pressed(display_power_t *dp, uint32_t now, bool down)
{
    if (down != dp->button_raw) {
        dp->button_raw = down;
        dp->button_since = now;
    }
    if (dp->button_stable != dp->button_raw && now - dp->button_since >= DP_DEBOUNCE_MS) {
        dp->button_stable = dp->button_raw;
        return dp->button_stable;
    }
    return false;
}

void dp_step(display_power_t *dp, uint32_t now, bool button_down, bool supplies_ok)
{
    bool pressed = button_pressed(dp, now, button_down);

    if (supplies_ok) {
        dp->ok_high_at = now;
    }

    switch (dp->state) {
    case DP_OFF:
        if (pressed) {
            start(dp, now);
        }
        break;

    case DP_STARTING:
        if (pressed) {
            enter(dp, DP_OFF, now);
        } else if (supplies_ok) {
            enter(dp, DP_ON, now);
        } else if (now - dp->state_since >= DP_START_TIMEOUT_MS) {
            fail(dp, DP_NO_START, now);
        }
        break;

    case DP_ON:
        if (pressed || (dp->max_on_ms && now - dp->state_since >= dp->max_on_ms)) {
            enter(dp, DP_OFF, now);
        } else if (now - dp->ok_high_at >= DP_OK_LOST_MS) {
            fail(dp, DP_SUPPLY_LOST, now);
        }
        break;

    case DP_FAULT:
        // Never retry by itself: a short would then be switched on over and over
        if (pressed) {
            enter(dp, DP_OFF, now);
        }
        break;
    }
}
