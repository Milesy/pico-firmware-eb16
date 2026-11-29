/*
 * Three PIO state machines that count /FXCS falls, and the write and read
 * strobes belonging to pulses, separately from capture and decoding.
 */
#ifndef EB16_COUNTERS_H
#define EB16_COUNTERS_H

#include "hardware/pio.h"

typedef struct {
    uint32_t pulses, writes, reads;
} counter_values_t;

typedef struct {
    PIO pio;
    uint pin_base; /* the GPIO carrying /FXCS; /IOWR and /IORD follow */
    uint sm[3];
    uint offset_falls, offset_strobes;
} counters_t;

/* Claims the hardware, in a PIO block that capture does not use. */
void counters_init(counters_t *c, PIO pio, uint pin_base);

/* Starts all three together, from zero. */
void counters_start(counters_t *c);

/* Stops them; the counts can still be read. */
void counters_stop(counters_t *c);

/* Reads the counts, while the counters run or after they stop. */
counter_values_t counters_read(const counters_t *c);

#endif
