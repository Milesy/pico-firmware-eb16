/*
 * Decodes one /FXCS pulse from its readings. Hardware-free, so that it can be
 * tested on the laptop.
 *
 * A reading is the pins read in one go, starting at /FXCS: from bit 0, /FXCS,
 * /IOWR, /IORD, A1 and then D0..D15. Capture reads only while /FXCS is low. A
 * pulse is a run of readings with it low, closed by one with it high, or cut
 * off after PULSE_MAX_LOW readings with it low.
 */
#ifndef EB16_PULSE_H
#define EB16_PULSE_H

#include <stdbool.h>
#include <stdint.h>

#include "ring.h"

#define PULSE_FXCS 1u
#define PULSE_IOWR 2u
#define PULSE_IORD 4u
#define PULSE_STROBES (PULSE_IOWR | PULSE_IORD)
#define PULSE_A1_SHIFT 3
#define PULSE_D0_SHIFT 4

/* Readings with /FXCS low after which a pulse is too long to be real. */
#define PULSE_MAX_LOW 64u
/* A strobe seen in fewer readings than this is too brief to be real. */
#define PULSE_MIN_READINGS 2u
/* More than the entries a pulse can hold: each takes at least 3 readings. */
#define PULSE_MAX_ENTRIES 32u

/*
 * Clock cycles between readings. The 33rd comes one cycle later than the
 * others after the 32nd, because capture's loop is written out twice.
 */
#define PULSE_READING_CYCLES 6u

/* Cycles from the first reading of a pulse to reading `i`. */
static inline uint32_t pulse_offset(uint32_t i)
{
    return i * PULSE_READING_CYCLES + (i >= 32u);
}

typedef struct {
    uint32_t pulses;       /* /FXCS pulses examined */
    uint32_t writes;       /* write strobes belonging to pulses */
    uint32_t reads;        /* read strobes belonging to pulses */
    uint32_t entries;      /* entries produced */
    uint32_t rej_nostrobe; /* pulses with no strobe */
    uint32_t rej_long;     /* pulses far longer than a real one */
    uint32_t rej_overlap;  /* periods with both strobes low */
    uint32_t rej_brief;    /* strobes too short to be real */
} pulse_counts_t;

typedef struct {
    /*
     * Strobe bits that an earlier pulse has already had, and that may still be
     * low: the next pulse ignores them. A strobe is carried only if it was low
     * in a pulse's last reading with /FXCS low and still low as the pulse
     * ended. One that is low only as /FXCS rises has not been had by that pulse:
     * it is the next pulse's, falling early. So is one that was low as /FXCS
     * bounced, in a "pulse" with no reading with /FXCS low.
     *
     * Start from 0: a strobe stuck low from the start cannot be told from one
     * that fell early.
     */
    uint32_t carried;
    pulse_counts_t n;
} pulse_state_t;

typedef struct {
    uint32_t index; /* the first reading with the strobe low */
    uint16_t data;
    uint8_t flags; /* ENTRY_* */
} pulse_entry_t;

/*
 * Decodes the pulse starting at ring[at], of which `available` readings have
 * arrived. Returns the number of readings it took, with its entries in `out`.
 * Returns 0, changing nothing in `s`, if the whole pulse has not arrived.
 */
static inline __attribute__((always_inline)) uint32_t
pulse_decode(pulse_state_t *s, const volatile uint32_t *ring, uint32_t mask,
             uint32_t at, uint32_t available,
             pulse_entry_t out[PULSE_MAX_ENTRIES], uint32_t *n_out)
{
    uint32_t n = 0, writes = 0, reads = 0, overlaps = 0, briefs = 0;
    uint32_t ignored = 0, before = 0, cand = 0, cand_at = 0, prev = 0;
    uint32_t handed_on = 0; /* a strobe this pulse leaves for the next */
    bool overlap = false;

    *n_out = 0;
    for (uint32_t i = 0;; i++) {
        if (i == PULSE_MAX_LOW) {
            /*
             * Too long to be real: nothing from it is recorded. The strobes
             * seen are still counted, as the independent counters see them.
             */
            s->carried = ~prev & PULSE_STROBES;
            s->n.pulses++;
            s->n.writes += writes;
            s->n.reads += reads;
            s->n.rej_overlap += overlaps;
            s->n.rej_brief += briefs;
            s->n.rej_long++;
            return i;
        }
        if (i >= available)
            return 0;

        uint32_t r = ring[(at + i) & mask];
        /*
         * Most readings have the same control levels as the one before, and
         * then nothing below can change: only the reading is remembered.
         */
        if (i && !((r ^ prev) & (PULSE_FXCS | PULSE_STROBES))) {
            prev = r;
            continue;
        }

        bool closing = r & PULSE_FXCS;
        uint32_t level = ~r & PULSE_STROBES; /* strobes low in this reading */
        uint32_t low = closing ? 0 : level;  /* ...and with /FXCS low */

        /* A strobe carried over is ignored until it has been high. */
        if (i == 0)
            ignored = low & s->carried;
        ignored &= level;
        uint32_t belonging = low & ~ignored;

        uint32_t fresh = belonging & ~before;
        writes += (fresh & PULSE_IOWR) != 0;
        reads += (fresh & PULSE_IORD) != 0;
        before = belonging;

        if (overlap) {
            if (low == 0)
                overlap = false;
        } else if (low == PULSE_STROBES && belonging) {
            overlap = true;
            cand = 0;
            overlaps++;
        } else {
            if (cand && !(belonging & cand)) {
                if (i - cand_at < PULSE_MIN_READINGS) {
                    if (closing && (level & cand)) {
                        /*
                         * Only just begun as /FXCS rose, and still low: it is
                         * not counted here, and the next pulse may have it.
                         */
                        handed_on = cand;
                        if (cand == PULSE_IOWR)
                            writes--;
                        else
                            reads--;
                    } else {
                        briefs++;
                    }
                } else if (n < PULSE_MAX_ENTRIES) {
                    /* The reading before this one still had the strobe low. */
                    out[n].index = cand_at;
                    out[n].data = (uint16_t)(prev >> PULSE_D0_SHIFT);
                    out[n].flags = (uint8_t)(
                        (cand == PULSE_IORD ? ENTRY_READ : 0) |
                        ((prev >> PULSE_A1_SHIFT) & 1u ? ENTRY_A1 : 0) |
                        (n ? ENTRY_SAME_PULSE : 0));
                    n++;
                }
                cand = 0;
            }
            if (!cand && (belonging == PULSE_IOWR || belonging == PULSE_IORD)) {
                cand = belonging;
                cand_at = i;
            }
        }

        if (closing) {
            /* With no reading with /FXCS low, nothing new has been had. */
            s->carried = i ? level & ~prev & ~handed_on & PULSE_STROBES
                           : level & s->carried;
            s->n.pulses++;
            s->n.writes += writes;
            s->n.reads += reads;
            s->n.entries += n;
            s->n.rej_overlap += overlaps;
            s->n.rej_brief += briefs;
            if (writes + reads == 0)
                s->n.rej_nostrobe++;
            *n_out = n;
            return i + 1;
        }
        prev = r;
    }
}

#endif
