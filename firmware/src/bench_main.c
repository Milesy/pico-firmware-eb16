/*
 * TEST BUILD ONLY. A prototype of the hardware capture, checked against
 * signals it generates itself.
 *
 * It drives GPIO 0, 1, 26, 27 and 28. Nothing must be connected to them.
 * Capture starts at GPIO 26, so that GPIO 26-28 are /FXCS, /IOWR and /IORD
 * and, with the numbering wrapping at 31, GPIO 0 and 1 are D2 and D3. GPIO
 * 2..21 are set up exactly as in the recorder and are never driven, so J4 may
 * stay wired with the sampler off.
 *
 * Send over USB serial: 'r' to run the capture trials, 'o' to force both kinds
 * of overflow, 'd' to list the first intervals of one
 * trial, 'l' to switch core 1's bus load off or on, 'p' for the pin and clock
 * reports, 'x' to check that a run is refused at 150 MHz, 'n' for a diagnostic
 * run without the group of changes 50 ns apart (it does not count as a pass).
 */
#include <stdio.h>

#include "hardware/clocks.h"
#include "pico/multicore.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include "bench_gen.pio.h"
#include "capture.h"
#include "pins.h"
#include "sysclock.h"

#define GEN_BASE 26
#define CAPTURE_BASE 26
#define GEN_PINS_MASK ((1u << 0) | (1u << 1) | (1u << 26) | (1u << 27) | (1u << 28))
#define J4_MASK (((1u << PINS_COUNT) - 1u) << PINS_FIRST)

_Static_assert((GEN_PINS_MASK & J4_MASK) == 0,
               "the generator must never use a J4 pin");

/* Bits of a generated level. CS, WR and RD are pulled low when set. */
#define CS 1u
#define WR 2u
#define RD 4u
#define GEN_D_SHIFT 6 /* D2 and D3 */

#define TRIALS 400
#define REPS 250
#define MAX_WORDS (REPS * 48)
#define MIN_DATA_SETTLE 8 /* cycles data must be stable before a change */
#define TIMING_LIMIT_NS 75u

/* Runs may only start with safe pins and the right clock. */
static bool may_run(void)
{
    bool pins = pins_report();
    bool clock = sysclock_report();

    if (!pins || !clock)
        printf("# REFUSED\n");
    return pins && clock;
}

static uint32_t words[MAX_WORDS];
static unsigned n_words;
static capture_t capture;
static PIO gen_pio;
static uint gen_sm;
static int gen_dma;

/* ---- the pattern ------------------------------------------------------- */

static uint32_t rng = 12345;
static unsigned data; /* the current D3, D2 */
static bool with_close_group = true;

static uint32_t random_u32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static uint32_t ns_to_cycles(uint32_t ns)
{
    return (uint32_t)(((uint64_t)ns * clock_get_hz(clk_sys) + 500000000u) /
                      1000000000u);
}

static void seg_cycles(unsigned low, uint32_t cycles)
{
    uint32_t levels = (7u & ~low) | (data << GEN_D_SHIFT);

    hard_assert(cycles >= 3 && n_words < MAX_WORDS);
    words[n_words++] = levels | ((cycles - 3) << 8);
}

static void seg(unsigned low, uint32_t ns)
{
    seg_cycles(low, ns_to_cycles(ns));
}

static void new_data(void)
{
    data = (data + 1 + random_u32() % 3) & 3; /* always different */
}

/*
 * The segment after a strobe ends, with new data. Half the time the data
 * changes at the very same moment as the strobe, so that only the read before
 * the change still has the old value; otherwise it changes 20 ns later.
 */
static void after_strobe(unsigned low, uint32_t ns)
{
    if (random_u32() & 1) {
        new_data();
        seg(low, ns);
    } else {
        seg(low, 20);
        new_data();
        seg_cycles(low, ns_to_cycles(ns) - ns_to_cycles(20));
    }
}

static void build_pattern(void)
{
    n_words = 0;
    data = 0;
    seg(0, 2000);
    for (unsigned i = 0; i < REPS; i++) {
        /* Random quiet times move the edges against the capture loop. */
        seg_cycles(0, ns_to_cycles(1000) + random_u32() % 41u);

        /* Write then read, 80 ns apart; the write falls with /FXCS. */
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        seg(CS | RD, 250);
        after_strobe(CS, 80);
        /* 0.25 us high, ending with a write 80 ns before /FXCS. */
        seg_cycles(0, ns_to_cycles(170) + random_u32() % 8u);
        seg(WR, 80);
        seg(CS | WR, 170);
        after_strobe(CS, 170);
        seg_cycles(0, ns_to_cycles(600) + random_u32() % 8u);
        /* Two writes, 80 ns apart. */
        seg(CS, 40);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        seg_cycles(0, ns_to_cycles(200) + random_u32() % 8u);
        /* A write 250 ns before /FXCS. */
        seg(WR, 250);
        seg(CS | WR, 100);
        after_strobe(CS, 170);
        seg(0, 400);
        /* Another device's read. */
        seg(RD, 250);
        after_strobe(0, 400);
        if (!with_close_group)
            continue;
        /* Changes 50 ns apart. */
        seg_cycles(0, ns_to_cycles(200) + random_u32() % 8u);
        seg(CS, 50);
        seg(CS | WR, 50);
        seg(CS, 50);
        seg(CS | RD, 50);
        seg(CS, 50);
        seg(0, 200);
    }
    data = 0;
    seg(0, 2000);
}

/* ---- running ----------------------------------------------------------- */

static void gen_init(void)
{
    gen_pio = pio1;
    gen_sm = (uint)pio_claim_unused_sm(gen_pio, true);
    gen_dma = dma_claim_unused_channel(true);
    uint offset = pio_add_program(gen_pio, &bench_gen_program);
    pio_sm_config c = bench_gen_program_get_default_config(offset);

    sm_config_set_out_pins(&c, GEN_BASE, 8);
    sm_config_set_out_shift(&c, true, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);

    /* Control lines idle high, data low, before the outputs are enabled. */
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

static uint32_t filler;

/* Plays the pattern, keeping USB busy from core 0 all the while. */
static void play(void)
{
    dma_channel_config d = dma_channel_get_default_config((uint)gen_dma);
    channel_config_set_dreq(&d, pio_get_dreq(gen_pio, gen_sm, true));
    dma_channel_configure((uint)gen_dma, &d, &gen_pio->txf[gen_sm], words,
                          n_words, true);
    do {
        printf("# busy %08lu ....................................\n",
               (unsigned long)filler++);
    } while (dma_channel_is_busy((uint)gen_dma));
    busy_wait_us(50);
}

/*
 * Core 1 stands in for the decoder's load on the bus: it reads RAM, the DMA
 * channel's position and the timer all the time.
 */
static volatile uint32_t load_ram[4096];
static volatile uint32_t load_sink;
static volatile bool load_on = true;

static void __no_inline_not_in_flash_func(load_main)(void)
{
    uint32_t sum = 0;

    for (uint32_t i = 0;; i++) {
        if (!load_on)
            continue;
        sum += load_ram[i & 4095u] + capture.ring.words[i & capture.ring.mask];
        sum += capture_written(&capture) + capture_now();
        load_sink = sum;
    }
}

typedef struct {
    uint32_t trials, bad_trials, expected, captured;
    uint32_t wrong_ctrl, wrong_data, wrong_other_data, queue_overflows, ring_losses;
    uint32_t worst_spread;     /* cycles, any two changes of one trial */
    int32_t worst_step;        /* cycles, between neighbouring changes */
    uint32_t step_hist[33];    /* neighbouring errors, -16..16 */
    uint32_t most_waiting;
} totals_t;

/* Compares what was captured with what the pattern should have produced. */
static void check_trial(totals_t *t)
{
    uint32_t prev_levels = words[0] & 0xffu;
    uint32_t cycles = 0, data_since = 0;
    uint32_t word, time, first_time = 0, first_cycles = 0;
    int32_t low = 0, high = 0, last_error = 0;
    bool have_first = false, in_step = true;

    /* The first word reports the levels when capture started. */
    t->expected++;
    if (!capture_take(&capture, &word, &time) || (word & 7u) != 7u) {
        t->wrong_ctrl++;
        in_step = false;
    } else {
        t->captured++;
    }

    for (unsigned i = 0; i < n_words; i++) {
        uint32_t levels = words[i] & 0xffu;

        if ((levels ^ prev_levels) >> GEN_D_SHIFT)
            data_since = cycles;
        if ((levels ^ prev_levels) & 7u) {
            t->expected++;
            /* A data change at this same instant belongs to the new read. */
            hard_assert(data_since == cycles ||
                        cycles - data_since >= MIN_DATA_SETTLE);
            if (in_step && !capture_take(&capture, &word, &time))
                in_step = false;
            if (in_step && (word & 7u) != (levels & 7u)) {
                t->wrong_ctrl++;
                in_step = false; /* the rest would not line up */
            }
            if (in_step) {
                t->captured++;
                /* Bits 6 and 7: D2 and D3 as read before the change. */
                if (((word >> 6) & 3u) != (prev_levels >> GEN_D_SHIFT))
                    t->wrong_data++;
                /* D4..D15 are J4 pins, low with the sampler off. */
                if ((word >> 8) & 0xfffu)
                    t->wrong_other_data++;
                if (!have_first) {
                    have_first = true;
                    first_time = time;
                    first_cycles = cycles;
                }
                int32_t error = (int32_t)((time - first_time) -
                                          (cycles - first_cycles));
                if (error < low)
                    low = error;
                if (error > high)
                    high = error;
                int32_t step = error - last_error;
                last_error = error;
                int32_t size = step < 0 ? -step : step;
                if (size > t->worst_step)
                    t->worst_step = size;
                int32_t bin = step < -16 ? -16 : step > 16 ? 16 : step;
                t->step_hist[bin + 16]++;
            }
        }
        cycles += (words[i] >> 8) + 3;
        prev_levels = levels;
    }
    /* Anything left over is a change that was never generated. */
    while (capture_take(&capture, &word, &time))
        t->wrong_ctrl++;
    if ((uint32_t)(high - low) > t->worst_spread)
        t->worst_spread = (uint32_t)(high - low);
}

static void run_trials(void)
{
    if (!may_run()) {
        printf("# END\n");
        return;
    }

    totals_t t = {0};

    for (unsigned trial = 0; trial < TRIALS; trial++) {
        build_pattern();
        capture_start(&capture, true);
        busy_wait_us(1 + random_u32() % 20u);
        play();

        uint32_t before = t.wrong_ctrl + t.wrong_data + t.wrong_other_data;
        uint32_t had = t.captured, wanted = t.expected;
        check_trial(&t);
        capture_ring_check(&capture.ring);
        t.ring_losses += capture.ring.lost;
        t.queue_overflows += capture_queue_overflowed(&capture);
        if (capture.ring.most_waiting > t.most_waiting)
            t.most_waiting = capture.ring.most_waiting;
        t.trials++;
        if (t.wrong_ctrl + t.wrong_data + t.wrong_other_data != before ||
            t.captured - had != t.expected - wanted)
            t.bad_trials++;
        capture_stop(&capture);
    }

    uint32_t hz = clock_get_hz(clk_sys);
    printf("\n# RESULT clk_hz=%lu trials=%lu bad_trials=%lu\n",
           (unsigned long)hz, (unsigned long)t.trials,
           (unsigned long)t.bad_trials);
    printf("# changes expected=%lu captured_in_order=%lu wrong_ctrl=%lu "
           "wrong_d2d3=%lu nonzero_d4_d15=%lu\n",
           (unsigned long)t.expected, (unsigned long)t.captured,
           (unsigned long)t.wrong_ctrl, (unsigned long)t.wrong_data,
           (unsigned long)t.wrong_other_data);
    printf("# loss queue_overflows=%lu ring_losses=%lu most_waiting=%lu\n",
           (unsigned long)t.queue_overflows, (unsigned long)t.ring_losses,
           (unsigned long)t.most_waiting);
    uint32_t limit = (uint32_t)((uint64_t)TIMING_LIMIT_NS * hz / 1000000000u);
    printf("# timing worst_spread_cycles=%lu worst_spread_ns=%lu "
           "worst_neighbour_cycles=%ld limit_cycles=%lu\n",
           (unsigned long)t.worst_spread,
           (unsigned long)((uint64_t)t.worst_spread * 1000000000u / hz),
           (long)t.worst_step, (unsigned long)limit);
    printf("# neighbour error histogram (cycles:count)");
    for (int i = 0; i <= 32; i++)
        if (t.step_hist[i])
            printf(" %d:%lu", i - 16, (unsigned long)t.step_hist[i]);
    printf("\n");
    bool exact = t.bad_trials == 0 && t.captured == t.expected &&
                 t.wrong_ctrl == 0 && t.wrong_data == 0 &&
                 t.wrong_other_data == 0 && t.queue_overflows == 0 &&
                 t.ring_losses == 0;
    printf("# VERDICT capture=%s timing=%s\n", exact ? "pass" : "FAIL",
           t.worst_spread <= limit ? "pass" : "FAIL");
    pins_report();
    sysclock_report();
    printf("# END\n");
}

/* Lists generated and measured intervals between the first changes. */
static void run_dump(void)
{
    uint32_t word, time, last_time = 0;

    if (!may_run()) {
        printf("# END\n");
        return;
    }
    build_pattern();
    capture_start(&capture, true);
    busy_wait_us(10);
    play();
    printf("\n# load=%d: change, levels after, generated interval, measured, "
           "difference (cycles)\n",
           load_on);
    capture_take(&capture, &word, &time);

    uint32_t prev = words[0] & 7u, cycles = 0, last_cycles = 0;
    unsigned seen = 0;
    for (unsigned i = 0; i < n_words && seen < 60; i++) {
        uint32_t low = words[i] & 7u;
        if (low != prev && capture_take(&capture, &word, &time)) {
            if (seen)
                printf("# %2u %c%c%c %5lu %5lu %4ld\n", seen,
                       low & CS ? '-' : 'C', low & WR ? '-' : 'W',
                       low & RD ? '-' : 'R',
                       (unsigned long)(cycles - last_cycles),
                       (unsigned long)(time - last_time),
                       (long)((time - last_time) - (cycles - last_cycles)));
            last_cycles = cycles;
            last_time = time;
            seen++;
        }
        prev = low;
        cycles += (words[i] >> 8) + 3;
    }
    capture_stop(&capture);
    printf("# END\n");
}

/* A run asked for at the wrong clock speed must be refused. */
static void run_refusal(void)
{
    set_sys_clock_khz(150000, true);
    printf("# clock lowered to 150 MHz; asking for a run\n");
    bool allowed = may_run();
    sysclock_set();
    printf("# at 150 MHz the run was %s; clock restored\n",
           allowed ? "ALLOWED (FAIL)" : "refused");
    sysclock_report();
    printf("# END\n");
}

static void run_overflows(void)
{
    uint32_t word, time;

    if (!may_run()) {
        printf("# END\n");
        return;
    }
    build_pattern();

    /* Nothing empties PIO's queue. */
    capture_start(&capture, false);
    bool before = capture_queue_overflowed(&capture);
    play();
    bool after = capture_queue_overflowed(&capture);
    capture_stop(&capture);
    printf("\n# queue overflow: flag before=%d after=%d (want 0 then 1)\n",
           before, after);

    /* DMA runs, but nothing reads the ring: once under, once over its size. */
    for (int plays = 1; plays <= 2; plays++) {
        capture_start(&capture, true);
        for (int i = 0; i < plays; i++)
            play();
        uint32_t taken = 0;
        while (capture_take(&capture, &word, &time))
            taken++;
        capture_ring_check(&capture.ring);
        printf("\n# ring unread through %d pattern(s): lost=%d taken=%lu "
               "queue_overflow=%d (want lost=%d)\n",
               plays, capture.ring.lost, (unsigned long)taken,
               capture_queue_overflowed(&capture), plays > 1);
        capture_stop(&capture);
    }

    /* The flags must clear for the next run. */
    capture_start(&capture, true);
    play();
    uint32_t taken = 0;
    while (capture_take(&capture, &word, &time))
        taken++;
    capture_ring_check(&capture.ring);
    printf("\n# next normal run: lost=%d queue_overflow=%d taken=%lu (want 0 0)\n",
           capture.ring.lost, capture_queue_overflowed(&capture),
           (unsigned long)taken);
    capture_stop(&capture);
    pins_report();
    printf("# END\n");
}

int main(void)
{
    pins_make_safe();
    sysclock_set();
    stdio_init_all();

    gen_init();
    capture_init(&capture, pio0, CAPTURE_BASE);
    multicore_launch_core1(load_main);

    for (;;) {
        int c = getchar_timeout_us(100000);
        if (c == 'r')
            run_trials();
        else if (c == 'n') {
            with_close_group = false;
            printf("# DIAGNOSTIC: without the changes 50 ns apart\n");
            run_trials();
            with_close_group = true;
        } else if (c == 'x')
            run_refusal();
        else if (c == 'd')
            run_dump();
        else if (c == 'l') {
            load_on = !load_on;
            printf("# load=%d\n# END\n", load_on);
        } else if (c == 'o')
            run_overflows();
        else if (c == 'p') {
            pins_report();
            sysclock_report();
            printf("# END\n");
        }
    }
}
