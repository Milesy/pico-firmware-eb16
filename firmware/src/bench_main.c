/*
 * TEST BUILD ONLY. Checks the pin report and measures the sampling loop.
 *
 * It generates /FXCS, /IOWR and /IORD on the spare pins GPIO 22, 26 and 27
 * and points the sampler at them. Nothing must be connected to those pins.
 * GPIO 2..21 are set up exactly as in the recorder and are never driven, so
 * J4 may stay wired with the sampler off.
 *
 * Send over USB serial: 'r' to run at real speed; 's' to run with every time
 * and threshold 20 times longer, which shows whether the generator and
 * recognition work when speed is no issue; 'p' for the pin report.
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
#include "pins.h"
#include "sampler.h"

#define GEN_BASE 22

_Static_assert(REC_PIN_FXCS == 22 && REC_PIN_IOWR == 26 && REC_PIN_IORD == 27,
               "the bench build must use the spare pins");
_Static_assert(REC_PIN_FXCS > PINS_LAST && REC_PIN_IOWR > PINS_LAST,
               "the generator must never use a J4 pin");

#define GEN_PINS_MASK ((1u << 22) | (1u << 26) | (1u << 27))

#define REPS 2000
#define WORDS_PER_REP 32
#define RING_CAPACITY 4096u

static uint32_t words[REPS * WORDS_PER_REP + 4];
static unsigned n_words;

static ring_slot_t slots[RING_CAPACITY];
static ring_t ring;
static rec_t rec;
static rec_cfg_t cfg;
static volatile bool running, stop, done;

#define SLOW_FACTOR 20u

static uint32_t scale = 1;

static uint32_t ns_to_cycles(uint32_t ns)
{
    return (uint32_t)(((uint64_t)ns * scale * clock_get_hz(clk_sys) + 500000000u) /
                      1000000000u);
}

/* Appends a segment with the given lines low. */
#define CS 1u
#define WR 2u
#define RD 4u

static void seg_cycles(unsigned low, uint32_t cycles)
{
    uint32_t levels = 0x3f;

    if (low & CS)
        levels &= ~(1u << (REC_PIN_FXCS - GEN_BASE));
    if (low & WR)
        levels &= ~(1u << (REC_PIN_IOWR - GEN_BASE));
    if (low & RD)
        levels &= ~(1u << (REC_PIN_IORD - GEN_BASE));
    words[n_words++] = levels | ((cycles < 3 ? 0 : cycles - 3) << 6);
}

static void seg(unsigned low, uint32_t ns)
{
    seg_cycles(low, ns_to_cycles(ns));
}

/* Per repetition: 4 pulses, 4 writes, 2 reads and 6 entries, in this order. */
static const uint8_t expected_flags[6] = {
    0, ENTRY_READ | ENTRY_SAME_PULSE, 0, 0, ENTRY_SAME_PULSE, ENTRY_READ};

static void build_pattern(void)
{
    n_words = 0;
    seg(0, 5000);
    for (unsigned i = 0; i < REPS; i++) {
        /* A varying quiet time moves the edges against the sampling loop. */
        seg_cycles(0, ns_to_cycles(2000) + (i * 7u) % 41u);

        /* Write then read, 80 ns apart; the write falls with /FXCS. */
        seg(CS | WR, 250);
        seg(CS, 80);
        seg(CS | RD, 250);
        seg(CS, 80);
        /* 0.25 us high, ending with a write 80 ns before /FXCS. */
        seg(0, 170);
        seg(WR, 80);
        seg(CS | WR, 170);
        seg(CS, 170);
        seg(0, 600);
        /* Two writes, 80 ns apart. */
        seg(CS, 40);
        seg(CS | WR, 250);
        seg(CS, 80);
        seg(CS | WR, 250);
        seg(CS, 80);
        /* Another device's read. */
        seg(0, 400);
        seg(RD, 250);
        seg(0, 400);
        /* A single read. */
        seg(CS, 80);
        seg(CS | RD, 250);
        seg(CS, 90);
        seg(0, 100);
    }
    seg(0, 5000);
}

static void gen_init(PIO pio, uint sm, uint offset)
{
    pio_sm_config c = bench_gen_program_get_default_config(offset);

    sm_config_set_out_pins(&c, GEN_BASE, 6);
    sm_config_set_out_shift(&c, true, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);

    /* Idle high before the outputs are enabled. */
    pio_sm_set_pins_with_mask(pio, sm, GEN_PINS_MASK, GEN_PINS_MASK);
    pio_sm_set_pindirs_with_mask(pio, sm, GEN_PINS_MASK, GEN_PINS_MASK);
    pio_gpio_init(pio, 22);
    pio_gpio_init(pio, 26);
    pio_gpio_init(pio, 27);
    pio_sm_init(pio, sm, offset, &c);
    pio_sm_set_enabled(pio, sm, true);
}

static void core1_main(void)
{
    sampler_run(&rec, &cfg, &ring, &running, &stop);
    done = true;
    for (;;)
        __wfe();
}

static void run(PIO pio, uint sm, int dma, uint32_t factor)
{
    if (!pins_report())
        return;

    scale = factor;
    cfg = (rec_cfg_t){ns_to_cycles(REC_LEAD_NS), ns_to_cycles(REC_MIN_NS),
                      ns_to_cycles(REC_LONG_NS), ns_to_cycles(REC_ALIVE_NS)};
    build_pattern();
    printf("# scale=%lu\n", (unsigned long)scale);

    ring_init(&ring, slots, RING_CAPACITY);
    memset(&sampler_profile, 0, sizeof sampler_profile);
    running = stop = done = false;
    multicore_reset_core1();
    multicore_launch_core1(core1_main);
    while (!running)
        tight_loop_contents();
    sleep_ms(5);

    dma_channel_config d = dma_channel_get_default_config((uint)dma);
    channel_config_set_dreq(&d, pio_get_dreq(pio, sm, true));
    dma_channel_configure((uint)dma, &d, &pio->txf[sm], words, n_words, true);

    uint32_t got = 0, wrong = 0, filler = 0;
    absolute_time_t quiet = make_timeout_time_ms(50);
    entry_t e;

    /* Core 0 keeps USB busy the whole time. */
    while (dma_channel_is_busy((uint)dma) || !time_reached(quiet)) {
        if (dma_channel_is_busy((uint)dma))
            quiet = make_timeout_time_ms(50);
        while (ring_pop(&ring, &e)) {
            if (e.flags != expected_flags[got % 6])
                wrong++;
            got++;
        }
        printf("# busy %08lu ....................................\n",
               (unsigned long)filler++);
    }
    stop = true;
    while (!done)
        tight_loop_contents();
    while (ring_pop(&ring, &e)) {
        if (e.flags != expected_flags[got % 6])
            wrong++;
        got++;
    }

    const rec_counts_t *n = &rec.n;
    printf("\n# RESULT clk_hz=%lu words=%u filler_lines=%lu\n",
           (unsigned long)clock_get_hz(clk_sys), n_words, (unsigned long)filler);
    printf("# sent     pulses=%u writes=%u reads=%u entries=%u\n", 4 * REPS,
           4 * REPS, 2 * REPS, 6 * REPS);
    printf("# recorded pulses=%lu writes=%lu reads=%lu entries=%lu popped=%lu "
           "dropped=%lu wrong_order_or_flags=%lu\n",
           (unsigned long)n->pulses, (unsigned long)n->writes,
           (unsigned long)n->reads, (unsigned long)n->entries,
           (unsigned long)got, (unsigned long)ring.dropped,
           (unsigned long)wrong);
    printf("# rejected nostrobe=%lu long=%lu overlap=%lu brief=%lu full=%lu\n",
           (unsigned long)n->rej_nostrobe, (unsigned long)n->rej_long,
           (unsigned long)n->rej_overlap, (unsigned long)n->rej_brief,
           (unsigned long)n->rej_full);
    static const char *const names[PROF_KINDS] = {
        "idle",       "cs-fall",    "strobe-fall", "strobe-rise",
        "cs-rise-0",  "cs-rise-1",  "cs-rise-2",   "high-change"};
    for (int k = 0; k < PROF_KINDS; k++)
        printf("# gap %-11s max_cycles=%lu max_ns=%lu times=%lu\n", names[k],
               (unsigned long)sampler_profile.max[k],
               (unsigned long)(((uint64_t)sampler_profile.max[k] * 1000000000u) /
                               clock_get_hz(clk_sys)),
               (unsigned long)sampler_profile.seen[k]);
    pins_report();
    printf("# END\n");
}

int main(void)
{
    pins_make_safe();
    stdio_init_all();

    PIO pio = pio1;
    uint sm = (uint)pio_claim_unused_sm(pio, true);
    gen_init(pio, sm, pio_add_program(pio, &bench_gen_program));
    int dma = dma_claim_unused_channel(true);

    for (;;) {
        int c = getchar_timeout_us(100000);
        if (c == 'r')
            run(pio, sm, dma, 1);
        else if (c == 's')
            run(pio, sm, dma, SLOW_FACTOR);
        else if (c == 'p') {
            pins_report();
            printf("# END\n");
        }
    }
}
