#ifndef INSTALL_H
#define INSTALL_H

#include <stdbool.h>
#include <stdint.h>

/// @brief Does this look like a program that was built to run behind the loader?
bool app_looks_valid(const uint8_t *image);

/// @brief Install the incoming program if there is a complete one. Safe to interrupt at any moment: the
///        incoming copy stays until the installed copy has been checked, so the next start tries again.
void install_if_needed(void);

#endif
