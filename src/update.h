#ifndef UPDATE_H
#define UPDATE_H

#include <stdbool.h>
#include <stdint.h>

// Receives a new program over the serial link and stores it for the loader (src/install.c).
//   UB<size>,<crc in hex>   start              -> UR0 when the space has been erased
//   UD<offset>,<base64>     up to 128 bytes    -> UR<next offset>
//   UE                      check and install  -> UI, then a restart
// Every problem gives UX<reason> and stops the update; the running program is not touched.

typedef enum { UPDATE_IDLE, UPDATE_ERASING, UPDATE_RECEIVING, UPDATE_READY } update_state_t;

extern update_state_t update_state;

/// @brief Handle a payload that starts with 'U'. The answer goes to 'reply' (at least 24 bytes); it is
///        empty if there is nothing to say yet. Call only while the display is off.
void update_command(const char *payload, uint32_t now, char *reply);

/// @brief Erase one page if needed; call from the main loop. May produce an answer as well.
void update_poll(uint32_t now, char *reply);

#endif
