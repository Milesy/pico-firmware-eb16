/*
 * The reading side of the capture rings that DMA fills, with detection of the
 * writer lapping the reader. Hardware-free, so it can be tested on the laptop.
 *
 * The writer fills slot after slot of two rings, the captured word first and
 * its time second. The reader leaves a marker in the slot behind its read
 * position. To overwrite anything not yet read, the writer must first write
 * over that marker.
 */
#ifndef EB16_CAPTURE_RING_H
#define EB16_CAPTURE_RING_H

#include <stdbool.h>
#include <stdint.h>

#define CAPTURE_MARK_WORD 0xa5a5a5a5u
#define CAPTURE_MARK_TIME 0x5a5a5a5au

typedef struct {
    volatile uint32_t *words;
    volatile uint32_t *times;
    uint32_t mask; /* slots - 1; the count is a power of two */
    uint32_t read; /* next slot to read */
    uint32_t most_waiting;
    bool lost; /* the writer lapped the reader; stays set */
} capture_ring_t;

/* Only call while the writer is stopped; it then starts at slot 0. */
static inline void capture_ring_init(capture_ring_t *r, volatile uint32_t *words,
                                     volatile uint32_t *times, uint32_t slots)
{
    r->words = words;
    r->times = times;
    r->mask = slots - 1;
    r->read = 0;
    r->most_waiting = 0;
    r->lost = false;
    words[r->mask] = CAPTURE_MARK_WORD;
    times[r->mask] = CAPTURE_MARK_TIME;
}

/*
 * Takes the next captured word and time. `written` is the slot the writer will
 * complete next. Returns false if nothing is waiting, or once loss has been
 * detected: nothing read after that can be trusted.
 */
static inline __attribute__((always_inline)) bool
capture_ring_take(capture_ring_t *r, uint32_t written, uint32_t *word,
                  uint32_t *time)
{
    uint32_t at = r->read;
    uint32_t waiting = (written - at) & r->mask;

    if (r->lost || waiting == 0)
        return false;
    if (waiting > r->most_waiting)
        r->most_waiting = waiting;

    *word = r->words[at];
    *time = r->times[at];

    /*
     * Move the marker here, then check that the old one is still whole. If it
     * is, the writer had not passed it when the new one went in, so neither
     * the values just read nor the new marker can have been overwritten.
     */
    r->words[at] = CAPTURE_MARK_WORD;
    r->times[at] = CAPTURE_MARK_TIME;
    uint32_t behind = (at - 1) & r->mask;
    if (r->words[behind] != CAPTURE_MARK_WORD ||
        r->times[behind] != CAPTURE_MARK_TIME) {
        r->lost = true;
        return false;
    }
    r->read = (at + 1) & r->mask;
    return true;
}

/*
 * To be called when nothing is waiting: catches a writer that lapped the reader
 * by an exact number of turns, which leaves the two positions equal.
 */
static inline bool capture_ring_check(capture_ring_t *r)
{
    uint32_t behind = (r->read - 1) & r->mask;

    if (r->words[behind] != CAPTURE_MARK_WORD ||
        r->times[behind] != CAPTURE_MARK_TIME)
        r->lost = true;
    return r->lost;
}

#endif
