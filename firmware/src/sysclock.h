/* All builds run the system clock at the rated 150 MHz, the SDK's default. */
#ifndef EB16_SYSCLOCK_H
#define EB16_SYSCLOCK_H

#include <stdbool.h>

#define SYSCLOCK_HZ 150000000u

/*
 * Prints the clock report as a '#' line. Recording may only start if this
 * returns true: the clock is configured for 150 MHz and measures as it.
 */
bool sysclock_report(void);

#endif
