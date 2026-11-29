/* Sets up and reads back the recorder's input pins, GPIO 2..21. */
#ifndef EB16_PINS_H
#define EB16_PINS_H

#include "pins_check.h"

/* Must be the first thing main() does. */
void pins_make_safe(void);

/*
 * Reads the registers, checks them and prints the report as '#' lines.
 * Recording may only start if this returns true.
 */
bool pins_report(void);

#endif
