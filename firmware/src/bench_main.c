/*
 * TEST BUILD ONLY. Checks capture and decoding, running together, against
 * signals it generates itself.
 *
 * It drives GPIO 0, 1, 26, 27 and 28. Nothing must be connected to them.
 * Capture starts at GPIO 26, so that GPIO 26-28 are /FXCS, /IOWR and /IORD
 * and, with the numbering wrapping at 31, GPIO 0 and 1 are D2 and D3. GPIO
 * 2..21 are set up exactly as in the recorder and are never driven, so J4 may
 * stay wired with the sampler off.
 *
 * Core 1 decodes while the signals are captured; core 0 generates them, takes
 * the entries as they come and keeps USB busy. Over USB serial:
 *   r  live pattern trials          f  forced losses
 *   t  times over more than 70 s    a  bus-alive and sampler-off cases
 *   c  the cases where the independent counts and the decoder's may differ
 *   S  the recorder itself, as the laptop sees it ("start", "stop"), with
 *      the commands "gen flood", "gen burst" and "gen heavy" to generate
 *      signals, and "exit". tests/pico_session.py drives this.
 *   p  pin and clock reports
 */
#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "pico/multicore.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include "bench_gen.pio.h"
#include "capture.h"
#include "counters.h"
#include "pins.h"
#include "recorder.h"
#include "session.h"
#include "sysclock.h"

#define CAPTURE_BASE 26
#define GEN_PINS_MASK ((1u << 0) | (1u << 1) | (1u << 26) | (1u << 27) | (1u << 28))
_Static_assert((GEN_PINS_MASK & (((1u << PINS_COUNT) - 1u) << PINS_FIRST)) == 0,
               "the generator must never use a J4 pin");

#define TRIALS 500
#define REPLAYS 5 /* of one pattern, within one recording */
#define REPS 40
#define MAX_WORDS (REPS * 104 + 64)
#define MAX_EXPECTED (REPS * 12 + 8)
#define ENTRY_CAPACITY 4096u /* for the tests without the USB protocol */
#define SESSION_CAPACITY 32768u /* the recorder's own */

static capture_t capture;
static PIO gen_pio;
static uint gen_sm;
static int dma_gen;
static ring_slot_t entry_slots[SESSION_CAPACITY];
static session_t session;
/* One decoder for both kinds of test: there is not room for two. */
#define recorder session.recorder
static ring_t entry_ring;
static counters_t counters;

/* ---- the pattern and what it should give ------------------------------- */

#define CS PULSE_FXCS
#define WR PULSE_IOWR
#define RD PULSE_IORD

typedef struct {
    /*
     * The time the entry should have: when the strobe fell, or when /FXCS did
     * if the strobe was already low by then.
     */
    uint32_t cycle;
    uint16_t d; /* D3, D2 */
    uint8_t flags;
} expected_t;

static uint32_t words[MAX_WORDS];
static expected_t expected[MAX_EXPECTED];
static unsigned n_words, n_expected, n_pulses, n_long, n_overlap, n_brief, n_unseen_reads;
static uint32_t gen_cycles, rng = 99;
static unsigned data;

static uint32_t random_u32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static uint32_t cyc(uint32_t ns)
{
    return (uint32_t)(((uint64_t)ns * clock_get_hz(clk_sys) + 500000000u) /
                      1000000000u);
}

static void seg_cycles(unsigned low, uint32_t cycles)
{
    hard_assert(cycles >= 3 && n_words < MAX_WORDS);
    words[n_words++] = ((7u & ~low) | (data << 6)) | ((cycles - 3) << 8);
    gen_cycles += cycles;
}

static void seg(unsigned low, uint32_t ns) { seg_cycles(low, cyc(ns)); }

/*
 * To be called just before the segment in which the strobe falls. `lead_ns` is
 * how long after that /FXCS falls, for a strobe that falls before it.
 */
static void expect(unsigned flags, uint32_t lead_ns)
{
    hard_assert(n_expected < MAX_EXPECTED);
    expected[n_expected++] = (expected_t){
        gen_cycles + (lead_ns ? cyc(lead_ns) : 0), (uint16_t)data,
        (uint8_t)flags};
}

static void new_data(void) { data = (data + 1 + random_u32() % 3) & 3; }

/*
 * Capture starts its readings at each /FXCS fall, on the same clock as the
 * generator, so quiet times between pulses do not move strobes against the
 * readings within a pulse. These extra cycles, more than the 6 between
 * readings in all, do.
 */
static uint32_t jitter(void) { return random_u32() % 7u; }

static void seg_jittered(unsigned low, uint32_t ns)
{
    seg_cycles(low, cyc(ns) + jitter());
}

/*
 * After a strobe ends: new data at that very instant, or 20 ns later. Lasts at
 * least `ns`.
 */
static void after_strobe(unsigned low, uint32_t ns)
{
    if (random_u32() & 1) {
        new_data();
        seg_jittered(low, ns);
    } else {
        seg(low, 20);
        new_data();
        seg_cycles(low, cyc(ns) - cyc(20) + jitter());
    }
}

static void quiet(uint32_t ns)
{
    seg_cycles(0, cyc(ns) + random_u32() % 12u);
}

static void build_pattern(void)
{
    n_words = n_expected = n_pulses = n_long = n_overlap = n_brief = 0;
    n_unseen_reads = 0;
    gen_cycles = 0;
    data = 0;
    seg(0, 2000);

    for (unsigned i = 0; i < REPS; i++) {
        /*
         * A long quiet time in each repetition holds the average to about
         * 3 million readings a second, below what the decoder can keep up for
         * ever (about 3.8 million). It must grow as cases are added here. The
         * 700-pulse burst tests a higher rate for a short time.
         */
        seg(0, 42000);
        quiet(800);

        /* Write then read, 80 ns apart; the write falls with /FXCS. */
        expect(0, 0);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        expect(ENTRY_READ | ENTRY_SAME_PULSE, 0);
        seg(CS | RD, 250);
        after_strobe(CS, 80);
        n_pulses++;

        /* /FXCS high 0.25 us, ending with a write 80 ns before it falls. */
        seg(0, 170);
        expect(0, 80);
        seg(WR, 80);
        seg(CS | WR, 170);
        after_strobe(CS, 170);
        n_pulses++;
        quiet(500);

        /* Two writes, 80 ns apart. */
        seg_jittered(CS, 40);
        expect(0, 0);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        expect(ENTRY_SAME_PULSE, 0);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        n_pulses++;
        quiet(400);

        /* Other devices' strobes while /FXCS is high. */
        seg(RD, 250);
        after_strobe(0, 200);
        seg(WR, 250);
        after_strobe(0, 400);

        /* A read 250 ns before /FXCS. */
        expect(ENTRY_READ, 250);
        seg(RD, 250);
        seg(CS | RD, 150);
        after_strobe(CS, 120);
        n_pulses++;
        quiet(500);

        /* A write 1 us before /FXCS. */
        expect(0, 1000);
        seg(WR, 1000);
        seg(CS | WR, 150);
        after_strobe(CS, 120);
        n_pulses++;
        quiet(500);

        /* A strobe that ends just before /FXCS falls: nothing. */
        seg(WR, 200);
        after_strobe(0, 80);
        seg(CS, 300);
        n_pulses++;
        quiet(500);

        /* A strobe still low when /FXCS rises, carried into the next pulse. */
        seg(CS, 80);
        expect(ENTRY_READ, 0);
        seg(CS | RD, 250);
        seg(RD, 300);
        seg(CS | RD, 200);
        after_strobe(CS, 100);
        n_pulses += 2;
        quiet(500);

        /* A clean write, then both strobes low together. */
        seg_jittered(CS, 40);
        expect(0, 0);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        seg(CS | WR | RD, 150);
        after_strobe(CS, 80);
        n_pulses++;
        n_overlap++;
        quiet(500);

        /* A clean read, then a write too brief to be real. */
        seg_jittered(CS, 40);
        expect(ENTRY_READ, 0);
        seg(CS | RD, 250);
        after_strobe(CS, 80);
        seg(CS | WR, 27);
        seg(CS, 150);
        n_pulses++;
        n_brief++;
        quiet(500);

        /*
         * As seen on the sampler: a write strobe falls, /FXCS falls, comes
         * back high for a moment and falls again for the real pulse. The low
         * time of the bounce varies, so that it is seen in no reading or in
         * one or two. One write, whichever way.
         */
        {
            uint32_t bounce = 3u + random_u32() % 7u;

            seg(WR, 80);
            expect(0, 80);
            seg_cycles(CS | WR, bounce);
            seg(WR, 60);
            seg(CS | WR, 150);
            after_strobe(CS, 120);
            n_pulses += 2;
            quiet(500);
        }
    }

    /* One pulse far too long, with a complete strobe inside it. */
    seg(CS, 100);
    seg(CS | WR, 250);
    seg(CS, 5000);
    /* Late in it, a strobe the decoder no longer sees: only counted. */
    seg(CS | RD, 250);
    seg(CS, 300);
    n_unseen_reads++;
    seg(0, 2000);
    n_pulses++;
    n_long++;
    data = 0;
    seg(0, 1000);
}

/* ---- running ----------------------------------------------------------- */

static uint32_t filler;

static void gen_init(void)
{
    gen_pio = pio1;
    gen_sm = (uint)pio_claim_unused_sm(gen_pio, true);
    dma_gen = dma_claim_unused_channel(true);
    uint offset = pio_add_program(gen_pio, &bench_gen_program);
    pio_sm_config c = bench_gen_program_get_default_config(offset);

    sm_config_set_out_pins(&c, 26, 8);
    sm_config_set_out_shift(&c, true, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_set_pins_with_mask(gen_pio, gen_sm,
                              (1u << 26) | (1u << 27) | (1u << 28),
                              GEN_PINS_MASK);
    pio_sm_set_pindirs_with_mask(gen_pio, gen_sm, GEN_PINS_MASK, GEN_PINS_MASK);
    pio_gpio_init(gen_pio, 0);
    pio_gpio_init(gen_pio, 1);
    pio_gpio_init(gen_pio, 26);
    pio_gpio_init(gen_pio, 27);
    pio_gpio_init(gen_pio, 28);
    pio_sm_init(gen_pio, gen_sm, offset, &c);
    pio_sm_set_enabled(gen_pio, gen_sm, true);
}

/* ---- recording while the pattern plays --------------------------------- */

typedef struct {
    uint32_t got;       /* entries taken in this recording */
    uint32_t replays;   /* how many were played */
    uint32_t mismatched, order_errors;
    int32_t worst_spread; /* cycles, within one replay */
    uint64_t first_ticks[64]; /* the first entry of each replay */
    uint64_t last_ticks;
    uint32_t first_cycle;
    int32_t low, high;
} live_t;

static live_t live;

/* Compares one entry, as it arrives, with what should come at that point. */
static void check_entry(const entry_t *e)
{
    uint32_t k = live.got % n_expected, replay = live.got / n_expected;
    const expected_t *want = &expected[k];

    if (e->seq != live.got || e->ticks < live.last_ticks)
        live.order_errors++;
    live.last_ticks = e->ticks;
    /* D2 and D3 are generated; the other data bits and A1 read low. */
    if (e->flags != want->flags || ((e->data >> 2) & 3u) != want->d ||
        (e->data & ~0xcu) != 0)
        live.mismatched++;

    if (k == 0) {
        if (replay < 64)
            live.first_ticks[replay] = e->ticks;
        live.first_cycle = want->cycle;
        live.low = live.high = 0;
    } else {
        int32_t error =
            (int32_t)((int64_t)(e->ticks - live.first_ticks[replay % 64]) -
                      (int64_t)(want->cycle - live.first_cycle));
        if (error < live.low)
            live.low = error;
        if (error > live.high)
            live.high = error;
        if (live.high - live.low > live.worst_spread)
            live.worst_spread = live.high - live.low;
    }
    live.got++;
}

static void drain(void)
{
    entry_t e;

    while (ring_pop(&entry_ring, &e))
        check_entry(&e);
}

static void core1_main(void)
{
    recorder_run(&recorder);
    for (;;)
        __wfe();
}

static void record_start(void)
{
    live = (live_t){0};
    ring_init(&entry_ring, entry_slots, ENTRY_CAPACITY);
    multicore_reset_core1();
    counters_start(&counters);
    recorder_start(&recorder, &capture, &entry_ring);
    multicore_launch_core1(core1_main);
    while (!recorder.running)
        tight_loop_contents();
}

static void record_stop(void)
{
    busy_wait_ms(5);
    drain();
    recorder.stop = true;
    while (!recorder.done)
        drain();
    capture_stop(&capture);
    drain();
}

/* Waits, taking entries as they arrive. */
static void wait_us(uint32_t us)
{
    absolute_time_t until = make_timeout_time_us(us);

    do {
        drain();
    } while (!time_reached(until));
}

/* Plays the pattern, taking entries and keeping USB busy meanwhile. */
static void replay(void)
{
    dma_channel_config d = dma_channel_get_default_config((uint)dma_gen);
    channel_config_set_dreq(&d, pio_get_dreq(gen_pio, gen_sm, true));
    dma_channel_configure((uint)dma_gen, &d, &gen_pio->txf[gen_sm], words,
                          n_words, true);
    absolute_time_t report = get_absolute_time();
    while (dma_channel_is_busy((uint)dma_gen)) {
        drain();
        if (time_reached(report)) {
            printf("# busy %08lu ....................................\n",
                   (unsigned long)filler++);
            report = make_timeout_time_us(100);
        }
    }
    /* A reading while everything runs: it must not disturb the counts. */
    (void)counters_read(&counters);
    live.replays++;
    wait_us(100);
}

static bool report_start(void)
{
    bool pins = pins_report();
    bool clock = sysclock_report();

    return pins && clock;
}

/* True if a finished recording holds exactly the replays played. */
static bool record_exact(bool say)
{
    const pulse_counts_t *n = &recorder.pulses.n;
    uint32_t p = live.replays, writes = n_long + n_overlap, reads = n_overlap;

    for (unsigned i = 0; i < n_expected; i++)
        (expected[i].flags & ENTRY_READ ? reads++ : writes++);

    /*
     * A brief write is seen in one reading, or falls between two and is not
     * seen at all; either way it must give no entry. Three pulses in each
     * repetition have no strobe of their own: the one that only ends, the one
     * with a carried strobe, and one half of the bounce.
     */
    bool ok = recorder.lost == 0 && entry_ring.dropped == 0 &&
              live.got == p * n_expected && live.mismatched == 0 &&
              live.order_errors == 0 && n->pulses == p * n_pulses &&
              n->entries == p * n_expected && n->reads == p * reads &&
              n->writes - p * writes == n->rej_brief &&
              n->rej_brief <= p * n_brief && n->rej_overlap == p * n_overlap &&
              n->rej_long == p * n_long && n->rej_nostrobe == p * 3 * REPS;
    /*
     * The independent counts see every strobe sent: also the brief ones the
     * readings miss, and the one late in each overlong pulse.
     */
    counter_values_t c = counters_read(&counters);
    bool counted = c.pulses == p * n_pulses &&
                   c.writes == p * (writes + n_brief) &&
                   c.reads == p * (reads + n_unseen_reads);
    if (say || !counted)
        printf("\n# PIO counts pulses=%lu/%lu writes=%lu/%lu reads=%lu/%lu\n",
               (unsigned long)c.pulses, (unsigned long)(p * n_pulses),
               (unsigned long)c.writes, (unsigned long)(p * (writes + n_brief)),
               (unsigned long)c.reads,
               (unsigned long)(p * (reads + n_unseen_reads)));
    ok = ok && counted;
    if (say || !ok)
        printf("\n# lost=0x%lx dropped=%lu entries=%lu/%lu mismatched=%lu "
               "order_errors=%lu pulses=%lu/%lu writes=%lu/%lu+briefs "
               "reads=%lu/%lu overlap=%lu/%lu brief=%lu long=%lu/%lu "
               "nostrobe=%lu/%lu\n",
               (unsigned long)recorder.lost,
               (unsigned long)entry_ring.dropped, (unsigned long)live.got,
               (unsigned long)(p * n_expected), (unsigned long)live.mismatched,
               (unsigned long)live.order_errors, (unsigned long)n->pulses,
               (unsigned long)(p * n_pulses), (unsigned long)n->writes,
               (unsigned long)(p * writes), (unsigned long)n->reads,
               (unsigned long)(p * reads), (unsigned long)n->rej_overlap,
               (unsigned long)(p * n_overlap), (unsigned long)n->rej_brief,
               (unsigned long)n->rej_long, (unsigned long)(p * n_long),
               (unsigned long)n->rej_nostrobe, (unsigned long)(p * 3 * REPS));
    return ok;
}

static uint32_t cycles_to_ns(uint64_t cycles)
{
    return (uint32_t)(cycles * 1000000000u / clock_get_hz(clk_sys));
}

static void run_trials(void)
{
    uint64_t pulses = 0, entries = 0, briefs = 0;
    uint32_t bad = 0, most = 0, shown = 0;
    uint64_t briefs_sent = 0;
    int32_t spread = 0;
    absolute_time_t began = get_absolute_time();

    for (unsigned trial = 0; trial < TRIALS; trial++) {
        build_pattern();
        record_start();
        busy_wait_us(1 + random_u32() % 20u);
        for (int i = 0; i < REPLAYS; i++)
            replay();
        record_stop();
        if (!record_exact(false)) {
            bad++;
            if (++shown >= 5)
                break;
        }
        pulses += recorder.pulses.n.pulses;
        entries += live.got;
        briefs += recorder.pulses.n.rej_brief;
        briefs_sent += (uint64_t)n_brief * REPLAYS;
        if (recorder.most_waiting > most)
            most = recorder.most_waiting;
        if (live.worst_spread > spread)
            spread = live.worst_spread;
    }
    uint32_t spread_ns = cycles_to_ns((uint64_t)spread);
    printf("\n# RESULT live trials=%d bad=%lu pulses=%llu entries=%llu "
           "briefs_rejected=%llu of %llu sent seconds=%lld\n",
           TRIALS, (unsigned long)bad, pulses, entries, briefs, briefs_sent,
           absolute_time_diff_us(began, get_absolute_time()) / 1000000);
    printf("# highest backlog: %lu readings of %u\n", (unsigned long)most,
           CAPTURE_SLOTS);
    printf("# timing worst_spread_ns=%lu (limit 200)\n",
           (unsigned long)spread_ns);
    printf("# VERDICT live=%s\n",
           bad == 0 && pulses >= 1000000 && spread_ns <= 200 ? "pass" : "FAIL");
}

/* Each way of losing captured data, forced; then a run that must be clean. */
static bool forced(const char *what, uint32_t want, uint32_t may_also,
                   int dma_to_stop, unsigned held_replays)
{
    build_pattern();
    record_start();
    if (dma_to_stop >= 0)
        hw_clear_bits(&dma_hw->ch[dma_to_stop].al1_ctrl,
                      DMA_CH0_CTRL_TRIG_EN_BITS);
    recorder.hold = held_replays != 0;
    for (unsigned i = 0; i < (held_replays ? held_replays : 1); i++)
        replay();
    wait_us(3000);
    recorder.hold = false;
    wait_us(3000);
    uint32_t lost = recorder.lost;
    record_stop();
    lost |= recorder.lost;
    bool found = (lost & want) == want && !(lost & ~(want | may_also));
    printf("\n# %-24s lost=0x%02lx want=0x%02lx may_also=0x%02lx %s\n", what,
           (unsigned long)lost, (unsigned long)want, (unsigned long)may_also,
           found ? "detected" : "WRONG");

    /* A normal run next: no report must be left over or false. */
    build_pattern();
    record_start();
    replay();
    record_stop();
    bool clean = record_exact(false);
    printf("\n# %-24s following normal run lost=0x%02lx %s\n", what,
           (unsigned long)recorder.lost, clean ? "clean" : "WRONG");
    return found && clean;
}

static void run_forced(void)
{
    bool ok = true;

    /* Stopping a DMA channel leaves its state machine's queue to fill. */
    ok &= forced("reading queue stall", LOST_READ_QUEUE, LOST_PAIRING,
                 capture.dma_read, 0);
    ok &= forced("pulse-time queue stall", LOST_TIME_QUEUE, LOST_PAIRING,
                 capture.dma_take, 0);
    /* The decoder holds off: 3 replays overfill the readings ring only. */
    ok &= forced("readings ring overrun", LOST_READ_RING, LOST_PAIRING, -1, 3);
    /* 22 replays hold more than 8192 pulses, so both rings are overrun. */
    ok &= forced("pulse-time ring overrun", LOST_READ_RING | LOST_TIME_RING,
                 LOST_PAIRING, -1, 22);
    printf("# VERDICT forced_losses=%s\n", ok ? "pass" : "FAIL");
}

/*
 * Replays 35 s and then 40 s apart, in silence longer than the timer's wrap.
 * The time between the replays' first entries is compared with the 1 us
 * system timer, which counts separately.
 */
static void run_long(void)
{
    static const uint32_t silence_s[] = {0, 35, 40, 1};
    uint64_t started_us[4];

    build_pattern();
    record_start();
    for (int i = 0; i < 4; i++) {
        for (uint32_t s = 0; s < silence_s[i]; s++) {
            wait_us(1000000);
            printf("# waiting\n");
        }
        started_us[i] = time_us_64();
        replay();
    }
    record_stop();
    bool ok = record_exact(true);
    uint32_t hz = clock_get_hz(clk_sys);
    for (int i = 1; i < 4; i++) {
        long long by_entries = (long long)((live.first_ticks[i] -
                                            live.first_ticks[0]) *
                                           1000000u / hz);
        long long by_clock = (long long)(started_us[i] - started_us[0]);
        long long diff = by_entries - by_clock;
        printf("# replay %d: after %lld us by entry times, %lld us by the "
               "system timer, difference %lld us\n",
               i, by_entries, by_clock, diff);
        ok = ok && diff > -100 && diff < 100;
    }
    long long total = (long long)(live.last_ticks * 1000000u / hz) / 1000000;
    printf("# last entry %lld s after the start; wraps every %llu s\n", total,
           (1ull << 32) / hz);
    printf("# VERDICT long_times=%s\n", ok && total > 70 ? "pass" : "FAIL");
}

/* Puts the pins at one level and leaves them there. */
static void pins_to(unsigned levels)
{
    static uint32_t word;

    word = levels | ((cyc(1000) - 3) << 8);
    dma_channel_config d = dma_channel_get_default_config((uint)dma_gen);
    channel_config_set_dreq(&d, pio_get_dreq(gen_pio, gen_sm, true));
    dma_channel_configure((uint)dma_gen, &d, &gen_pio->txf[gen_sm], &word, 1,
                          true);
    dma_channel_wait_for_finish_blocking((uint)dma_gen);
}

/* Microseconds from the start of the recording to the bus-alive time. */
static long long alive_us(void)
{
    return (long long)((recorder.alive.at - recorder.start) * 1000000u /
                       clock_get_hz(clk_sys));
}

static bool near(long long got, long long want)
{
    return got - want > -100 && got - want < 100;
}

static void run_alive(void)
{
    bool ok = true, one;

    data = 0;
    build_pattern();

    /* Sampler off: every line low before and during the recording. */
    pins_to(0);
    record_start();
    uint64_t armed_us = time_us_64();
    wait_us(3000000);
    one = recorder.alive.state == ALIVE_NO && recorder.pulses.n.pulses == 0 &&
          capture_readings_next(&capture) == 0 &&
          capture_times_next(&capture) == 0 && recorder.lost == 0;
    printf("\n# off for 3 s: alive=%d pulses=%lu readings=%lu lost=0x%lx %s\n",
           recorder.alive.state, (unsigned long)recorder.pulses.n.pulses,
           (unsigned long)capture_readings_next(&capture),
           (unsigned long)recorder.lost, one ? "ok" : "WRONG");
    ok &= one;

    /* Then switched on, 3 s after arming, and traffic 10 ms later. */
    long long on_us = (long long)(time_us_64() - armed_us);
    pins_to(7);
    wait_us(10000);
    replay();
    record_stop();
    one = recorder.alive.state == ALIVE_SEEN && near(alive_us(), on_us) &&
          record_exact(false);
    printf("\n# switched on: alive=%d at %lld us, lines raised at about %lld "
           "us %s\n",
           recorder.alive.state, alive_us(), on_us, one ? "ok" : "WRONG");
    ok &= one;

    /* Chatter: high for 0.3 ms, low, then high for good. */
    pins_to(0);
    record_start();
    uint64_t t0 = time_us_64();
    wait_us(5000);
    pins_to(7);
    wait_us(300);
    pins_to(0);
    wait_us(5000);
    long long second = (long long)(time_us_64() - t0);
    pins_to(7);
    wait_us(5000);
    long long at = alive_us();
    /* Power-off: /FXCS falls and stays low. */
    pins_to(0);
    wait_us(1000000);
    record_stop();
    one = recorder.alive.state == ALIVE_SEEN && near(at, second);
    printf("\n# chatter: alive=%d at %lld us, lasting rise at about %lld us "
           "%s\n",
           recorder.alive.state, at, second, one ? "ok" : "WRONG");
    ok &= one;
    /*
     * The two earlier falls of the lines and the last are three pulses cut
     * off at 64 readings or, when short, none at all: no entry from any.
     */
    one = live.got == 0 && recorder.pulses.n.entries == 0 &&
          recorder.lost == 0;
    printf("# falls and stays low: pulses=%lu long=%lu entries=%lu lost=0x%lx "
           "%s\n",
           (unsigned long)recorder.pulses.n.pulses,
           (unsigned long)recorder.pulses.n.rej_long,
           (unsigned long)recorder.pulses.n.entries,
           (unsigned long)recorder.lost, one ? "ok" : "WRONG");
    ok &= one;

    /* Armed with the sampler already on and traffic running. */
    pins_to(7);
    record_start();
    replay();
    record_stop();
    one = recorder.alive.state == ALIVE_ALREADY_ON && alive_us() < 1000 &&
          record_exact(false);
    printf("\n# already on: alive=%d at %lld us %s\n", recorder.alive.state,
           alive_us(), one ? "ok" : "WRONG");
    ok &= one;
    printf("# VERDICT alive_and_off=%s\n", ok ? "pass" : "FAIL");
}

typedef struct {
    unsigned low;
    uint32_t ns;
} step_t;

/*
 * One short case: the levels before anything starts, then some steps. Checks
 * the independent counts and the decoder's.
 */
static bool counted_case(const char *what, unsigned before, const step_t *steps,
                         int n_steps, counter_values_t pio,
                         counter_values_t decoder)
{
    data = 0;
    n_words = 0;
    gen_cycles = 0;
    for (int i = 0; i < n_steps; i++)
        seg(steps[i].low, steps[i].ns);
    seg(0, 1000);
    n_expected = 1; /* so that taking entries has something to divide by */

    pins_to(7u & ~before);
    record_start();
    busy_wait_ms(5);
    dma_channel_config d = dma_channel_get_default_config((uint)dma_gen);
    channel_config_set_dreq(&d, pio_get_dreq(gen_pio, gen_sm, true));
    dma_channel_configure((uint)dma_gen, &d, &gen_pio->txf[gen_sm], words,
                          n_words, true);
    dma_channel_wait_for_finish_blocking((uint)dma_gen);
    record_stop();

    counter_values_t c = counters_read(&counters);
    const pulse_counts_t *n = &recorder.pulses.n;
    bool ok = c.pulses == pio.pulses && c.writes == pio.writes &&
              c.reads == pio.reads && n->pulses == decoder.pulses &&
              n->writes == decoder.writes && n->reads == decoder.reads &&
              recorder.lost == 0;
    printf("# %-38s PIO %lu/%lu/%lu decoder %lu/%lu/%lu lost=0x%lx %s\n", what,
           (unsigned long)c.pulses, (unsigned long)c.writes,
           (unsigned long)c.reads, (unsigned long)n->pulses,
           (unsigned long)n->writes, (unsigned long)n->reads,
           (unsigned long)recorder.lost, ok ? "as expected" : "WRONG");
    return ok;
}

#define CASE(name, before, pio_, dec_, ...)                                 \
    do {                                                                    \
        static const step_t steps[] = {__VA_ARGS__};                        \
        ok &= counted_case(name, before, steps,                             \
                           (int)(sizeof steps / sizeof steps[0]),           \
                           (counter_values_t)pio_, (counter_values_t)dec_); \
    } while (0)
#define N3(p, w, r) {p, w, r}

static void run_count_cases(void)
{
    bool ok = true;

    printf("# counts are pulses/writes/reads\n");
    CASE("strobe inside a pulse", 0, N3(1, 1, 0), N3(1, 1, 0),
         {0, 500}, {CS, 100}, {CS | WR, 250}, {CS, 100});
    CASE("strobe leading by 1 us", 0, N3(1, 0, 1), N3(1, 0, 1),
         {0, 500}, {RD, 1000}, {CS | RD, 150}, {CS, 100});
    CASE("strobe ends before /FXCS falls", 0, N3(1, 0, 0), N3(1, 0, 0),
         {0, 500}, {WR, 250}, {0, 80}, {CS, 300});
    CASE("strobes with /FXCS high throughout", 0, N3(0, 0, 0), N3(0, 0, 0),
         {0, 500}, {WR, 250}, {0, 300}, {RD, 250}, {0, 300});
    CASE("carried into the next pulse", 0, N3(2, 0, 1), N3(2, 0, 1),
         {0, 500}, {CS, 100}, {CS | RD, 250}, {RD, 300}, {CS | RD, 200},
         {CS, 100});
    /* The documented differences. */
    CASE("rose and fell again between pulses", 0, N3(2, 0, 2), N3(2, 0, 1),
         {0, 500}, {CS, 100}, {CS | RD, 250}, {RD, 200}, {0, 200}, {RD, 200},
         {CS | RD, 200}, {CS, 100});
    CASE("stuck low when counting starts", WR, N3(1, 0, 0), N3(1, 1, 0),
         {WR, 500}, {CS | WR, 250}, {CS, 200});
    CASE("late in an overlong pulse", 0, N3(1, 1, 0), N3(1, 0, 0),
         {0, 500}, {CS, 4000}, {CS | WR, 250}, {CS, 300});
    printf("# VERDICT count_cases=%s\n", ok ? "pass" : "FAIL");
}

/* ---- the recorder as the laptop sees it -------------------------------- */

#define MAX_REPEATS 1000
#define BURSTS 20
#define BURST_BLOCKS 7 /* blocks of 100 pulses, played back to back */

/* Read by one DMA channel to restart another: ends with a null. */
static const uint32_t *repeat_list[MAX_REPEATS + 1];
static int dma_repeat;

static bool gen_busy(void)
{
    return dma_channel_is_busy((uint)dma_gen) ||
           dma_channel_is_busy((uint)dma_repeat);
}

/* Plays the words `times` over, without the processor's help. */
static void gen_repeat(unsigned times)
{
    hard_assert(times && times <= MAX_REPEATS);
    for (unsigned i = 0; i < times; i++)
        repeat_list[i] = words;
    repeat_list[times] = NULL;

    dma_channel_config d = dma_channel_get_default_config((uint)dma_gen);
    channel_config_set_dreq(&d, pio_get_dreq(gen_pio, gen_sm, true));
    channel_config_set_chain_to(&d, (uint)dma_repeat);
    dma_channel_configure((uint)dma_gen, &d, &gen_pio->txf[gen_sm], NULL,
                          n_words, false);

    dma_channel_config r = dma_channel_get_default_config((uint)dma_repeat);
    channel_config_set_read_increment(&r, true);
    channel_config_set_write_increment(&r, false);
    dma_channel_configure((uint)dma_repeat, &r,
                          &dma_hw->ch[dma_gen].al3_read_addr_trig, repeat_list,
                          1, true);
}

/*
 * A block of 100 pulses, one and two strobes by turns. Seven of them back to
 * back are 700 pulses within 2 ms: denser than the boot capture's busiest 2 ms
 * (531 pulses).
 */
static void build_burst(void)
{
    n_words = n_expected = n_pulses = 0;
    gen_cycles = 0;
    data = 0;
    for (unsigned i = 0; i < 100; i++) {
        seg_cycles(0, cyc(250) + (i % 5 ? cyc(2200) : 0) + jitter());
        seg_jittered(CS, 40);
        expect(0, 0);
        seg(CS | WR, 250);
        if (i % 2) {
            after_strobe(CS, 80);
            expect((i % 4 == 1 ? ENTRY_READ : 0) | ENTRY_SAME_PULSE, 0);
            seg(CS | (i % 4 == 1 ? RD : WR), 250);
        }
        after_strobe(CS, 80);
        n_pulses++;
    }
    data = 0;
    seg(0, 250);
}

/*
 * A 100 us block in which other devices' strobes, with five accesses among
 * them, make 3 million changes of the control lines a second.
 */
static void build_heavy(void)
{
    uint32_t changes = 0;

    n_words = n_expected = n_pulses = 0;
    gen_cycles = 0;
    data = 0;
    for (unsigned group = 0; group < 5; group++) {
        /* An access: 4 changes. */
        seg(CS, 100);
        expect(group & 1 ? ENTRY_READ : 0, 0);
        seg(CS | (group & 1 ? RD : WR), 250);
        after_strobe(CS, 80);
        n_pulses++;
        changes += 4;
        /* 28 of other devices' strobes: 56 changes. */
        for (unsigned i = 0; i < 28; i++) {
            seg(0, 300);
            seg(i & 1 ? RD : WR, 250);
            changes += 2;
        }
        seg(0, 300);
    }
    /* Pad the block out to exactly 100 us. */
    hard_assert(changes == 300 && gen_cycles < cyc(100000) - 3);
    seg_cycles(0, cyc(100000) - gen_cycles);
}

static void send_expected(const char *what, unsigned repeats)
{
    printf("# bench %s pattern_entries=%u pattern_pulses=%u repeats=%u "
           "pattern_us=%lu\n",
           what, n_expected, n_pulses, repeats,
           (unsigned long)(gen_cycles / (clock_get_hz(clk_sys) / 1000000u)));
    for (unsigned i = 0; i < n_expected; i++)
        printf("# expect %u %u %lu\n", expected[i].flags, expected[i].d,
               (unsigned long)expected[i].cycle);
}

static void run_session(void)
{
    unsigned bursts_left = 0;
    absolute_time_t next_burst = get_absolute_time();
    bool announced = true;

    printf("# bench session\n");
    for (;;) {
        const char *command = session_poll(&session);

        if (bursts_left && !gen_busy() && time_reached(next_burst)) {
            gen_repeat(BURST_BLOCKS);
            bursts_left--;
            next_burst = make_timeout_time_ms(100);
        } else if (!announced && !bursts_left && !gen_busy()) {
            printf("# bench generated\n");
            announced = true;
        }
        if (!command)
            continue;
        if (strcmp(command, "exit") == 0)
            break;
        if (gen_busy() || bursts_left) {
            printf("# bench busy\n");
        } else if (strcmp(command, "gen flood") == 0) {
            /* Far more entries than the recorder's ring holds. */
            build_pattern();
            send_expected("flood", 150);
            gen_repeat(150);
            announced = false;
        } else if (strcmp(command, "gen burst") == 0) {
            build_burst();
            send_expected("burst", BURSTS * BURST_BLOCKS);
            printf("# bench burst_blocks=%d\n", BURST_BLOCKS);
            bursts_left = BURSTS;
            announced = false;
        } else if (strcmp(command, "gen heavy") == 0) {
            build_heavy();
            send_expected("heavy", MAX_REPEATS);
            gen_repeat(MAX_REPEATS);
            announced = false;
        } else {
            printf("# refused: unknown command\n");
        }
    }
}

int main(void)
{
    pins_make_safe();
    stdio_init_all();
    gen_init();
    dma_repeat = dma_claim_unused_channel(true);
    stdio_set_translate_crlf(&stdio_usb, false);

    capture_init(&capture, pio0, CAPTURE_BASE);
    counters_init(&counters, pio2, CAPTURE_BASE);
    session_init(&session, &capture, &counters, entry_slots, SESSION_CAPACITY);

    for (;;) {
        int c = getchar_timeout_us(100000);
        void (*run)(void) = c == 'r'   ? run_trials
                            : c == 'f' ? run_forced
                            : c == 't' ? run_long
                            : c == 'a' ? run_alive
                            : c == 'c' ? run_count_cases
                            : c == 'S' ? run_session
                                       : NULL;
        if (!run && c != 'p')
            continue;
        if (!report_start())
            printf("# REFUSED\n");
        else if (run)
            run();
        report_start();
        printf("# END\n");
    }
}
