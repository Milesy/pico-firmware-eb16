/*
 * Pulse decoder tests on synthetic waveforms. Times are in nanoseconds.
 *
 * A model of the capture reads each waveform as the hardware does: only while
 * /FXCS is low, every 40 ns (47 ns before the 33rd reading), cut off after 64
 * readings, starting only once /FXCS has been high. Each waveform is run at
 * every alignment of the first reading after /FXCS falls, 0 to 39 ns.
 */
#include <string.h>

#include "../firmware/src/pulse.h"
#include "test.h"
#include "real_readings.h"

#define PERIOD 40
#define ALL_PHASES for (int ph = 0; ph < PERIOD; ph++)

/* Waveform lines, in the layout of a reading. */
#define CS PULSE_FXCS
#define WR PULSE_IOWR
#define RD PULSE_IORD
#define ALL_HIGH (CS | WR | RD)

/* ---- waveform ---------------------------------------------------------- */

#define MAX_EDGES 4096

typedef struct {
    uint64_t t;
    uint32_t mask, value;
    int order;
} edge_t;

static edge_t edges[MAX_EDGES];
static int n_edges;
static uint32_t initial;

static void wave(uint32_t start_level)
{
    n_edges = 0;
    initial = start_level;
}

static void set(uint64_t t, uint32_t mask, uint32_t value)
{
    if (n_edges == MAX_EDGES)
        abort();
    edges[n_edges] = (edge_t){t, mask, value, n_edges};
    n_edges++;
}

static void low(uint64_t t, uint32_t m) { set(t, m, 0); }
static void high(uint64_t t, uint32_t m) { set(t, m, m); }

static void low_for(uint64_t t, uint32_t m, uint64_t width)
{
    low(t, m);
    high(t + width, m);
}

static void bus(uint64_t t, int a1, uint16_t d)
{
    set(t, (1u << PULSE_A1_SHIFT) | (0xffffu << PULSE_D0_SHIFT),
        ((uint32_t)a1 << PULSE_A1_SHIFT) | ((uint32_t)d << PULSE_D0_SHIFT));
}

static int edge_cmp(const void *a, const void *b)
{
    const edge_t *x = a, *y = b;
    if (x->t != y->t)
        return x->t < y->t ? -1 : 1;
    return x->order - y->order;
}

/* ---- capture model ----------------------------------------------------- */

#define MAX_READINGS 65536
#define MAX_PULSES 1024

static uint32_t readings[MAX_READINGS];
static uint32_t n_readings;
static uint64_t falls[MAX_PULSES]; /* the time of each captured pulse */
static int n_falls;

static void capture(int phase, uint64_t end)
{
    qsort(edges, (size_t)n_edges, sizeof edges[0], edge_cmp);
    uint32_t level = initial;
    int next = 0;
    int armed = 0, in_pulse = 0, count = 0;
    uint64_t due = 0;

    n_readings = 0;
    n_falls = 0;
    for (uint64_t t = 0; t < end; t++) {
        while (next < n_edges && edges[next].t <= t) {
            level = (level & ~edges[next].mask) | edges[next].value;
            next++;
        }
        if (!in_pulse) {
            if (level & CS) {
                armed = 1;
            } else if (armed) {
                if (n_falls == MAX_PULSES)
                    abort();
                falls[n_falls++] = t;
                in_pulse = 1;
                count = 0;
                due = t + (uint64_t)phase;
            }
        }
        if (in_pulse && t == due) {
            if (n_readings == MAX_READINGS)
                abort();
            readings[n_readings++] = level;
            if (level & CS) {
                in_pulse = 0; /* armed already: /FXCS is high */
            } else {
                due += count == 31 ? PERIOD + 7 : PERIOD;
                if (++count == (int)PULSE_MAX_LOW) {
                    in_pulse = 0;
                    armed = 0; /* nothing more until /FXCS has been high */
                }
            }
        }
    }
}

/* ---- decoding ---------------------------------------------------------- */

#define MAX_GOT 1024

typedef struct {
    uint64_t t; /* ns: the pulse's time plus the reading's offset */
    uint16_t data;
    uint8_t flags;
} got_t;

static pulse_state_t st;
static got_t got[MAX_GOT];
static int n_got;

/* Decodes all the readings, from a fresh state. */
static void decode(void)
{
    pulse_entry_t out[PULSE_MAX_ENTRIES];
    uint32_t at = 0;
    int pulse = 0;

    st = (pulse_state_t){0};
    n_got = 0;
    while (at < n_readings) {
        uint32_t n;
        uint32_t used = pulse_decode(&st, readings, MAX_READINGS - 1, at,
                                     n_readings - at, out, &n);
        if (!used)
            break;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t cycles = pulse_offset(out[i].index);
            got[n_got++] = (got_t){falls[pulse] + cycles * 20u / 3u,
                                   out[i].data, out[i].flags};
        }
        at += used;
        pulse++;
    }
    /* Capture and decoder agree on where each pulse ends. */
    CHECK_EQ(at, n_readings);
    CHECK_EQ(pulse, n_falls);
}

static void run(int phase, uint64_t end)
{
    capture(phase, end);
    decode();
}

#define W 0
#define R ENTRY_READ
#define A1 ENTRY_A1
#define SAME ENTRY_SAME_PULSE

static void expect(int i, unsigned flags, unsigned d)
{
    CHECK(i < n_got);
    if (i < n_got) {
        CHECK_EQ(got[i].flags, flags);
        CHECK_EQ(got[i].data, d);
    }
}

#define EXPECT_COUNTS(p, w_, r_, e, ns, lg, ov, br)   \
    do {                                              \
        CHECK_EQ(st.n.pulses, p);                     \
        CHECK_EQ(st.n.writes, w_);                    \
        CHECK_EQ(st.n.reads, r_);                     \
        CHECK_EQ(st.n.entries, e);                    \
        CHECK_EQ(st.n.rej_nostrobe, ns);              \
        CHECK_EQ(st.n.rej_long, lg);                  \
        CHECK_EQ(st.n.rej_overlap, ov);               \
        CHECK_EQ(st.n.rej_brief, br);                 \
        CHECK_EQ(n_got, e);                           \
    } while (0)

/*
 * A normal one-strobe pulse at T: 420 ns, the strobe 250 ns long starting
 * `delay` after /FXCS (negative: before it).
 */
static void pulse1(uint64_t T, uint32_t strobe, int delay, int a1, uint16_t d)
{
    bus(T - 200, a1, d);
    low(T, CS);
    low_for((uint64_t)((long long)T + delay), strobe, 250);
    high(T + 420, CS);
}

/* ---- Only EB16 accesses are recorded ----------------------------------- */

static void test_single(void)
{
    ALL_PHASES {
        test_name = "single write";
        wave(ALL_HIGH);
        pulse1(1000, WR, 20, 1, 0x0238);
        run(ph, 3000);
        EXPECT_COUNTS(1, 1, 0, 1, 0, 0, 0, 0);
        expect(0, W | A1, 0x0238);

        test_name = "single read";
        wave(ALL_HIGH);
        pulse1(1000, RD, 20, 0, 0xbeef);
        run(ph, 3000);
        EXPECT_COUNTS(1, 0, 1, 1, 0, 0, 0, 0);
        expect(0, R, 0xbeef);
    }
}

/* Two strobes in one pulse, `gap` ns apart, with the bus changing between. */
static void two_strobes(uint32_t first, uint32_t second, uint64_t gap)
{
    ALL_PHASES {
        wave(ALL_HIGH);
        bus(800, 0, 0x1234);
        low(1000, CS);
        low_for(1000, first, 250);
        bus(1251, 1, 0xa5c3);
        low_for(1250 + gap, second, 250);
        bus(1250 + gap + 251, 0, 0xffff);
        high(1250 + gap + 330, CS);
        run(ph, 4000);
        int writes = (first == WR) + (second == WR);
        EXPECT_COUNTS(1, writes, 2 - writes, 2, 0, 0, 0, 0);
        expect(0, first == RD ? R : W, 0x1234);
        expect(1, (second == RD ? R : W) | A1 | SAME, 0xa5c3);
        if (n_got == 2) { /* Timestamps: two strobes in one pulse */
            long long d = (long long)(got[1].t - got[0].t);
            long long want = (long long)(250 + gap);
            CHECK(d > want - 200 && d < want + 200);
        }
    }
}

static void test_two_strobes(void)
{
    test_name = "write then read, 80 ns gap";
    two_strobes(WR, RD, 80);
    test_name = "two writes, 80 ns gap";
    two_strobes(WR, WR, 80);
    test_name = "write then read, 250 ns gap";
    two_strobes(WR, RD, 250);
    test_name = "read then write, 80 ns gap";
    two_strobes(RD, WR, 80);
}

static void test_other_devices(void)
{
    ALL_PHASES {
        test_name = "another device's strobes while /FXCS is high";
        wave(ALL_HIGH);
        for (int i = 0; i < 20; i++)
            low_for(1000 + 600 * (uint64_t)i, i % 3 ? RD : WR, 250);
        run(ph, 20000);
        EXPECT_COUNTS(0, 0, 0, 0, 0, 0, 0, 0);
        CHECK_EQ(n_readings, 0);
    }
}

/* ---- Strobes falling with or before /FXCS ------------------------------ */

static void test_membership(void)
{
    static const int leads[] = {0, 20, 40, 80, 100, 250, 1000, 20000};

    for (int s = 0; s < 2; s++) {
        uint32_t strobe = s ? RD : WR;
        for (int k = 0; k < 8; k++) {
            ALL_PHASES {
                test_name = "strobe falls with or before /FXCS";
                wave(ALL_HIGH);
                bus(500, 1, 0x5a5a);
                low(30000 - (uint64_t)leads[k], strobe);
                low(30000, CS);
                high(30200, strobe);
                high(30420, CS);
                run(ph, 33000);
                EXPECT_COUNTS(1, !s, s, 1, 0, 0, 0, 0);
                expect(0, (s ? R : W) | A1, 0x5a5a);
                /* Timed from the fall of /FXCS, however early it fell. */
                CHECK(n_got == 1 && got[0].t == 30000);
            }
        }
        ALL_PHASES {
            test_name = "strobe ends before /FXCS falls";
            wave(ALL_HIGH);
            low_for(900, strobe, 90);
            low(1000, CS);
            high(1420, CS);
            run(ph, 3000);
            EXPECT_COUNTS(1, 0, 0, 0, 1, 0, 0, 0);
        }
        ALL_PHASES {
            test_name = "carried over from the previous pulse";
            wave(ALL_HIGH);
            bus(500, 0, 0x0101);
            low(1000, CS);
            low(1100, strobe);
            high(1420, CS);
            bus(1600, 0, 0x0202);
            low(1900, CS);
            high(2100, strobe);
            high(2300, CS);
            run(ph, 4000);
            EXPECT_COUNTS(2, !s, s, 1, 1, 0, 0, 0);
            expect(0, s ? R : W, 0x0101);
        }
        ALL_PHASES {
            test_name = "rose and fell again between pulses: still carried";
            wave(ALL_HIGH);
            low(1000, CS);
            low(1100, strobe);
            high(1420, CS);
            high(1600, strobe);
            low(1800, strobe);
            low(1900, CS);
            high(2100, strobe);
            high(2300, CS);
            run(ph, 4000);
            EXPECT_COUNTS(2, !s, s, 1, 1, 0, 0, 0);
        }
        ALL_PHASES {
            test_name = "a carried strobe rises, then a new one is recorded";
            wave(ALL_HIGH);
            bus(500, 0, 7);
            low(1000, CS);
            low(1100, strobe);
            high(1420, CS);
            low(1900, CS);
            high(2000, strobe);
            low_for(2200, strobe, 250);
            high(2600, CS);
            run(ph, 4000);
            EXPECT_COUNTS(2, 2 * !s, 2 * s, 2, 0, 0, 0, 0);
            expect(1, s ? R : W, 7);
        }
        ALL_PHASES {
            test_name = "low at a pulse's end, high for a later pulse, then new";
            wave(ALL_HIGH);
            low(1000, CS);
            low(1100, strobe);
            high(1420, CS);
            high(1500, strobe);
            pulse1(3000, strobe == WR ? RD : WR, 20, 0, 1);
            pulse1(5000, strobe, -80, 0, 2);
            run(ph, 7000);
            EXPECT_COUNTS(3, s ? 1 : 2, s ? 2 : 1, 3, 0, 0, 0, 0);
        }
        ALL_PHASES {
            test_name = "stuck low from the start: can be recorded";
            wave(ALL_HIGH & ~strobe);
            low(1000, CS);
            high(1200, strobe);
            high(1420, CS);
            run(ph, 3000);
            EXPECT_COUNTS(1, !s, s, 1, 0, 0, 0, 0);
        }
    }
    ALL_PHASES {
        test_name = "both strobes low when /FXCS falls";
        wave(ALL_HIGH);
        low(950, WR);
        low(960, RD);
        low(1000, CS);
        high(1200, WR | RD);
        high(1420, CS);
        run(ph, 3000);
        EXPECT_COUNTS(1, 1, 1, 0, 0, 0, 1, 0);
    }
    ALL_PHASES {
        test_name = "carried strobe overlapping a new one";
        wave(ALL_HIGH);
        low(1000, CS);
        low(1100, RD);
        high(1420, CS);
        low(1900, CS);
        low(2000, WR);
        high(2200, WR | RD);
        high(2300, CS);
        run(ph, 4000);
        EXPECT_COUNTS(2, 1, 1, 1, 0, 0, 1, 0);
    }
}

/* ---- Entry contents ---------------------------------------------------- */

static void test_contents(void)
{
    ALL_PHASES {
        test_name = "address then data in two pulses";
        wave(ALL_HIGH);
        pulse1(1000, WR, 0, 1, 0x0238);
        low_for(1550, RD, 250); /* someone else, between the pulses */
        pulse1(2100, WR, 40, 0, 0x03a5);
        run(ph, 4000);
        EXPECT_COUNTS(2, 2, 0, 2, 0, 0, 0, 0);
        expect(0, W | A1, 0x0238);
        expect(1, W, 0x03a5);
    }
    ALL_PHASES {
        test_name = "timestamps of pulses 0.9 us apart";
        wave(ALL_HIGH);
        pulse1(1000, WR, 0, 1, 1);
        pulse1(1900, WR, 0, 0, 2);
        run(ph, 4000);
        CHECK_EQ(n_got, 2);
        long long d = (long long)(got[1].t - got[0].t);
        CHECK(d > 900 - 200 && d < 900 + 200);
    }
    ALL_PHASES {
        test_name = "data is the last seen with the strobe low";
        wave(ALL_HIGH);
        bus(900, 0, 0x1111);
        low(1000, CS);
        low(1000, WR);
        bus(1100, 1, 0x2222);
        high(1250, WR);
        bus(1250, 0, 0x3333); /* at the very instant the strobe ends */
        high(1420, CS);
        run(ph, 3000);
        expect(0, W | A1, 0x2222);
    }
    ALL_PHASES {
        test_name = "strobe still low when /FXCS rises";
        wave(ALL_HIGH);
        bus(900, 1, 0x00ff);
        low(1000, CS);
        low(1050, WR);
        high(1350, CS);
        bus(1350, 0, 0);
        high(1450, WR);
        run(ph, 3000);
        EXPECT_COUNTS(1, 1, 0, 1, 0, 0, 0, 0);
        expect(0, W | A1, 0x00ff);
    }
    ALL_PHASES {
        test_name = "every data bit and A1";
        for (int bit = 0; bit < 16; bit++) {
            wave(ALL_HIGH);
            pulse1(1000, WR, 20, bit & 1, (uint16_t)(1u << bit));
            run(ph, 2000);
            expect(0, bit & 1 ? W | A1 : W, 1u << bit);
        }
    }
}

static void test_back_to_back(void)
{
    ALL_PHASES {
        test_name = "0.25 us high after a two-strobe pulse, then an 80 ns lead";
        wave(ALL_HIGH);
        for (int i = 0; i < 20; i++) {
            uint64_t T = 1000 + 3000 * (uint64_t)i;
            bus(T - 200, 0, (uint16_t)(3 * i));
            low(T, CS);
            low_for(T, WR, 250);
            bus(T + 251, 0, (uint16_t)(3 * i + 1));
            low_for(T + 330, RD, 250);
            high(T + 830, CS);
            bus(T + 831, 1, (uint16_t)(3 * i + 2));
            low_for(T + 1000, WR, 250); /* 80 ns before /FXCS */
            low(T + 1080, CS);
            high(T + 1500, CS);
        }
        run(ph, 62000);
        EXPECT_COUNTS(40, 40, 20, 60, 0, 0, 0, 0);
        for (int i = 0; i < 20; i++) {
            expect(3 * i, W, 3 * (unsigned)i);
            expect(3 * i + 1, R | SAME, 3 * (unsigned)i + 1);
            expect(3 * i + 2, W | A1, 3 * (unsigned)i + 2);
        }
    }
}

/* ---- Non-access activity is rejected and counted ----------------------- */

static void test_sampler_off(void)
{
    ALL_PHASES {
        test_name = "sampler off: all lines low";
        wave(0);
        run(ph, 300000);
        EXPECT_COUNTS(0, 0, 0, 0, 0, 0, 0, 0);
        CHECK_EQ(n_readings, 0);
    }
}

static void test_glitch(void)
{
    for (int width = 1; width <= 700; width += 13) {
        ALL_PHASES {
            test_name = "/FXCS pulse without a strobe";
            wave(ALL_HIGH);
            low_for(1000, CS, (uint64_t)width);
            run(ph, 3000);
            EXPECT_COUNTS(1, 0, 0, 0, 1, 0, 0, 0);
        }
    }
}

static void test_brief(void)
{
    /* Under 40 ns is never accepted; over 80 ns always is. */
    for (int width = 1; width <= 130; width++) {
        for (int at = 100; at < 100 + PERIOD; at += 3) {
            ALL_PHASES {
                test_name = "minimum width";
                wave(ALL_HIGH);
                low(1000, CS);
                low_for(1000 + (uint64_t)at, WR, (uint64_t)width);
                high(1420, CS);
                run(ph, 3000);
                if (width < PERIOD) {
                    CHECK_EQ(n_got, 0);
                    CHECK_EQ(st.n.rej_brief, st.n.writes);
                    CHECK_EQ(st.n.rej_nostrobe, st.n.writes == 0);
                }
                if (width > 2 * PERIOD) {
                    CHECK_EQ(n_got, 1);
                    CHECK_EQ(st.n.rej_brief, 0);
                }
            }
        }
    }
    ALL_PHASES {
        test_name = "brief strobe beside a real one";
        wave(ALL_HIGH);
        bus(900, 0, 9);
        low(1000, CS);
        low_for(1010, WR, 250);
        low_for(1400, RD, PERIOD - 1);
        high(1700, CS);
        run(ph, 3000);
        CHECK_EQ(n_got, 1);
        CHECK_EQ(st.n.rej_brief, st.n.reads);
        expect(0, W, 9);
    }
}

static void test_overlap(void)
{
    ALL_PHASES {
        test_name = "clean write, then an overlap";
        wave(ALL_HIGH);
        bus(900, 0, 0x0aaa);
        low(1000, CS);
        low_for(1010, WR, 250);
        low(1400, WR);
        low(1500, RD);
        high(1600, WR);
        high(1700, RD);
        high(1800, CS);
        run(ph, 3000);
        EXPECT_COUNTS(1, 2, 1, 1, 0, 0, 1, 0);
        expect(0, W, 0x0aaa);
    }
    ALL_PHASES {
        test_name = "overlap, then a clean read";
        wave(ALL_HIGH);
        bus(900, 0, 0x0bbb);
        low(1000, CS);
        low(1010, WR);
        low(1100, RD);
        /* Still one overlap while one strobe bounces. */
        high(1200, WR);
        low(1300, WR);
        high(1400, WR | RD);
        low_for(1500, RD, 250);
        high(1850, CS);
        run(ph, 3000);
        CHECK_EQ(st.n.rej_overlap, 1);
        CHECK_EQ(st.n.writes, 2);
        CHECK_EQ(st.n.reads, 2);
        CHECK_EQ(n_got, 1);
        expect(0, R, 0x0bbb); /* the first entry of its pulse: no SAME */
    }
}

static void test_long(void)
{
    ALL_PHASES {
        test_name = "overlong pulse with complete strobes";
        wave(ALL_HIGH);
        low(1000, CS);
        low_for(1010, WR, 250);
        low_for(1400, RD, 250);
        high(9000, CS);
        pulse1(10000, WR, 0, 0, 5);
        run(ph, 12000);
        EXPECT_COUNTS(2, 2, 1, 1, 0, 1, 0, 0);
        expect(0, W, 5);
    }
    ALL_PHASES {
        test_name = "strobes late in a long pulse are not seen";
        wave(ALL_HIGH);
        low(1000, CS);
        low_for(5000, WR, 250);
        low_for(6000, RD, 250);
        high(9000, CS);
        run(ph, 12000);
        EXPECT_COUNTS(1, 0, 0, 0, 0, 1, 0, 0);
        CHECK_EQ(n_readings, PULSE_MAX_LOW);
    }
    ALL_PHASES {
        test_name = "a 2.4 us pulse is not long";
        wave(ALL_HIGH);
        bus(900, 0, 3);
        low(1000, CS);
        low_for(2900, WR, 250); /* spans the late 33rd reading too */
        high(3400, CS);
        run(ph, 5000);
        EXPECT_COUNTS(1, 1, 0, 1, 0, 0, 0, 0);
    }
    ALL_PHASES {
        test_name = "times on both sides of the late 33rd reading";
        wave(ALL_HIGH);
        low(1000, CS);
        low_for(1100, WR, 250);
        low_for(3000, RD, 250); /* well past the 33rd reading */
        high(3400, CS);
        run(ph, 5000);
        CHECK_EQ(n_got, 2);
        long long d = (long long)(got[1].t - got[0].t);
        CHECK(d > 1900 - 60 && d < 1900 + 60);
    }
    ALL_PHASES {
        /*
         * Gaps must exceed the longest time between readings, 47 ns, and a
         * strobe spanning that one needs more than 87 ns to be seen twice.
         */
        test_name = "as many strobes as fit in a pulse";
        wave(ALL_HIGH);
        low(1000, CS);
        int n = 0;
        for (uint64_t t = 1000; t + 95 < 3400; t += 140, n++)
            low_for(t, WR, 90);
        high(3450, CS);
        run(ph, 5000);
        EXPECT_COUNTS(1, n, 0, n, 0, 0, 0, 0);
        CHECK(n <= (int)PULSE_MAX_ENTRIES);
    }
}

/*
 * The sampler being switched on or off: the three control lines and the bus
 * rise or fall one at a time, in every order and at various spacings.
 */
static void test_power_transitions(void)
{
    static const int orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2},
                                     {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    static const uint32_t line[3] = {CS, WR, RD};
    static const int spacing[] = {0, 20, 60, 100, 200, 500, 3000, 100000};

    for (int o = 0; o < 6; o++) {
        for (int s = 0; s < 8; s++) {
            uint64_t step = (uint64_t)spacing[s];
            ALL_PHASES {
                test_name = "staggered power-on";
                wave(0);
                for (int i = 0; i < 3; i++)
                    high(1000 + step * (uint64_t)i, line[orders[o][i]]);
                bus(1000 + step, 1, 0xffff);
                run(ph, 205000);
                EXPECT_COUNTS(0, 0, 0, 0, 0, 0, 0, 0);

                test_name = "staggered power-off";
                wave(ALL_HIGH);
                bus(500, 1, 0xffff);
                for (int i = 0; i < 3; i++)
                    low(10000 + step * (uint64_t)i, line[orders[o][i]]);
                bus(10000 + step, 0, 0);
                run(ph, 215000);
                CHECK_EQ(n_got, 0);
                CHECK_EQ(st.n.entries, 0);
            }
        }
    }
}

/* ---- a pulse that has only partly arrived ------------------------------ */

static void test_partial(void)
{
    ALL_PHASES {
        test_name = "a partly arrived pulse changes nothing";
        wave(ALL_HIGH);
        bus(500, 0, 0x4321);
        low(1000, CS);
        low_for(1000, WR, 25);   /* brief */
        low_for(1150, WR, 250);  /* real */
        low(1500, WR);           /* then an overlap */
        low(1550, RD);
        high(1700, WR | RD);
        high(1800, CS);
        capture(ph, 3000);

        pulse_entry_t out[PULSE_MAX_ENTRIES];
        pulse_state_t s = {.carried = RD}, before = s;
        uint32_t n;
        for (uint32_t have = 0; have < n_readings; have++) {
            CHECK_EQ(pulse_decode(&s, readings, MAX_READINGS - 1, 0, have, out,
                                  &n),
                     0);
            CHECK(memcmp(&s, &before, sizeof s) == 0);
            CHECK_EQ(n, 0);
        }
        CHECK_EQ(pulse_decode(&s, readings, MAX_READINGS - 1, 0, n_readings,
                              out, &n),
                 n_readings);
        CHECK_EQ(n, 1);
        CHECK_EQ(s.n.pulses, 1);
        CHECK_EQ(s.n.rej_overlap, 1);
    }
    test_name = "a long two-strobe pulse at every place in a ring";
    static uint32_t round[64];
    wave(ALL_HIGH);
    bus(500, 0, 0x1357);
    low(1000, CS);
    low_for(1100, WR, 400);
    bus(1501, 1, 0x2468);
    low_for(1900, RD, 500);
    bus(2401, 0, 0);
    high(2700, CS);
    capture(11, 4000);
    for (uint32_t start = 0; start < 64; start++) {
        for (uint32_t i = 0; i < 64; i++)
            round[i] = 0; /* /FXCS low and both strobes: must not be read */
        for (uint32_t i = 0; i < n_readings; i++)
            round[(start + i) & 63u] = readings[i];
        pulse_entry_t o[PULSE_MAX_ENTRIES];
        uint32_t k;
        for (uint32_t have = 0; have < n_readings; have++) {
            pulse_state_t early = {0};
            CHECK_EQ(pulse_decode(&early, round, 63, start, have, o, &k), 0);
        }
        pulse_state_t whole = {0};
        CHECK_EQ(pulse_decode(&whole, round, 63, start, n_readings, o, &k),
                 n_readings);
        CHECK_EQ(k, 2);
        CHECK_EQ(o[0].data, 0x1357);
        CHECK_EQ(o[1].data, 0x2468);
        CHECK_EQ(o[0].index, 3);
        CHECK_EQ(o[1].flags, ENTRY_READ | ENTRY_A1 | ENTRY_SAME_PULSE);
        CHECK_EQ(whole.n.rej_overlap, 0);
    }

    test_name = "a pulse that wraps round the ring";
    static uint32_t small[16];
    wave(ALL_HIGH);
    bus(500, 1, 0x0777);
    pulse1(1000, WR, 20, 1, 0x0777);
    capture(7, 3000);
    for (uint32_t i = 0; i < n_readings; i++)
        small[(12 + i) & 15u] = readings[i];
    pulse_entry_t out[PULSE_MAX_ENTRIES];
    pulse_state_t s = {0};
    uint32_t n;
    CHECK_EQ(pulse_decode(&s, small, 15, 12, n_readings, out, &n), n_readings);
    CHECK_EQ(n, 1);
    CHECK_EQ(out[0].data, 0x0777);
}

/* ---- /FXCS bouncing as it falls, as seen on the sampler ----------------- */

/*
 * The write strobe falls first; /FXCS falls, comes back high for a moment, and
 * falls again 80 ns after the first time. The write must be recorded once,
 * whether or not a reading catches the first fall.
 */
static void test_fxcs_bounce(void)
{
    for (int bounce = 1; bounce <= 78; bounce++) {
        for (int lead = 0; lead <= 80; lead += 40) {
            ALL_PHASES {
                test_name = "/FXCS bounces as it falls";
                wave(ALL_HIGH);
                pulse1(1000, WR, 20, 1, 0x0098); /* the address */
                bus(2000, 0, 0x7fff);
                low(2000 - (uint64_t)lead, WR);
                low(2000, CS);
                high(2000 + (uint64_t)bounce, CS);
                low(2080, CS);
                high(2250, WR);
                high(2450, CS);
                run(ph, 4000);
                CHECK_EQ(n_got, 2);
                expect(0, W | A1, 0x0098);
                expect(1, W, 0x7fff);
                CHECK_EQ(st.n.writes, 2); /* as the independent count has it */
                CHECK_EQ(st.n.rej_brief, 0);
                /* Timed from one /FXCS fall or the other. */
                CHECK(n_got < 2 || (got[1].t >= 2000 && got[1].t <= 2100));
            }
        }
    }
    ALL_PHASES {
        test_name = "the next strobe is already low as a pulse closes";
        wave(ALL_HIGH);
        bus(800, 1, 0x007d);
        low(1000, CS);
        low_for(1020, WR, 250);
        high(1400, CS);
        bus(1401, 0, 0x7fff);
        low(1401, WR); /* falls as /FXCS rises: the closing reading has it */
        low(1480, CS);
        high(1650, WR);
        high(1900, CS);
        run(ph, 4000);
        CHECK_EQ(n_got, 2);
        expect(1, W, 0x7fff);
        CHECK_EQ(st.n.writes, 2);
    }
    ALL_PHASES {
        test_name = "a bounce does not lose what was carried";
        wave(ALL_HIGH);
        low(1000, CS);
        low(1100, RD);
        high(1420, CS);   /* the read is still low */
        low(1500, CS);
        high(1501, CS);   /* a bounce, seen in no reading */
        low(1900, CS);
        high(2100, RD);
        high(2300, CS);
        run(ph, 4000);
        CHECK_EQ(n_got, 1);
        CHECK_EQ(st.n.reads, 1);
    }
}

/* Decodes pulses given as raw readings, one array each, in order. */
static int decode_real(pulse_state_t *s, const uint32_t *words, uint32_t n,
                       pulse_entry_t *out)
{
    uint32_t count;

    CHECK_EQ(pulse_decode(s, words, 63, 0, n, out, &count), n);
    return (int)count;
}

#define N(a) ((uint32_t)(sizeof(a) / sizeof(a)[0]))

static void test_real_readings(void)
{
    pulse_entry_t o[PULSE_MAX_ENTRIES];
    pulse_state_t s;

    test_name = "sampler readings: glitch, then a data write";
    s = (pulse_state_t){0};
    CHECK_EQ(decode_real(&s, real_glitch_208, N(real_glitch_208), o), 0);
    CHECK_EQ(decode_real(&s, real_after_208, N(real_after_208), o), 1);
    CHECK_EQ(o[0].flags, 0);
    CHECK_EQ(o[0].data, 0x0000);
    CHECK_EQ(s.n.writes, 1);

    test_name = "sampler readings: glitch, then another data write";
    s = (pulse_state_t){0};
    CHECK_EQ(decode_real(&s, real_glitch_230, N(real_glitch_230), o), 0);
    CHECK_EQ(decode_real(&s, real_after_230, N(real_after_230), o), 1);
    CHECK_EQ(o[0].flags, 0);

    test_name = "sampler readings: glitch, then a write and a read";
    s = (pulse_state_t){0};
    CHECK_EQ(decode_real(&s, real_glitch_2216, N(real_glitch_2216), o), 0);
    CHECK_EQ(decode_real(&s, real_after_2216, N(real_after_2216), o), 2);
    CHECK_EQ(o[0].flags, 0);
    CHECK_EQ(o[1].flags & ENTRY_READ, ENTRY_READ);
    CHECK_EQ(s.n.writes, 1);
    CHECK_EQ(s.n.reads, 1);

    test_name = "sampler readings: strobe low as the address pulse closed";
    s = (pulse_state_t){0};
    uint32_t address[N(real_before_325)];
    memcpy(address, real_before_325, sizeof address);
    /* Its write strobe came earlier in the pulse than the readings kept. */
    decode_real(&s, address, N(address), o);
    CHECK_EQ(decode_real(&s, real_pulse_325, N(real_pulse_325), o), 1);
    CHECK_EQ(o[0].flags, 0);
}

int main(void)
{
    test_single();
    test_two_strobes();
    test_other_devices();
    test_membership();
    test_contents();
    test_back_to_back();
    test_sampler_off();
    test_glitch();
    test_brief();
    test_overlap();
    test_long();
    test_power_transitions();
    test_partial();
    test_fxcs_bounce();
    test_real_readings();
    return test_report();
}
