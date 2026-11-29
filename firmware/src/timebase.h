/* Extends a free-running 32-bit timer count to 64 bits. Hardware-free. */
#ifndef EB16_TIMEBASE_H
#define EB16_TIMEBASE_H

#include <stdint.h>

typedef struct {
    uint64_t base; /* no later than any count still to be extended */
} timebase_t;

/* The time of a count taken at or after the base, less than a wrap later. */
static inline __attribute__((always_inline)) uint64_t
timebase_at(const timebase_t *t, uint32_t count)
{
    return t->base + (uint32_t)(count - (uint32_t)t->base);
}

/* Extends a captured count. Counts must come in the order they were taken. */
static inline __attribute__((always_inline)) uint64_t
timebase_extend(timebase_t *t, uint32_t count)
{
    t->base = timebase_at(t, count);
    return t->base;
}

/*
 * Moves the base up while nothing is arriving, so that no wrap is missed.
 * `now` must have been read before checking that no captured count is waiting,
 * and the base stays `margin` behind it, for a count taken just before `now`
 * but not yet stored. Call more than once in each wrap.
 */
static inline __attribute__((always_inline)) void
timebase_idle(timebase_t *t, uint32_t now, uint32_t margin)
{
    uint64_t at = timebase_at(t, now);

    if (at - t->base > margin)
        t->base = at - margin;
}

#endif
