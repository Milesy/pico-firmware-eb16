/*
 * TEST BUILD ONLY. Checks capture and the pulse decoder against signals it
 * generates itself, decoding after each trial's capture has finished.
 *
 * It drives GPIO 0, 1, 26, 27 and 28. Nothing must be connected to them.
 * Capture starts at GPIO 26, so that GPIO 26-28 are /FXCS, /IOWR and /IORD
 * and, with the numbering wrapping at 31, GPIO 0 and 1 are D2 and D3. GPIO
 * 2..21 are set up exactly as in the recorder and are never driven, so J4 may
 * stay wired with the sampler off.
 *
 * Over USB serial: 'r' runs the pattern trials, 'o' the sampler-off checks,
 * 'p' prints the pin and clock reports.
 */
#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/structs/m33.h"
#include "hardware/sync.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include "bench_gen.pio.h"
#include "capture.h"
#include "pins.h"
#include "pulse.h"
#include "sysclock.h"

#define CAPTURE_BASE 26
#define GEN_PINS_MASK ((1u << 0) | (1u << 1) | (1u << 26) | (1u << 27) | (1u << 28))
_Static_assert((GEN_PINS_MASK & (((1u << PINS_COUNT) - 1u) << PINS_FIRST)) == 0,
               "the generator must never use a J4 pin");

#define TRIALS 2300
#define REPS 55
#define MAX_WORDS (REPS * 80 + 64)
#define MAX_EXPECTED (REPS * 12 + 8)

static capture_t capture;
static PIO gen_pio;
static uint gen_sm;
static int dma_gen;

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
        seg(CS, 40);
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
    bool pins = pins_report();
    bool clock = sysclock_report();

    return pins && clock;
}

typedef struct {
    uint64_t pulses, expected, got, mismatched;
    uint64_t readings, decode_cycles;
    uint32_t bad_trials, wrong_entry_count, wrong_counts, stalls, unpaired;
    uint32_t most_readings;
    int32_t worst_spread;
    pulse_counts_t rejected;
} totals_t;

static pulse_entry_t got[MAX_EXPECTED + PULSE_MAX_ENTRIES];
static uint32_t got_pulse[MAX_EXPECTED + PULSE_MAX_ENTRIES];
static uint32_t got_count;

/* Decodes everything captured; runs from RAM so that it can be timed. */
static uint32_t __no_inline_not_in_flash_func(decode_all)(pulse_state_t *s,
                                                          uint32_t available)
{
    uint32_t at = 0;

    got_count = 0;
    while (at < available && got_count < MAX_EXPECTED) {
        uint32_t n, pulse = s->n.pulses;
        uint32_t used = pulse_decode(s, capture_readings, CAPTURE_SLOTS - 1, at,
                                     available - at, &got[got_count], &n);
        if (!used)
            break;
        for (uint32_t i = 0; i < n; i++)
            got_pulse[got_count + i] = pulse;
        got_count += n;
        at += used;
    }
    return at;
}

/* How many strobes the decoder should count in one pattern. */
static void expected_strobes(uint32_t *writes, uint32_t *reads)
{
    *writes = n_long; /* the overlong pulse's write is counted, not recorded */
    *reads = 0;
    for (unsigned i = 0; i < n_expected; i++)
        (expected[i].flags & ENTRY_READ ? (*reads)++ : (*writes)++);
}

static void check_trial(totals_t *t)
{
    pulse_state_t s = {0};
    uint32_t available = capture_readings_next(&capture);
    uint32_t n_times = capture_times_next(&capture);

    uint32_t irq = save_and_disable_interrupts();
    uint32_t from = m33_hw->dwt_cyccnt;
    uint32_t used = decode_all(&s, available);
    t->decode_cycles += m33_hw->dwt_cyccnt - from;
    restore_interrupts(irq);

    bool bad = false;
    t->readings += used;
    t->pulses += s.n.pulses;
    t->expected += n_expected;
    t->got += got_count;
    t->rejected.rej_overlap += s.n.rej_overlap;
    t->rejected.rej_brief += s.n.rej_brief;
    t->rejected.rej_long += s.n.rej_long;
    t->rejected.rej_nostrobe += s.n.rej_nostrobe;
    if (available > t->most_readings)
        t->most_readings = available;
    if (capture_stalled(&capture)) {
        t->stalls++;
        bad = true;
    }
    if (used != available || s.n.pulses != n_times || s.n.pulses != n_pulses) {
        t->unpaired++;
        bad = true;
    }
    if (got_count != n_expected) {
        t->wrong_entry_count++;
        bad = true;
    }
    uint32_t writes, reads;
    expected_strobes(&writes, &reads);
    /* Two pulses in each repetition have no strobe of their own. */
    if (s.n.writes != writes || s.n.reads != reads || s.n.rej_long != n_long ||
        s.n.rej_nostrobe != 2 * REPS || s.n.rej_overlap || s.n.rej_brief ||
        s.n.entries != n_expected) {
        t->wrong_counts++;
        bad = true;
    }

    int32_t low = 0, high = 0;
    bool have_first = false;
    uint32_t first_time = 0, first_cycle = 0;
    for (uint32_t i = 0; i < got_count && i < n_expected; i++) {
        const expected_t *e = &expected[i];
        /* D2 and D3 are generated; the other data bits and A1 read low. */
        if (got[i].flags != e->flags || ((got[i].data >> 2) & 3u) != e->d ||
            (got[i].data & ~0xcu) != 0) {
            t->mismatched++;
            bad = true;
            continue;
        }
        uint32_t time = capture_times[got_pulse[i] & (CAPTURE_SLOTS - 1)] +
                        pulse_offset(got[i].index);
        if (!have_first) {
            have_first = true;
            first_time = time;
            first_cycle = e->cycle;
        }
        int32_t error = (int32_t)((time - first_time) - (e->cycle - first_cycle));
        if (error < low)
            low = error;
        if (error > high)
            high = error;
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
        capture_start(&capture);
        busy_wait_us(1 + random_u32() % 20u);
        play(words, n_words);
        check_trial(&t);
        capture_stop(&capture);
    }

    uint32_t hz = clock_get_hz(clk_sys);
    uint32_t per_x10 = (uint32_t)(t.decode_cycles * 10u / t.readings);
    uint32_t spread_ns = (uint32_t)((uint64_t)t.worst_spread * 1000000000u / hz);
    printf("\n# RESULT trials=%d bad_trials=%lu pulses=%llu\n", TRIALS,
           (unsigned long)t.bad_trials, t.pulses);
    printf("# entries expected=%llu got=%llu mismatched=%llu "
           "trials_with_wrong_entry_count=%lu trials_with_wrong_counts=%lu\n",
           t.expected, t.got, t.mismatched,
           (unsigned long)t.wrong_entry_count, (unsigned long)t.wrong_counts);
    printf("# rejected overlap=%lu brief=%lu long=%lu nostrobe=%lu\n",
           (unsigned long)t.rejected.rej_overlap,
           (unsigned long)t.rejected.rej_brief,
           (unsigned long)t.rejected.rej_long,
           (unsigned long)t.rejected.rej_nostrobe);
    printf("# loss stalled_trials=%lu unpaired_trials=%lu most_readings=%lu\n",
           (unsigned long)t.stalls, (unsigned long)t.unpaired,
           (unsigned long)t.most_readings);
    printf("# timing, every entry against its required time: worst_spread_ns=%lu "
           "(limit 200)\n",
           (unsigned long)spread_ns);
    printf("# decode (information only, after capture) readings=%llu "
           "cycles_per_reading=%lu.%lu\n",
           t.readings, (unsigned long)(per_x10 / 10),
           (unsigned long)(per_x10 % 10));
    bool exact = t.bad_trials == 0 && t.mismatched == 0 &&
                 t.expected == t.got && t.pulses >= 1000000;
    printf("# VERDICT exact=%s timing=%s\n", exact ? "pass" : "FAIL",
           spread_ns <= 200 ? "pass" : "FAIL");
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
    capture_start(&capture);
    sleep_ms(3000);
    uint32_t n = capture_readings_next(&capture);
    uint32_t m = capture_times_next(&capture);
    printf("\n# held low 3 s: readings=%lu pulse_times=%lu stalled=%d\n",
           (unsigned long)n, (unsigned long)m, capture_stalled(&capture));
    bool silent = n == 0 && m == 0;

    play(release, 1);
    n = capture_readings_next(&capture);
    printf("\n# after the lines rise: readings=%lu\n", (unsigned long)n);
    silent = silent && n == 0;

    build_pattern();
    play(words, n_words);
    totals_t t = {0};
    check_trial(&t);
    capture_stop(&capture);
    printf("\n# then one pattern: entries expected=%llu got=%llu bad=%lu\n",
           t.expected, t.got, (unsigned long)t.bad_trials);

    /* Power-off: /FXCS falls and stays low. */
    capture_start(&capture);
    play(release, 1);
    play(hold_low, 1);
    sleep_ms(1000);
    n = capture_readings_next(&capture);
    m = capture_times_next(&capture);
    capture_stop(&capture);
    printf("\n# falls and stays low 1 s: readings=%lu (cap %u) pulse_times=%lu\n",
           (unsigned long)n, PULSE_MAX_LOW, (unsigned long)m);
    bool capped = n == PULSE_MAX_LOW && m == 1;
    play(release, 1);
    printf("\n# VERDICT sampler_off=%s\n",
           silent && t.bad_trials == 0 && capped ? "pass" : "FAIL");
    report_start();
    printf("# END\n");
}

int main(void)
{
    pins_make_safe();
    stdio_init_all();
    gen_init();

    capture_init(&capture, pio0, CAPTURE_BASE);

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
