#include <string.h>

#include "hardware/structs/sio.h"
#include "hardware/sync.h"
#include "pico/platform.h"

#include "recorder.h"
#include "sysclock.h"

#define CYCLES_PER_MS (SYSCLOCK_HZ / 1000u)
/* Pulses and times may differ this long while a pulse is being captured. */
#define PAIRING_CYCLES CYCLES_PER_MS
/* How far the time base stays behind the timer while nothing arrives. */
#define IDLE_MARGIN CYCLES_PER_MS

void recorder_start(recorder_t *r, capture_t *capture, ring_t *entries)
{
    /* Field by field: the whole is too large to build on the stack. */
    memset(r, 0, sizeof *r);
    r->capture = capture;
    r->entries = entries;

    /* The markers go in while DMA is stopped. */
    capture_stop(capture);
    reader_init(&r->readings, capture_readings, CAPTURE_SLOTS,
                READER_MARK_READING);
    reader_init(&r->times, capture_times, CAPTURE_SLOTS, READER_MARK_TIME);
    alive_init(&r->alive, CYCLES_PER_MS);
    r->start = timer1_hw->timerawl; /* no pulse can be timed before this */
    r->clock.base = r->start;
    capture_start(capture);
}

static __force_inline uint32_t stall_bits(const capture_t *c)
{
    uint32_t flags = c->pio->fdebug >> PIO_FDEBUG_RXSTALL_LSB;

    return (flags & (1u << c->sm_read) ? LOST_READ_QUEUE : 0) |
           (flags & (1u << c->sm_time) ? LOST_TIME_QUEUE : 0);
}

static __force_inline uint32_t ring_bits(recorder_t *r)
{
    return (reader_check(&r->readings) ? 0 : LOST_READ_RING) |
           (reader_check(&r->times) ? 0 : LOST_TIME_RING);
}

/*
 * What waits in a ring. DMA moves its write address on as it issues a write,
 * so the address is read a second time to give that write time to land.
 */
static __force_inline uint32_t waiting_in(const reader_t *reader,
                                          io_rw_32 *write_addr,
                                          volatile uint32_t *ring)
{
    uint32_t next = (uint32_t)((*write_addr - (uintptr_t)ring) / 4u);

    (void)*write_addr;
    __dmb();
    return reader_waiting(reader, next);
}

void __no_inline_not_in_flash_func(recorder_run)(recorder_t *r)
{
    const capture_t *c = r->capture;
    io_rw_32 *readings_at = &dma_hw->ch[c->dma_read].write_addr;
    io_rw_32 *times_at = &dma_hw->ch[c->dma_time].write_addr;
    pulse_entry_t out[PULSE_MAX_ENTRIES];
    /*
     * Write positions seen on an earlier pass. What lies before them has had
     * time to land, so the fast path needs no second look.
     */
    uint32_t readings_seen = 0, times_seen = 0;
    uint32_t unpaired_since = 0;
    bool unpaired = false, failed = false;
    uint32_t irq = save_and_disable_interrupts();

    r->running = true;
    for (;;) {
        /* Looked at on every pass, so that the backlog is not understated. */
        uint32_t next = (uint32_t)((*readings_at -
                                    (uintptr_t)capture_readings) / 4u);
        uint32_t backlog = reader_waiting(&r->readings, next);

        if (backlog > r->most_waiting)
            r->most_waiting = backlog;

        uint32_t readings = reader_waiting(&r->readings, readings_seen);
        uint32_t times = reader_waiting(&r->times, times_seen);
        __compiler_memory_barrier();
        readings_seen = next;

        /* A pulse is taken only once its time is there too. */
        if (readings && times && !r->hold && !failed) {
            uint32_t n;
            uint32_t carried = r->pulses.carried;
            uint32_t nostrobe = r->pulses.n.rej_nostrobe;
            uint32_t used = pulse_decode(&r->pulses, capture_readings,
                                         CAPTURE_SLOTS - 1, r->readings.at,
                                         readings, out, &n);
            if (used) {
                uint32_t count = capture_times[r->times.at];
                uint32_t first = r->readings.at;
                /* A strobe carried into this pulse, low in its first reading? */
                bool ignored = !(capture_readings[first] & PULSE_FXCS) &&
                               (carried & ~capture_readings[first]);
                diag_t *d = NULL;
                if (ignored || r->pulses.n.rej_nostrobe != nostrobe) {
                    if (r->suspicious < DIAG_RECORDS) {
                        d = &r->diag[r->suspicious];
                        d->pulse = r->pulses.n.pulses - 1;
                        d->length = used;
                        d->carried = carried;
                        d->before_ticks = r->tail_ticks;
                        for (uint32_t k = 0; k < DIAG_BEFORE; k++)
                            ((volatile uint32_t *)d->before)[k] = r->tail[k];
                        for (uint32_t k = 0; k < DIAG_READINGS; k++)
                            ((volatile uint32_t *)d->readings)[k] =
                                k < used ? capture_readings[(first + k) &
                                                            (CAPTURE_SLOTS - 1)]
                                         : 0;
                    }
                    r->suspicious++;
                }
                /* Kept before consuming puts a marker on the closing one. */
                for (uint32_t k = 0; k < DIAG_BEFORE; k++)
                    ((volatile uint32_t *)r->tail)[k] =
                        used + k >= DIAG_BEFORE
                            ? capture_readings[(first + used + k - DIAG_BEFORE) &
                                               (CAPTURE_SLOTS - 1)]
                            : 0;
                bool good = reader_consume(&r->readings, used);
                good = reader_consume(&r->times, 1) && good;
                if (!good) {
                    /* Nothing from here on can be trusted. */
                    r->lost |= ring_bits(r);
                    failed = true;
                    continue;
                }
                uint64_t when = timebase_extend(&r->clock, count) - r->start;
                r->tail_ticks = when;
                if (d)
                    d->ticks = when;
                for (uint32_t i = 0; i < n; i++)
                    ring_push(r->entries, when + pulse_offset(out[i].index),
                              out[i].data, out[i].flags);
                unpaired = false;
                /* The times are looked at again only once these are used. */
                if (times == 1)
                    times_seen = (uint32_t)((*times_at -
                                             (uintptr_t)capture_times) / 4u);
                continue;
            }
        }

        /*
         * Nothing could be decoded from what had been seen. Look again, giving
         * the writes time to land, and decode that on the next pass.
         */
        uint32_t fresh_readings = waiting_in(&r->readings, readings_at,
                                             capture_readings);
        uint32_t fresh_times = waiting_in(&r->times, times_at, capture_times);
        bool more = !r->hold && !failed &&
                    (fresh_readings > readings || fresh_times > times);
        readings_seen = (r->readings.at + fresh_readings) & r->readings.mask;
        times_seen = (r->times.at + fresh_times) & r->times.mask;
        if (more)
            continue;
        readings = fresh_readings;
        times = fresh_times;

        /* Nothing to decode just now. */
        uint32_t now = timer1_hw->timerawl;
        uint32_t lost = stall_bits(c);

        if (!r->hold) {
            lost |= ring_bits(r);

            /* Read the timer before looking: see timebase_idle(). */
            if (!waiting_in(&r->times, times_at, capture_times))
                timebase_idle(&r->clock, now, IDLE_MARGIN);

            if (r->alive.state == ALIVE_NO)
                alive_observe(&r->alive,
                              (sio_hw->gpio_in >> c->pin_base) & ALIVE_LINES,
                              timebase_at(&r->clock, timer1_hw->timerawl));

            /*
             * With one of the two used up and the other not, for longer than
             * any pulse lasts, they no longer match.
             */
            readings = waiting_in(&r->readings, readings_at, capture_readings);
            times = waiting_in(&r->times, times_at, capture_times);
            if ((readings == 0) == (times == 0)) {
                unpaired = false;
            } else if (!unpaired) {
                unpaired = true;
                unpaired_since = now;
            } else if (now - unpaired_since > PAIRING_CYCLES && !r->stop) {
                lost |= LOST_PAIRING;
            }
        }
        r->lost |= lost;
        if (lost & (LOST_READ_RING | LOST_TIME_RING))
            failed = true;

        if (r->stop && !r->hold)
            break; /* whatever is left is a pulse that was not finished */
    }
    restore_interrupts(irq);
    r->done = true;
}
