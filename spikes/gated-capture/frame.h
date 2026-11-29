/*
 * Turns the readings of one pulse after another into entries. Hardware-free.
 */
#ifndef SPIKE_FRAME_H
#define SPIKE_FRAME_H

#include <stdbool.h>
#include <stdint.h>

#define S_FXCS 1u
#define S_IOWR 2u
#define S_IORD 4u
#define S_STROBES (S_IOWR | S_IORD)

#define E_READ 1u
#define E_A1 2u
#define E_SAME 4u

#define FRAME_MAX_LOW 64u /* readings with /FXCS low before a pulse is cut off */
#define FRAME_MIN_READINGS 2u /* a strobe seen fewer times is too brief */

typedef struct {
    uint32_t index; /* first reading of the strobe within its pulse */
    uint32_t pulse;
    uint16_t data;
    uint8_t flags;
} frame_entry_t;

typedef struct {
    uint32_t carried; /* strobe bits low when the last pulse closed */
    uint32_t pulses, entries, longs, overlaps, briefs, empty;
} frame_state_t;

/* Cycles from the first reading of a pulse to reading `i`. */
static inline uint32_t frame_offset(uint32_t i)
{
    return i * 6u + (i >= 32u);
}

/*
 * Decodes one pulse starting at ring[at]. Writes its entries to `out` (room
 * for FRAME_MAX_LOW is plenty) and returns the number of readings it took, or
 * 0 if the pulse is not complete within `available` readings.
 */
static inline __attribute__((always_inline)) uint32_t
frame_decode(frame_state_t *s, const volatile uint32_t *ring, uint32_t mask,
             uint32_t at, uint32_t available, frame_entry_t *out,
             uint32_t *n_out)
{
    uint32_t n = 0, ignored = 0, cand = 0, cand_at = 0, prev = 0;
    bool overlap = false, any = false;

    *n_out = 0;
    for (uint32_t i = 0;; i++) {
        if (i == FRAME_MAX_LOW) {
            /* Too long to be real: nothing from it counts. */
            s->pulses++;
            s->longs++;
            s->carried = ~prev & S_STROBES;
            return i;
        }
        if (i == available)
            return 0;

        uint32_t r = ring[(at + i) & mask];
        /*
         * Most readings have the same control levels as the one before, and
         * then nothing below can change: only the reading is remembered.
         */
        if (i && !((r ^ prev) & (S_FXCS | S_STROBES))) {
            prev = r;
            continue;
        }
        bool closing = r & S_FXCS;
        uint32_t level = ~r & S_STROBES;
        uint32_t low = closing ? 0 : level;

        if (i == 0)
            ignored = low & s->carried;
        ignored &= level;
        uint32_t belonging = low & ~ignored;
        if (belonging)
            any = true;

        if (overlap) {
            if (low == 0)
                overlap = false;
        } else if (low == S_STROBES && belonging) {
            overlap = true;
            cand = 0;
            s->overlaps++;
        } else {
            if (cand && !(belonging & cand)) {
                if (i - cand_at < FRAME_MIN_READINGS) {
                    s->briefs++;
                } else {
                    out[n].index = cand_at;
                    out[n].pulse = s->pulses;
                    /* The reading before this one still had the strobe low. */
                    out[n].data = (uint16_t)(prev >> 4);
                    out[n].flags = (uint8_t)((cand == S_IORD ? E_READ : 0) |
                                             ((prev >> 3) & 1u ? E_A1 : 0) |
                                             (n ? E_SAME : 0));
                    n++;
                }
                cand = 0;
            }
            if (!cand && (belonging == S_IOWR || belonging == S_IORD)) {
                cand = belonging;
                cand_at = i;
            }
        }
        if (closing) {
            s->carried = level;
            s->pulses++;
            s->entries += n;
            if (!any)
                s->empty++;
            *n_out = n;
            return i + 1;
        }
        prev = r;
    }
}

#endif
