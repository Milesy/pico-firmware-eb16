/*
 * SPIKE TEST BUILD. Capture only while /FXCS is low: see NOTES.md.
 *
 * Drives GPIO 0, 1, 26, 27 and 28, which must have nothing connected. GPIO
 * 2..21 are set up by the recorder's own pin code and are never driven.
 *
 * Over USB serial: 'r' runs the pattern trials, 'o' the sampler-off test.
 */
#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/m33.h"
#include "hardware/structs/timer.h"
#include "hardware/sync.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include "bench_gen.pio.h"
#include "frame.h"
#include "gated.pio.h"
#include "pins.h"

#define CAPTURE_BASE 26
#define GEN_PINS_MASK ((1u << 0) | (1u << 1) | (1u << 26) | (1u << 27) | (1u << 28))
_Static_assert((GEN_PINS_MASK & (((1u << PINS_COUNT) - 1u) << PINS_FIRST)) == 0,
               "the generator must never use a J4 pin");

#define RATED_HZ 150000000u
#define TRIALS 2300
#define REPS 55
#define MAX_WORDS (REPS * 80 + 64)
#define MAX_EXPECTED (REPS * 12 + 8)

#define SAMPLE_LOG2 13
#define SAMPLES (1u << SAMPLE_LOG2)
#define STAMP_LOG2 10
#define STAMPS (1u << STAMP_LOG2)

static volatile uint32_t samples[SAMPLES] __attribute__((aligned(SAMPLES * 4)));
static volatile uint32_t stamps[STAMPS] __attribute__((aligned(STAMPS * 4)));
static volatile uint32_t stamp_dummy;

static PIO cap_pio, gen_pio;
static uint sm_sample, sm_stamp, gen_sm, off_sample, off_stamp;
static int dma_sample, dma_drain, dma_time, dma_gen;

/* ---- capture ----------------------------------------------------------- */

static void capture_stop(void)
{
    pio_set_sm_mask_enabled(cap_pio, (1u << sm_sample) | (1u << sm_stamp), false);
    busy_wait_us(2);
    int ch[3] = {dma_sample, dma_drain, dma_time};
    for (int i = 0; i < 3; i++)
        hw_clear_bits(&dma_hw->ch[ch[i]].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    for (int i = 0; i < 3; i++)
        dma_channel_abort((uint)ch[i]);
}

static void capture_start(void)
{
    capture_stop();

    pio_sm_config c = gated_program_get_default_config(off_sample);
    sm_config_set_in_pins(&c, CAPTURE_BASE);
    sm_config_set_in_shift(&c, true, true, 32);
    sm_config_set_out_shift(&c, true, false, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(cap_pio, sm_sample, off_sample, &c);

    pio_sm_config t = gated_stamp_program_get_default_config(off_stamp);
    sm_config_set_fifo_join(&t, PIO_FIFO_JOIN_RX);
    pio_sm_init(cap_pio, sm_stamp, off_stamp, &t);
    pio_interrupt_clear(cap_pio, 0);
    cap_pio->fdebug = ((1u << sm_sample) | (1u << sm_stamp))
                      << PIO_FDEBUG_RXSTALL_LSB;

    dma_channel_config s = dma_channel_get_default_config((uint)dma_sample);
    channel_config_set_read_increment(&s, false);
    channel_config_set_write_increment(&s, true);
    channel_config_set_ring(&s, true, SAMPLE_LOG2 + 2);
    channel_config_set_dreq(&s, pio_get_dreq(cap_pio, sm_sample, false));
    channel_config_set_high_priority(&s, true);
    dma_channel_configure((uint)dma_sample, &s, samples,
                          &cap_pio->rxf[sm_sample],
                          dma_encode_endless_transfer_count(), true);

    /* Take the stamp word, then copy the timer, then wait for the next. */
    dma_channel_config w = dma_channel_get_default_config((uint)dma_drain);
    channel_config_set_read_increment(&w, false);
    channel_config_set_write_increment(&w, false);
    channel_config_set_dreq(&w, pio_get_dreq(cap_pio, sm_stamp, false));
    channel_config_set_chain_to(&w, (uint)dma_time);
    channel_config_set_high_priority(&w, true);
    dma_channel_config m = dma_channel_get_default_config((uint)dma_time);
    channel_config_set_read_increment(&m, false);
    channel_config_set_write_increment(&m, true);
    channel_config_set_ring(&m, true, STAMP_LOG2 + 2);
    channel_config_set_chain_to(&m, (uint)dma_drain);
    channel_config_set_high_priority(&m, true);
    dma_channel_configure((uint)dma_time, &m, stamps, &timer1_hw->timerawl, 1,
                          false);
    dma_channel_configure((uint)dma_drain, &w, &stamp_dummy,
                          &cap_pio->rxf[sm_stamp], 1, true);

    /* The stamp machine first, so that it cannot miss the first signal. */
    pio_sm_set_enabled(cap_pio, sm_stamp, true);
    pio_sm_set_enabled(cap_pio, sm_sample, true);
}

static uint32_t samples_written(void)
{
    return (uint32_t)((dma_hw->ch[dma_sample].write_addr - (uintptr_t)samples) / 4u);
}

static uint32_t stamps_written(void)
{
    return (uint32_t)((dma_hw->ch[dma_time].write_addr - (uintptr_t)stamps) / 4u);
}

static bool capture_stalled(void)
{
    return cap_pio->fdebug & (((1u << sm_sample) | (1u << sm_stamp))
                              << PIO_FDEBUG_RXSTALL_LSB);
}

/* ---- the pattern and what it should give ------------------------------- */

#define CS 1u
#define WR 2u
#define RD 4u

typedef struct {
    uint32_t cycle; /* when the strobe fell */
    uint16_t d;     /* D3, D2 */
    uint8_t flags;
    uint8_t long_lead; /* leads /FXCS by more than 100 ns */
} expected_t;

static uint32_t words[MAX_WORDS];
static expected_t expected[MAX_EXPECTED];
static unsigned n_words, n_expected, n_pulses, n_long;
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

/* To be called just before the segment in which the strobe falls. */
static void expect(unsigned flags, bool long_lead)
{
    hard_assert(n_expected < MAX_EXPECTED);
    expected[n_expected++] = (expected_t){gen_cycles, (uint16_t)data,
                                          (uint8_t)flags, long_lead};
}

static void new_data(void) { data = (data + 1 + random_u32() % 3) & 3; }

/* After a strobe ends: new data at that very instant, or 20 ns later. */
static void after_strobe(unsigned low, uint32_t ns)
{
    if (random_u32() & 1) {
        new_data();
        seg(low, ns);
    } else {
        seg(low, 20);
        new_data();
        seg_cycles(low, cyc(ns) - cyc(20));
    }
}

static void quiet(uint32_t ns)
{
    seg_cycles(0, cyc(ns) + random_u32() % 12u);
}

static void build_pattern(void)
{
    n_words = n_expected = n_pulses = n_long = 0;
    gen_cycles = 0;
    data = 0;
    seg(0, 2000);

    for (unsigned i = 0; i < REPS; i++) {
        quiet(800);

        /* Write then read, 80 ns apart; the write falls with /FXCS. */
        expect(0, false);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        expect(E_READ | E_SAME, false);
        seg(CS | RD, 250);
        after_strobe(CS, 80);
        n_pulses++;

        /* /FXCS high 0.25 us, ending with a write 80 ns before it falls. */
        seg(0, 170);
        expect(0, false);
        seg(WR, 80);
        seg(CS | WR, 170);
        after_strobe(CS, 170);
        n_pulses++;
        quiet(500);

        /* Two writes, 80 ns apart. */
        seg(CS, 40);
        expect(0, false);
        seg(CS | WR, 250);
        after_strobe(CS, 80);
        expect(E_SAME, false);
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
        expect(E_READ, true);
        seg(RD, 250);
        seg(CS | RD, 150);
        after_strobe(CS, 120);
        n_pulses++;
        quiet(500);

        /* A write 1 us before /FXCS. */
        expect(0, true);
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
        expect(E_READ, false);
        seg(CS | RD, 250);
        seg(RD, 300);
        seg(CS | RD, 200);
        after_strobe(CS, 100);
        n_pulses += 2;
        quiet(500);
    }

    /* One pulse far too long, with a complete strobe inside it. */
    seg(CS, 100);
    seg(CS | WR, 250);
    seg(CS, 5000);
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

/* Plays words, keeping USB busy meanwhile. */
static void play(const uint32_t *w, unsigned n)
{
    dma_channel_config d = dma_channel_get_default_config((uint)dma_gen);
    channel_config_set_dreq(&d, pio_get_dreq(gen_pio, gen_sm, true));
    dma_channel_configure((uint)dma_gen, &d, &gen_pio->txf[gen_sm], w, n, true);
    do {
        printf("# busy %08lu ....................................\n",
               (unsigned long)filler++);
    } while (dma_channel_is_busy((uint)dma_gen));
    busy_wait_us(100);
}

static bool report_start(void)
{
    uint32_t hz = clock_get_hz(clk_sys);
    uint32_t khz = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_SYS);
    bool pins = pins_report();
    bool clock = hz == RATED_HZ && khz > 149000 && khz < 151000;

    printf("# clock configured_hz=%lu measured_khz=%lu check1=%s\n",
           (unsigned long)hz, (unsigned long)khz, clock ? "pass" : "FAIL");
    return pins && clock;
}

typedef struct {
    uint64_t pulses, expected, got, mismatched, count_wrong, long_wrong;
    uint64_t samples, decode_cycles;
    uint32_t stalls, unpaired, overlaps, briefs, longs, most_samples;
    int32_t worst_spread, worst_long_lead;
    uint32_t bad_trials;
} totals_t;

static frame_entry_t got[MAX_EXPECTED + FRAME_MAX_LOW];
static uint32_t got_count;

/* Decodes everything captured; runs from RAM so that it can be timed. */
static uint32_t __no_inline_not_in_flash_func(decode_all)(frame_state_t *s,
                                                          uint32_t available)
{
    uint32_t at = 0;
    got_count = 0;
    while (at < available && got_count < MAX_EXPECTED) {
        uint32_t n;
        uint32_t used = frame_decode(s, samples, SAMPLES - 1, at,
                                     available - at, &got[got_count], &n);
        if (!used)
            break;
        got_count += n;
        at += used;
    }
    return at;
}

static void check_trial(totals_t *t)
{
    frame_state_t s = {0};
    uint32_t available = samples_written();
    uint32_t n_stamps = stamps_written();

    uint32_t irq = save_and_disable_interrupts();
    uint32_t from = m33_hw->dwt_cyccnt;
    uint32_t used = decode_all(&s, available);
    t->decode_cycles += m33_hw->dwt_cyccnt - from;
    restore_interrupts(irq);

    bool bad = false;
    t->samples += used;
    t->pulses += s.pulses;
    t->expected += n_expected;
    t->got += got_count;
    t->overlaps += s.overlaps;
    t->briefs += s.briefs;
    t->longs += s.longs;
    if (available > t->most_samples)
        t->most_samples = available;
    if (capture_stalled()) {
        t->stalls++;
        bad = true;
    }
    if (used != available || s.pulses != n_stamps || s.pulses != n_pulses) {
        t->unpaired++;
        bad = true;
    }
    if (s.longs != n_long) {
        t->long_wrong++;
        bad = true;
    }
    if (got_count != n_expected) {
        t->count_wrong++;
        bad = true;
    }

    int32_t low = 0, high = 0, first_error = 0;
    bool have_first = false;
    uint32_t first_time = 0, first_cycle = 0;
    for (uint32_t i = 0; i < got_count && i < n_expected; i++) {
        const expected_t *e = &expected[i];
        if (got[i].flags != e->flags || ((got[i].data >> 2) & 3u) != e->d ||
            (got[i].data & ~0xcu) != 0) {
            t->mismatched++;
            bad = true;
            continue;
        }
        uint32_t time = stamps[got[i].pulse & (STAMPS - 1)] +
                        frame_offset(got[i].index);
        if (!have_first && !e->long_lead) {
            have_first = true;
            first_time = time;
            first_cycle = e->cycle;
        }
        if (!have_first)
            continue;
        int32_t error = (int32_t)((time - first_time) - (e->cycle - first_cycle)) -
                        first_error;
        if (e->long_lead) {
            if (error > t->worst_long_lead)
                t->worst_long_lead = error;
        } else {
            if (error < low)
                low = error;
            if (error > high)
                high = error;
        }
    }
    if (high - low > t->worst_spread)
        t->worst_spread = high - low;
    t->bad_trials += bad;
}

static void run_trials(void)
{
    if (!report_start()) {
        printf("# REFUSED\n# END\n");
        return;
    }
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;

    totals_t t = {0};
    for (unsigned trial = 0; trial < TRIALS; trial++) {
        build_pattern();
        capture_start();
        busy_wait_us(1 + random_u32() % 20u);
        play(words, n_words);
        check_trial(&t);
        capture_stop();
    }

    uint32_t hz = clock_get_hz(clk_sys);
    uint32_t per_sample_x10 = (uint32_t)(t.decode_cycles * 10u / t.samples);
    uint32_t spread_ns = (uint32_t)((uint64_t)t.worst_spread * 1000000000u / hz);
    printf("\n# RESULT trials=%d bad_trials=%lu pulses=%llu\n", TRIALS,
           (unsigned long)t.bad_trials, t.pulses);
    printf("# entries expected=%llu got=%llu mismatched=%llu "
           "trials_with_wrong_count=%llu\n",
           t.expected, t.got, t.mismatched, t.count_wrong);
    printf("# rejected overlaps=%lu briefs=%lu longs=%lu (want %d longs) "
           "trials_with_wrong_longs=%llu\n",
           (unsigned long)t.overlaps, (unsigned long)t.briefs,
           (unsigned long)t.longs, TRIALS, t.long_wrong);
    printf("# loss stalled_trials=%lu unpaired_trials=%lu most_readings=%lu\n",
           (unsigned long)t.stalls, (unsigned long)t.unpaired,
           (unsigned long)t.most_samples);
    printf("# timing worst_spread_ns=%lu (limit 200); strobes leading by more "
           "than 100 ns stamped up to %lu ns late\n",
           (unsigned long)spread_ns,
           (unsigned long)((uint64_t)t.worst_long_lead * 1000000000u / hz));
    printf("# decode readings=%llu cycles_per_reading=%lu.%lu (limit 30)\n",
           t.samples, (unsigned long)(per_sample_x10 / 10),
           (unsigned long)(per_sample_x10 % 10));
    bool exact = t.mismatched == 0 && t.count_wrong == 0 && t.pulses >= 1000000;
    printf("# check3and4=%s check5=%s check6=%s check7=%s check8=%s\n",
           exact ? "pass" : "FAIL", spread_ns <= 200 ? "pass" : "FAIL",
           t.stalls == 0 && t.unpaired == 0 ? "pass" : "FAIL",
           t.long_wrong == 0 && exact ? "pass" : "FAIL",
           per_sample_x10 <= 300 ? "pass" : "FAIL");
    report_start();
    printf("# END\n");
}

/* /FXCS and the strobes low before capture starts, as with the sampler off. */
static void run_off(void)
{
    static uint32_t hold_low[1], release[1];

    if (!report_start()) {
        printf("# REFUSED\n# END\n");
        return;
    }
    data = 0;
    hold_low[0] = 0u | ((cyc(1000) - 3) << 8); /* every line low, and stays */
    release[0] = 7u | ((cyc(1000) - 3) << 8);
    play(hold_low, 1);
    capture_start();
    sleep_ms(3000);
    uint32_t n = samples_written(), m = stamps_written();
    printf("\n# held low 3 s: readings=%lu pulse_times=%lu stalled=%d\n",
           (unsigned long)n, (unsigned long)m, capture_stalled());
    bool silent = n == 0 && m == 0;

    play(release, 1);
    n = samples_written();
    printf("\n# after the lines rise: readings=%lu\n", (unsigned long)n);
    silent = silent && n == 0;

    build_pattern();
    play(words, n_words);
    totals_t t = {0};
    check_trial(&t);
    capture_stop();
    printf("\n# then one pattern: entries expected=%llu got=%llu bad=%lu\n",
           t.expected, t.got, (unsigned long)t.bad_trials);

    /* Power-off: /FXCS falls and stays low. */
    capture_start();
    play(release, 1);
    play(hold_low, 1);
    sleep_ms(1000);
    n = samples_written();
    m = stamps_written();
    capture_stop();
    printf("\n# falls and stays low 1 s: readings=%lu (cap %u) pulse_times=%lu\n",
           (unsigned long)n, FRAME_MAX_LOW, (unsigned long)m);
    bool capped = n == FRAME_MAX_LOW && m == 1;
    play(release, 1);
    printf("\n# check2=%s\n", silent && t.bad_trials == 0 && capped ? "pass" : "FAIL");
    report_start();
    printf("# END\n");
}

int main(void)
{
    pins_make_safe();
    stdio_init_all();
    gen_init();

    cap_pio = pio0;
    sm_sample = (uint)pio_claim_unused_sm(cap_pio, true);
    sm_stamp = (uint)pio_claim_unused_sm(cap_pio, true);
    off_sample = pio_add_program(cap_pio, &gated_program);
    off_stamp = pio_add_program(cap_pio, &gated_stamp_program);
    dma_sample = dma_claim_unused_channel(true);
    dma_drain = dma_claim_unused_channel(true);
    dma_time = dma_claim_unused_channel(true);
    timer1_hw->source = TIMER_SOURCE_CLK_SYS_BITS;
    busctrl_hw->priority =
        BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    for (;;) {
        int c = getchar_timeout_us(100000);
        if (c == 'r')
            run_trials();
        else if (c == 'o')
            run_off();
        else if (c == 'p') {
            report_start();
            printf("# END\n");
        }
    }
}
