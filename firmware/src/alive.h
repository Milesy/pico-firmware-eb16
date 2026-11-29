/*
 * Finds when the bus came alive, from observations of the three control lines.
 * Hardware-free.
 */
#ifndef EB16_ALIVE_H
#define EB16_ALIVE_H

#include <stdbool.h>
#include <stdint.h>

#define ALIVE_LINES 7u /* /FXCS, /IOWR and /IORD, all high */

enum { ALIVE_NO, ALIVE_SEEN, ALIVE_ALREADY_ON };

typedef struct {
    uint8_t state; /* ALIVE_* */
    bool observed, already_on, high;
    uint64_t high_since;
    uint64_t at;    /* the bus-alive time, once state is not ALIVE_NO */
    uint64_t quiet; /* how long all high counts: 1 ms */
} alive_t;

static inline void alive_init(alive_t *a, uint64_t quiet)
{
    *a = (alive_t){.quiet = quiet};
}

static inline __attribute__((always_inline)) void
alive_observe(alive_t *a, uint32_t lines, uint64_t now)
{
    if (a->state != ALIVE_NO)
        return;
    if (!a->observed) {
        /* With the sampler off every line reads low. */
        a->observed = true;
        a->already_on = lines != 0;
    }
    if (lines != ALIVE_LINES) {
        a->high = false;
    } else if (a->already_on) {
        /*
         * A running sampler's strobes leave no long quiet spell, and this is
         * not a power-on time anyway: take the first all-high observation.
         */
        a->at = now;
        __atomic_store_n(&a->state, ALIVE_ALREADY_ON, __ATOMIC_RELEASE);
    } else if (!a->high) {
        a->high = true;
        a->high_since = now;
    } else if (now - a->high_since >= a->quiet) {
        a->at = a->high_since;
        __atomic_store_n(&a->state, ALIVE_SEEN, __ATOMIC_RELEASE);
    }
}

#endif
