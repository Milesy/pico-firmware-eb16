/* Core 1's loop: reads the pins and feeds strobe recognition. */
#ifndef EB16_SAMPLER_H
#define EB16_SAMPLER_H

#include "recognize.h"

#ifdef SAMPLER_PROFILE
/* What the loop did between one read of the pins and the next. */
enum {
    PROF_IDLE,
    PROF_CS_FALL,
    PROF_STROBE_FALL,
    PROF_STROBE_RISE,
    PROF_CS_RISE_0, /* committing no entries */
    PROF_CS_RISE_1,
    PROF_CS_RISE_2,
    PROF_HIGH_CHANGE, /* a strobe changing while /FXCS is high */
    PROF_KINDS
};

typedef struct {
    uint32_t max[PROF_KINDS]; /* longest gap between reads, in cycles */
    uint32_t seen[PROF_KINDS];
} sampler_profile_t;

extern sampler_profile_t sampler_profile;
#endif

/*
 * Runs until *stop is true, with interrupts off, from RAM. `cfg` is in CPU
 * cycles. Sets *running once the first sample has been taken.
 */
void sampler_run(rec_t *rec, const rec_cfg_t *cfg, ring_t *ring,
                 volatile bool *running, const volatile bool *stop);

#endif
