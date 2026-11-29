/*
 * All builds run the system clock at 200 MHz, at the default core voltage.
 * This is understood to be above the RP2350's rated speed: see the design.
 */
#ifndef EB16_SYSCLOCK_H
#define EB16_SYSCLOCK_H

#include <stdbool.h>

#define SYSCLOCK_HZ 200000000u

/* To be called just after the pins are made safe. */
void sysclock_set(void);

/*
 * Prints the clock report as a '#' line. Recording may only start if this
 * returns true: the clock is configured for 200 MHz and measures as it.
 */
bool sysclock_report(void);

#endif
