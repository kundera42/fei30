#ifndef DISPLAY_POWER_H
#define DISPLAY_POWER_H

#include <stdbool.h>
#include <stdint.h>

// Rules for switching the display supplies on the external power board.
// No hardware access here, so the rules can be tested on a PC (tests/).

#define DP_START_TIMEOUT_MS  1000u                 // "supplies OK" must be high within this time
#define DP_OK_LOST_MS        20u                   // OK low for this long counts as a failure
#define DP_DEBOUNCE_MS       30u
#define DP_MAX_ON_MS         (2u * 60u * 60u * 1000u)  // display piece, not for 24/7 use

#define DP_HOT_DC            600                   // 60 C in the box: off, in 0.1 C

typedef enum { DP_OFF, DP_STARTING, DP_ON, DP_FAULT } dp_state_t;
typedef enum { DP_OK, DP_NO_START, DP_SUPPLY_LOST, DP_TOO_HOT } dp_fault_t;

typedef struct {
    dp_state_t state;
    dp_fault_t fault;            // reason of the last fault, kept until the next start
    uint32_t   state_since;
    uint32_t   max_on_ms;        // switch off after this time; 0 = never
    uint32_t   ok_high_at;       // last time OK was seen high
    uint32_t   button_since;     // last change of the raw button input
    bool       button_raw;
    bool       button_stable;
} display_power_t;

/**
 * @brief Start with the display off. A button that is already held down is ignored until released.
 */
void dp_init(display_power_t *dp, uint32_t now, bool button_down);

/**
 * @brief Advance the state machine. Call at least every few milliseconds.
 * @param button_down raw button input, true while pressed
 * @param supplies_ok OK signal from the power board
 */
void dp_step(display_power_t *dp, uint32_t now, bool button_down, bool supplies_ok);

/// @brief Switch on or off from the web app. Like the button, it also clears a fault.
void dp_request(display_power_t *dp, uint32_t now, bool on);

/// @brief Report the temperature in the box, in 0.1 C
void dp_temperature(display_power_t *dp, uint32_t now, int temperature_dc);

/// @brief true while the display supplies must be switched on
static inline bool dp_enable(const display_power_t *dp)
{
    return dp->state == DP_STARTING || dp->state == DP_ON;
}

#endif // DISPLAY_POWER_H
