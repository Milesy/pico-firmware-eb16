#include "hardware/structs/m33.h"
#include "hardware/structs/sio.h"
#include "hardware/sync.h"
#include "pico/platform.h"

#include "sampler.h"

#ifdef SAMPLER_PROFILE
sampler_profile_t sampler_profile;

/* Names what a change of the control lines asks of the loop. */
static __force_inline unsigned prof_kind(const rec_t *rec, uint32_t prev,
                                         uint32_t cur)
{
    if ((prev ^ cur) & REC_FXCS) {
        if (!(cur & REC_FXCS))
            return PROF_CS_FALL;
        uint32_t n = rec->n_pending + (rec->cand == REC_SINGLE);
        return n == 0 ? PROF_CS_RISE_0 : n == 1 ? PROF_CS_RISE_1 : PROF_CS_RISE_2;
    }
    if (cur & REC_FXCS)
        return PROF_HIGH_CHANGE;
    return (prev & ~cur & REC_STROBES) ? PROF_STROBE_FALL : PROF_STROBE_RISE;
}
#endif

void __no_inline_not_in_flash_func(sampler_run)(rec_t *rec,
                                                const rec_cfg_t *cfg,
                                                ring_t *ring,
                                                volatile bool *running,
                                                const volatile bool *stop)
{
    uint32_t irq = save_and_disable_interrupts();

    /* This core's cycle counter, extended to 64 bits below. */
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;

    uint32_t high = 0;
    uint32_t prev = sio_hw->gpio_in;
    uint32_t last = m33_hw->dwt_cyccnt;

    rec_start(rec, cfg, ring, prev, last);
    *running = true;

#ifdef SAMPLER_PROFILE
    unsigned kind = PROF_IDLE;
    uint32_t last_read = m33_hw->dwt_cyccnt;
#endif

    while (!*stop) {
        uint32_t cur = sio_hw->gpio_in;
        uint32_t low = m33_hw->dwt_cyccnt;

        if (low < last)
            high++;
        last = low;
        uint64_t now = ((uint64_t)high << 32) | low;

#ifdef SAMPLER_PROFILE
        uint32_t gap = low - last_read;
        last_read = low;
        if (gap > sampler_profile.max[kind])
            sampler_profile.max[kind] = gap;
        sampler_profile.seen[kind]++;
        kind = PROF_IDLE;
#endif

        if ((cur ^ prev) & REC_CTRL_MASK) {
#ifdef SAMPLER_PROFILE
            kind = prof_kind(rec, prev, cur);
#endif
            rec_change(rec, prev, cur, now);
        } else if (now >= rec->deadline) {
            rec_tick(rec, now);
        }
        prev = cur;
    }
    restore_interrupts(irq);
}
