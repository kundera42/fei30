#include "display_power.h"

static void enter(display_power_t *dp, dp_state_t state, uint32_t now)
{
    dp->state = state;
    dp->state_since = now;
}

void dp_init(display_power_t *dp, uint32_t now, bool button_down)
{
    enter(dp, DP_OFF, now);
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
            enter(dp, DP_STARTING, now);
        }
        break;

    case DP_STARTING:
        if (pressed) {
            enter(dp, DP_OFF, now);
        } else if (supplies_ok) {
            enter(dp, DP_ON, now);
        } else if (now - dp->state_since >= DP_START_TIMEOUT_MS) {
            enter(dp, DP_FAULT, now);
        }
        break;

    case DP_ON:
        if (pressed || now - dp->state_since >= DP_MAX_ON_MS) {
            enter(dp, DP_OFF, now);
        } else if (now - dp->ok_high_at >= DP_OK_LOST_MS) {
            enter(dp, DP_FAULT, now);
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
