/*
 * The reading side of a ring that DMA fills without ever stopping, with
 * detection of the writer lapping the reader. Hardware-free.
 *
 * The reader keeps a marker in the slot behind its read position. To overwrite
 * anything not yet consumed, the writer must first write over that marker.
 */
#ifndef EB16_READER_H
#define EB16_READER_H

#include <stdbool.h>
#include <stdint.h>

/*
 * For the readings ring this value cannot come from the pins: some of its bits
 * are GPIOs 22 to 25 as read by either build, which read 0 because their
 * inputs are never enabled (22) or they belong to the unused wireless chip.
 */
#define READER_MARK_READING 0xffffffffu
/* A time can take any value: a lap goes unnoticed 1 time in 2^32. */
#define READER_MARK_TIME 0x5a5a5a5au

typedef struct {
    volatile uint32_t *ring;
    uint32_t mask; /* slots - 1; the count is a power of two */
    uint32_t at;   /* the next slot to consume */
    uint32_t mark;
    bool lost; /* the writer lapped the reader; stays set */
} reader_t;

/* Only call while the writer is stopped; it then starts at slot 0. */
static inline void reader_init(reader_t *r, volatile uint32_t *ring,
                               uint32_t slots, uint32_t mark)
{
    r->ring = ring;
    r->mask = slots - 1;
    r->at = 0;
    r->mark = mark;
    r->lost = false;
    ring[r->mask] = mark;
}

/* Slots waiting, given the slot the writer will fill next. */
static inline __attribute__((always_inline)) uint32_t
reader_waiting(const reader_t *r, uint32_t next)
{
    return (next - r->at) & r->mask;
}

/*
 * Consumes `n` slots (at least 1), whose contents have already been read.
 * Returns false if they cannot be trusted.
 *
 * The new marker goes in before the old one is checked: if the old one is
 * still whole, the writer had not passed it when the new one went in, so
 * neither what was read nor the new marker can have been overwritten.
 */
static inline __attribute__((always_inline)) bool reader_consume(reader_t *r,
                                                                uint32_t n)
{
    uint32_t behind = (r->at - 1) & r->mask;

    r->ring[(r->at + n - 1) & r->mask] = r->mark;
    if (r->ring[behind] != r->mark && n <= r->mask)
        r->lost = true;
    r->at = (r->at + n) & r->mask;
    return !r->lost;
}

/*
 * Checks the marker without consuming anything: catches a writer that lapped
 * the reader by whole turns, which leaves nothing apparently waiting.
 */
static inline __attribute__((always_inline)) bool reader_check(reader_t *r)
{
    if (r->ring[(r->at - 1) & r->mask] != r->mark)
        r->lost = true;
    return !r->lost;
}

#endif
