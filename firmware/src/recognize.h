/*
 * Strobe recognition: a state machine fed with changes of the bus samples.
 *
 * It makes no hardware calls, so it can be tested on the laptop. A sample is
 * the value of GPIO 0..31 read in one go. The caller:
 *
 *   - calls rec_start() once with the first sample;
 *   - calls rec_change() whenever a bit in REC_CTRL_MASK differs from the
 *     sample immediately before, passing that sample as `prev`;
 *   - calls rec_tick() whenever the time reaches rec->deadline.
 *
 * `prev` is then the last sample before the change, which is where A1 and the
 * data come from when a strobe ends.
 *
 * Everything is inline so that it can be built into a loop that runs from RAM.
 */
#ifndef EB16_RECOGNIZE_H
#define EB16_RECOGNIZE_H

#include <stdbool.h>
#include <stdint.h>

#include "ring.h"

/*
 * The wiring to J4. A bench build may move the three control lines to spare
 * pins; /IORD must stay one above /IOWR.
 */
#ifndef REC_PIN_FXCS
#define REC_PIN_FXCS 2
#define REC_PIN_IOWR 3
#define REC_PIN_IORD 4
#endif
_Static_assert(REC_PIN_IORD == REC_PIN_IOWR + 1, "strobe pins are adjacent");
#define REC_PIN_A1 5
#define REC_PIN_D0 6

#define REC_FXCS (1u << REC_PIN_FXCS)
#define REC_IOWR (1u << REC_PIN_IOWR)
#define REC_IORD (1u << REC_PIN_IORD)
#define REC_A1 (1u << REC_PIN_A1)
#define REC_STROBES (REC_IOWR | REC_IORD)
#define REC_CTRL_MASK (REC_FXCS | REC_STROBES)

/* Thresholds, in nanoseconds. To be confirmed against real pulses. */
#define REC_LEAD_NS 150     /* most a strobe may fall before /FXCS */
#define REC_MIN_NS 80       /* shorter strobes are rejected */
#define REC_LONG_NS 2000    /* /FXCS low for longer is not a real pulse */
#define REC_ALIVE_NS 1000000 /* all control lines high this long: bus alive */

/* Entries held until /FXCS rises: REC_LONG_NS / REC_MIN_NS, rounded up. */
#define REC_PENDING 32

#define REC_NEVER UINT64_MAX

typedef struct {
    uint64_t lead;
    uint64_t min_width;
    uint64_t long_pulse;
    uint64_t alive;
} rec_cfg_t;

typedef struct {
    uint32_t pulses;        /* /FXCS pulses examined */
    uint32_t writes;        /* write strobes belonging to pulses */
    uint32_t reads;         /* read strobes belonging to pulses */
    uint32_t entries;       /* entries committed, including any dropped */
    uint32_t rej_nostrobe;  /* pulses with no strobe */
    uint32_t rej_long;      /* pulses far longer than a real one */
    uint32_t rej_overlap;   /* periods with both strobes low */
    uint32_t rej_brief;     /* strobes too short to be real */
    uint32_t rej_full;      /* entries beyond REC_PENDING; expected to be 0 */
} rec_counts_t;

enum { REC_UNARMED, REC_HIGH, REC_PULSE, REC_WAIT_HIGH };
enum { REC_IDLE, REC_SINGLE, REC_OVERLAP };
enum { REC_ALIVE_NO, REC_ALIVE_SEEN, REC_ALIVE_ALREADY_ON };

typedef struct {
    uint64_t t;
    uint16_t data;
    uint8_t flags;
} rec_pending_t;

typedef struct {
    rec_cfg_t cfg;
    ring_t *ring;
    uint64_t start; /* time of arming; entry times count from here */
    uint64_t deadline;

    uint8_t state;

    /* Strobes that fell while /FXCS was high and are still low. */
    uint32_t timed; /* strobe bits whose fall time is known and usable */
    uint64_t fall[2];

    /* The current pulse. */
    uint64_t pulse_start;
    uint32_t ignored; /* strobes low that do not belong to this pulse */
    uint8_t cand;     /* REC_IDLE, REC_SINGLE or REC_OVERLAP */
    uint32_t cand_bit;
    uint64_t cand_t;
    bool any_strobe;
    uint32_t n_pending;
    rec_pending_t pending[REC_PENDING];

    /* Bus-alive detection. */
    uint8_t alive; /* REC_ALIVE_* */
    bool already_on;
    uint64_t high_since; /* REC_NEVER while not all high */
    uint64_t alive_ticks;

    rec_counts_t n;
} rec_t;

#define REC_INLINE static inline __attribute__((always_inline))

REC_INLINE uint32_t rec_index(uint32_t strobe_bit)
{
    return strobe_bit == REC_IORD;
}

REC_INLINE void rec_set_deadline(rec_t *r)
{
    if (r->state == REC_PULSE)
        r->deadline = r->pulse_start + r->cfg.long_pulse + 1;
    else if (r->alive == REC_ALIVE_NO && r->high_since != REC_NEVER)
        r->deadline = r->high_since + r->cfg.alive;
    else
        r->deadline = REC_NEVER;
}

REC_INLINE void rec_track_alive(rec_t *r, uint32_t cur, uint64_t t)
{
    if (r->alive != REC_ALIVE_NO)
        return;
    if ((cur & REC_CTRL_MASK) != REC_CTRL_MASK) {
        r->high_since = REC_NEVER;
        return;
    }
    if (r->already_on) {
        /*
         * A running sampler's strobes never leave a long quiet spell, and the
         * time is not a power-on time anyway: take the first all-high sample.
         */
        r->alive_ticks = t - r->start;
        __atomic_store_n(&r->alive, REC_ALIVE_ALREADY_ON, __ATOMIC_RELEASE);
    } else if (r->high_since == REC_NEVER) {
        r->high_since = t;
    }
}

REC_INLINE void rec_count_strobe(rec_t *r, uint32_t bit)
{
    if (bit == REC_IORD)
        r->n.reads++;
    else
        r->n.writes++;
}

/* The single candidate strobe ends; `prev` is the last sample with it low. */
REC_INLINE void rec_end_candidate(rec_t *r, uint32_t prev, uint64_t t)
{
    r->cand = REC_IDLE;
    if (t - r->cand_t < r->cfg.min_width) {
        r->n.rej_brief++;
        return;
    }
    if (r->n_pending == REC_PENDING) {
        r->n.rej_full++;
        return;
    }
    rec_pending_t *p = &r->pending[r->n_pending++];
    p->t = r->cand_t - r->start;
    p->data = (uint16_t)(prev >> REC_PIN_D0);
    p->flags = (uint8_t)((r->cand_bit == REC_IORD ? ENTRY_READ : 0) |
                         ((prev >> REC_PIN_A1) & 1u ? ENTRY_A1 : 0));
}

/*
 * Follows the strobes inside a pulse. `low` has the strobe bits that are low
 * now, and `fell` those among them that have just started belonging to the
 * pulse, with their fall times in r->fall[].
 */
REC_INLINE void rec_pulse_strobes(rec_t *r, uint32_t low, uint32_t fell,
                                  uint32_t prev, uint64_t t)
{
    if (fell) {
        r->any_strobe = true;
        if (fell & REC_IOWR)
            rec_count_strobe(r, REC_IOWR);
        if (fell & REC_IORD)
            rec_count_strobe(r, REC_IORD);
    }
    uint32_t belonging = low & ~r->ignored;

    if (r->cand == REC_OVERLAP) {
        if (low == 0)
            r->cand = REC_IDLE;
        return;
    }
    if (low == REC_STROBES && belonging) {
        r->cand = REC_OVERLAP;
        r->n.rej_overlap++;
        return;
    }
    if (r->cand == REC_SINGLE &&
        (!(belonging & r->cand_bit) || (fell & r->cand_bit)))
        rec_end_candidate(r, prev, t);
    if (r->cand == REC_IDLE && (belonging == REC_IOWR || belonging == REC_IORD)) {
        r->cand = REC_SINGLE;
        r->cand_bit = belonging;
        r->cand_t = r->fall[rec_index(belonging)];
    }
}

REC_INLINE void rec_commit(rec_t *r)
{
    for (uint32_t i = 0; i < r->n_pending; i++) {
        const rec_pending_t *p = &r->pending[i];
        ring_push(r->ring, p->t, p->data,
                  (uint8_t)(p->flags | (i ? ENTRY_SAME_PULSE : 0)));
    }
    r->n.entries += r->n_pending;
    r->n_pending = 0;
}

REC_INLINE void rec_long_pulse(rec_t *r)
{
    r->n_pending = 0;
    r->cand = REC_IDLE;
    r->n.rej_long++;
    r->state = REC_WAIT_HIGH;
}

REC_INLINE void rec_start(rec_t *r, const rec_cfg_t *cfg, ring_t *ring,
                          uint32_t sample, uint64_t t)
{
    *r = (rec_t){0};
    r->cfg = *cfg;
    r->ring = ring;
    r->start = t;
    r->high_since = REC_NEVER;
    /* With the sampler off every line reads low. */
    r->already_on = (sample & REC_CTRL_MASK) != 0;
    r->state = (sample & REC_FXCS) ? REC_HIGH : REC_UNARMED;
    rec_track_alive(r, sample, t);
    rec_set_deadline(r);
}

REC_INLINE void rec_change(rec_t *r, uint32_t prev, uint32_t cur, uint64_t t)
{
    uint32_t low = ~cur & REC_STROBES;
    uint32_t fell = prev & low;    /* strobes high before, low now */
    uint32_t rose = ~prev & cur & REC_STROBES;
    bool cs_high = (cur & REC_FXCS) != 0;

    rec_track_alive(r, cur, t);
    if (fell & REC_IOWR)
        r->fall[0] = t;
    if (fell & REC_IORD)
        r->fall[1] = t;

    switch (r->state) {
    case REC_UNARMED:
        /* Strobes already low have no usable fall time. */
        if (cs_high) {
            r->state = REC_HIGH;
            r->timed = 0;
        }
        break;

    case REC_HIGH:
        if (cs_high) {
            r->timed = (r->timed | fell) & ~rose;
            break;
        }
        /* /FXCS has fallen: a pulse starts. */
        r->state = REC_PULSE;
        r->pulse_start = t;
        r->n.pulses++;
        r->ignored = 0;
        r->cand = REC_IDLE;
        r->any_strobe = false;
        r->n_pending = 0;
        {
            uint32_t joining = fell;
            uint32_t earlier = low & ~fell;
            for (uint32_t bit = REC_IOWR; bit <= REC_IORD; bit <<= 1) {
                if (!(earlier & bit))
                    continue;
                if ((r->timed & bit) &&
                    t - r->fall[rec_index(bit)] <= r->cfg.lead)
                    joining |= bit;
                else
                    r->ignored |= bit;
            }
            rec_pulse_strobes(r, low, joining, prev, t);
        }
        break;

    case REC_PULSE:
        if (t - r->pulse_start > r->cfg.long_pulse) {
            rec_long_pulse(r);
            /* Fall through to the handling of a long pulse. */
        } else if (!cs_high) {
            r->ignored &= low;
            rec_pulse_strobes(r, low, fell, prev, t);
            break;
        } else {
            if (r->cand == REC_SINGLE)
                rec_end_candidate(r, prev, t);
            if (!r->any_strobe)
                r->n.rej_nostrobe++;
            rec_commit(r);
            r->state = REC_HIGH;
            /*
             * A strobe falling in this same sample is outside the pulse and may
             * lead the next one. One already low cannot join a second pulse.
             */
            r->timed = fell;
            break;
        }
        /* fall through */

    case REC_WAIT_HIGH:
        /* Strobes are still counted, as the independent counters see them. */
        if (cs_high) {
            r->state = REC_HIGH;
            r->timed = fell;
        } else {
            if (fell & REC_IOWR)
                rec_count_strobe(r, REC_IOWR);
            if (fell & REC_IORD)
                rec_count_strobe(r, REC_IORD);
        }
        break;
    }
    rec_set_deadline(r);
}

REC_INLINE void rec_tick(rec_t *r, uint64_t t)
{
    if (t < r->deadline)
        return;
    if (r->state == REC_PULSE) {
        rec_long_pulse(r);
    } else if (r->alive == REC_ALIVE_NO && r->high_since != REC_NEVER) {
        r->alive_ticks = r->high_since - r->start;
        __atomic_store_n(&r->alive, REC_ALIVE_SEEN, __ATOMIC_RELEASE);
    }
    rec_set_deadline(r);
}

#endif
