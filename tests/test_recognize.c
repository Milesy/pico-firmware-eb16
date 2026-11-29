/*
 * Recognition tests on synthetic waveforms. Times are in nanoseconds (one tick
 * is 1 ns). Each waveform is sampled every PERIOD ns, the slowest rate the
 * firmware may run at, at every possible phase.
 */
#include <string.h>

#include "../firmware/src/recognize.h"
#include "test.h"

#define PERIOD 50
#define MAX_EDGES 4096
#define MAX_ENTRIES 512

static const rec_cfg_t cfg = {REC_LEAD_NS, REC_MIN_NS, REC_LONG_NS, REC_ALIVE_NS};

/* ---- waveform ---------------------------------------------------------- */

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

/* Puts a value on A1 and D0..D15. */
static void bus(uint64_t t, int a1, uint16_t data)
{
    set(t, REC_A1 | (0xffffu << REC_PIN_D0),
        (a1 ? REC_A1 : 0) | ((uint32_t)data << REC_PIN_D0));
}

static int edge_cmp(const void *a, const void *b)
{
    const edge_t *x = a, *y = b;
    if (x->t != y->t)
        return x->t < y->t ? -1 : 1;
    return x->order - y->order;
}

/* ---- running ----------------------------------------------------------- */

static ring_slot_t slots[1024];
static ring_t ring;
static rec_t rec;
static entry_t got[MAX_ENTRIES];
static int n_got;

static void run(int phase, uint64_t end)
{
    qsort(edges, (size_t)n_edges, sizeof edges[0], edge_cmp);
    ring_init(&ring, slots, 1024);
    uint32_t level = initial, prev = initial;
    int next = 0;
    int started = 0;

    for (uint64_t t = (uint64_t)phase; t < end; t += PERIOD) {
        while (next < n_edges && edges[next].t <= t) {
            level = (level & ~edges[next].mask) | edges[next].value;
            next++;
        }
        if (!started) {
            rec_start(&rec, &cfg, &ring, level, t);
            started = 1;
        } else {
            if ((level ^ prev) & REC_CTRL_MASK)
                rec_change(&rec, prev, level, t);
            if (t >= rec.deadline)
                rec_tick(&rec, t);
        }
        prev = level;
    }
    n_got = 0;
    while (n_got < MAX_ENTRIES && ring_pop(&ring, &got[n_got]))
        n_got++;
}

#define IDLE_HIGH REC_CTRL_MASK
#define ALL_PHASES for (int ph = 0; ph < PERIOD; ph++)

#define W 0
#define R ENTRY_READ
#define A1 ENTRY_A1
#define SAME ENTRY_SAME_PULSE

static void expect(int i, unsigned flags, unsigned data)
{
    CHECK(i < n_got);
    if (i < n_got) {
        CHECK_EQ(got[i].flags, flags);
        CHECK_EQ(got[i].data, data);
    }
}

/* Times are relative to arming, which happens at `phase`. */
static void expect_time(int i, uint64_t when, int phase)
{
    long long diff = (long long)got[i].ticks + phase - (long long)when;
    CHECK(diff >= 0 && diff < PERIOD);
}

#define EXPECT_COUNTS(p, w_, r_, e, ns, lg, ov, br)   \
    do {                                              \
        CHECK_EQ(rec.n.pulses, p);                    \
        CHECK_EQ(rec.n.writes, w_);                   \
        CHECK_EQ(rec.n.reads, r_);                    \
        CHECK_EQ(rec.n.entries, e);                   \
        CHECK_EQ(rec.n.rej_nostrobe, ns);             \
        CHECK_EQ(rec.n.rej_long, lg);                 \
        CHECK_EQ(rec.n.rej_overlap, ov);              \
        CHECK_EQ(rec.n.rej_brief, br);                \
        CHECK_EQ(rec.n.rej_full, 0);                  \
        CHECK_EQ(n_got, e);                           \
    } while (0)

/*
 * A normal one-strobe pulse at T: 420 ns, the strobe 250 ns long starting
 * `delay` after /FXCS (negative: before it).
 */
static void pulse1(uint64_t T, uint32_t strobe, int delay, int a1, uint16_t data)
{
    bus(T - 200, a1, data);
    low(T, REC_FXCS);
    low_for((uint64_t)((long long)T + delay), strobe, 250);
    high(T + 420, REC_FXCS);
}

/* ---- Only EB16 accesses are recorded; Entry contents ------------------- */

static void test_single(void)
{
    for (int delay = 0; delay <= 80; delay += 80) {
        ALL_PHASES {
            test_name = "single write";
            wave(IDLE_HIGH);
            pulse1(1000, REC_IOWR, delay, 1, 0x0238);
            run(ph, 3000);
            EXPECT_COUNTS(1, 1, 0, 1, 0, 0, 0, 0);
            expect(0, W | A1, 0x0238);
            expect_time(0, 1000 + (uint64_t)delay, ph);

            test_name = "single read";
            wave(IDLE_HIGH);
            pulse1(1000, REC_IORD, delay, 0, 0xbeef);
            run(ph, 3000);
            EXPECT_COUNTS(1, 0, 1, 1, 0, 0, 0, 0);
            expect(0, R, 0xbeef);
        }
    }
}

/* Two strobes in one pulse, `gap` ns apart, with the bus changing between. */
static void two_strobes(uint32_t first, uint32_t second, uint64_t gap)
{
    ALL_PHASES {
        wave(IDLE_HIGH);
        bus(800, 0, 0x1234);
        low(1000, REC_FXCS);
        low_for(1020, first, 250);
        /* The bus changes in the gap, just after the first strobe ends. */
        bus(1271, 1, 0xa5c3);
        low_for(1270 + gap, second, 250);
        bus(1270 + gap + 251, 0, 0xffff);
        high(1270 + gap + 330, REC_FXCS);
        run(ph, 4000);
        int writes = (first == REC_IOWR) + (second == REC_IOWR);
        EXPECT_COUNTS(1, writes, 2 - writes, 2, 0, 0, 0, 0);
        expect(0, first == REC_IORD ? R : W, 0x1234);
        expect(1, (second == REC_IORD ? R : W) | A1 | SAME, 0xa5c3);
        if (n_got == 2) {
            long long d = (long long)(got[1].ticks - got[0].ticks);
            long long want = (long long)(250 + gap);
            CHECK(d > want - 200 && d < want + 200);
        }
    }
}

static void test_two_strobes(void)
{
    test_name = "write then read, 80 ns gap";
    two_strobes(REC_IOWR, REC_IORD, 80);
    test_name = "two writes, 80 ns gap";
    two_strobes(REC_IOWR, REC_IOWR, 80);
    test_name = "write then read, 250 ns gap";
    two_strobes(REC_IOWR, REC_IORD, 250);
    test_name = "read then write, 80 ns gap";
    two_strobes(REC_IORD, REC_IOWR, 80);
}

static void test_other_devices(void)
{
    ALL_PHASES {
        test_name = "another device's strobes while /FXCS is high";
        wave(IDLE_HIGH);
        for (int i = 0; i < 20; i++) {
            bus(900 + 600 * (uint64_t)i, i & 1, (uint16_t)(i * 77));
            low_for(1000 + 600 * (uint64_t)i, i % 3 ? REC_IORD : REC_IOWR, 250);
        }
        run(ph, 20000);
        EXPECT_COUNTS(0, 0, 0, 0, 0, 0, 0, 0);
    }
}

static void test_address_then_data(void)
{
    ALL_PHASES {
        test_name = "address then data in two pulses";
        wave(IDLE_HIGH);
        pulse1(1000, REC_IOWR, 0, 1, 0x0238);
        low_for(1550, REC_IORD, 250); /* someone else, between the pulses */
        pulse1(2100, REC_IOWR, 40, 0, 0x03a5);
        run(ph, 4000);
        EXPECT_COUNTS(2, 2, 0, 2, 0, 0, 0, 0);
        expect(0, W | A1, 0x0238);
        expect(1, W, 0x03a5);
    }
    ALL_PHASES {
        test_name = "timestamps of pulses 0.9 us apart";
        wave(IDLE_HIGH);
        pulse1(1000, REC_IOWR, 0, 1, 1);
        pulse1(1900, REC_IOWR, 0, 0, 2);
        run(ph, 4000);
        CHECK_EQ(n_got, 2);
        long long d = (long long)(got[1].ticks - got[0].ticks);
        CHECK(d > 900 - 200 && d < 900 + 200);
    }
}

static void test_data_is_last_sample_with_strobe_low(void)
{
    ALL_PHASES {
        test_name = "data changing early in the strobe";
        wave(IDLE_HIGH);
        bus(900, 0, 0x1111);
        low(1000, REC_FXCS);
        low(1000, REC_IOWR);
        bus(1100, 1, 0x2222);
        high(1250, REC_IOWR);
        bus(1251, 0, 0x3333);
        high(1420, REC_FXCS);
        run(ph, 3000);
        expect(0, W | A1, 0x2222);
    }
    ALL_PHASES {
        test_name = "strobe still low when /FXCS rises";
        wave(IDLE_HIGH);
        bus(900, 1, 0x00ff);
        low(1000, REC_FXCS);
        low(1050, REC_IOWR);
        high(1350, REC_FXCS);
        bus(1351, 0, 0);
        high(1450, REC_IOWR);
        run(ph, 3000);
        EXPECT_COUNTS(1, 1, 0, 1, 0, 0, 0, 0);
        expect(0, W | A1, 0x00ff);
    }
    ALL_PHASES {
        test_name = "strobe and /FXCS rise together";
        wave(IDLE_HIGH);
        bus(900, 0, 0x4444);
        low(1000, REC_FXCS);
        low(1050, REC_IORD);
        high(1350, REC_FXCS | REC_IORD);
        bus(1350, 1, 0);
        run(ph, 3000);
        EXPECT_COUNTS(1, 0, 1, 1, 0, 0, 0, 0);
        expect(0, R, 0x4444);
    }
}

/* ---- Strobes falling with or before /FXCS ------------------------------ */

static void test_leading(void)
{
    for (int s = 0; s < 2; s++) {
        uint32_t strobe = s ? REC_IORD : REC_IOWR;
        for (int lead = 0; lead <= 100; lead++) {
            ALL_PHASES {
                test_name = "strobe falls with or up to 100 ns before /FXCS";
                wave(IDLE_HIGH);
                pulse1(1000, strobe, -lead, 1, 0x5a5a);
                run(ph, 3000);
                EXPECT_COUNTS(1, !s, s, 1, 0, 0, 0, 0);
                expect(0, (s ? R : W) | A1, 0x5a5a);
                expect_time(0, 1000 - (uint64_t)lead, ph);
            }
        }
        for (int lead = 200; lead <= 240; lead += 10) {
            ALL_PHASES {
                test_name = "strobe fell 200 ns or more before /FXCS";
                wave(IDLE_HIGH);
                bus(500, 0, 1);
                low(1000 - (uint64_t)lead, strobe);
                low(1000, REC_FXCS);
                high(1100, strobe);
                high(1420, REC_FXCS);
                run(ph, 3000);
                EXPECT_COUNTS(1, 0, 0, 0, 1, 0, 0, 0);
            }
        }
        ALL_PHASES {
            test_name = "strobe ends before /FXCS falls";
            wave(IDLE_HIGH);
            low_for(900, strobe, 60);
            low(1000, REC_FXCS);
            high(1420, REC_FXCS);
            run(ph, 3000);
            EXPECT_COUNTS(1, 0, 0, 0, 1, 0, 0, 0);
        }
        ALL_PHASES {
            test_name = "ignored strobe rises, then a real one follows";
            wave(IDLE_HIGH);
            bus(500, 0, 7);
            low(700, strobe);
            low(1000, REC_FXCS);
            high(1050, strobe);
            low_for(1200, strobe, 250);
            high(1650, REC_FXCS);
            run(ph, 3000);
            EXPECT_COUNTS(1, !s, s, 1, 0, 0, 0, 0);
            expect(0, s ? R : W, 7);
        }
    }
    ALL_PHASES {
        test_name = "both strobes low when /FXCS falls";
        wave(IDLE_HIGH);
        low(950, REC_IOWR);
        low(960, REC_IORD);
        low(1000, REC_FXCS);
        high(1200, REC_IOWR | REC_IORD);
        high(1420, REC_FXCS);
        run(ph, 3000);
        EXPECT_COUNTS(1, 1, 1, 0, 0, 0, 1, 0);
    }
    ALL_PHASES {
        test_name = "stale strobe overlapping a new one";
        wave(IDLE_HIGH);
        low(500, REC_IORD);
        low(1000, REC_FXCS);
        low(1100, REC_IOWR);
        high(1300, REC_IOWR | REC_IORD);
        high(1420, REC_FXCS);
        run(ph, 3000);
        EXPECT_COUNTS(1, 1, 0, 0, 0, 0, 1, 0);
    }
}

static void test_back_to_back(void)
{
    ALL_PHASES {
        test_name = "0.25 us high after a two-strobe pulse, then an 80 ns lead";
        wave(IDLE_HIGH);
        for (int i = 0; i < 20; i++) {
            uint64_t T = 1000 + 3000 * (uint64_t)i;
            bus(T - 200, 0, (uint16_t)(3 * i));
            low(T, REC_FXCS);
            low_for(T, REC_IOWR, 250);
            bus(T + 251, 0, (uint16_t)(3 * i + 1));
            low_for(T + 330, REC_IORD, 250);
            high(T + 830, REC_FXCS);
            bus(T + 831, 1, (uint16_t)(3 * i + 2));
            low_for(T + 1000, REC_IOWR, 250); /* 80 ns before /FXCS */
            low(T + 1080, REC_FXCS);
            high(T + 1500, REC_FXCS);
        }
        run(ph, 62000);
        EXPECT_COUNTS(40, 40, 20, 60, 0, 0, 0, 0);
        for (int i = 0; i < 20; i++) {
            expect(3 * i, W, 3 * (unsigned)i);
            expect(3 * i + 1, R | SAME, 3 * (unsigned)i + 1);
            expect(3 * i + 2, W | A1, 3 * (unsigned)i + 2);
        }
    }
    ALL_PHASES {
        test_name = "strobe still low at /FXCS rise does not join a second pulse";
        wave(IDLE_HIGH);
        low(1000, REC_FXCS);
        low(1300, REC_IOWR);
        high(1400, REC_FXCS);
        low(1460, REC_FXCS);
        high(1500, REC_IOWR);
        high(1800, REC_FXCS);
        run(ph, 3000);
        CHECK_EQ(rec.n.pulses, 2);
        CHECK_EQ(rec.n.writes, 1);
        CHECK_EQ(rec.n.entries, n_got);
        CHECK(n_got <= 1);
    }
}

/* ---- Non-access activity is rejected and counted ----------------------- */

static void test_sampler_off(void)
{
    ALL_PHASES {
        test_name = "sampler off: all lines low";
        wave(0);
        run(ph, 3000000);
        EXPECT_COUNTS(0, 0, 0, 0, 0, 0, 0, 0);
        CHECK_EQ(rec.alive, REC_ALIVE_NO);
        CHECK(!rec.already_on);
        CHECK(rec.deadline == REC_NEVER);
    }
}

static void test_glitch(void)
{
    for (int width = 20; width <= 700; width += 20) {
        ALL_PHASES {
            test_name = "/FXCS pulse without a strobe";
            wave(IDLE_HIGH);
            low_for(1000, REC_FXCS, (uint64_t)width);
            run(ph, 3000);
            int seen = rec.n.pulses; /* a very short one can be missed */
            if (width >= PERIOD)
                CHECK_EQ(seen, 1);
            EXPECT_COUNTS(seen, 0, 0, 0, seen, 0, 0, 0);
        }
    }
}

static void test_brief(void)
{
    ALL_PHASES {
        test_name = "brief strobe";
        wave(IDLE_HIGH);
        low(1000, REC_FXCS);
        low_for(1100, REC_IOWR, 30);
        high(1420, REC_FXCS);
        run(ph, 3000);
        int seen = rec.n.writes;
        EXPECT_COUNTS(1, seen, 0, 0, !seen, 0, 0, seen);
    }
    ALL_PHASES {
        test_name = "brief strobe beside a real one";
        wave(IDLE_HIGH);
        bus(900, 0, 9);
        low(1000, REC_FXCS);
        low_for(1010, REC_IOWR, 250);
        low_for(1400, REC_IORD, PERIOD);
        high(1700, REC_FXCS);
        run(ph, 3000);
        EXPECT_COUNTS(1, 1, 1, 1, 0, 0, 0, 1);
        expect(0, W, 9);
    }
}

static void test_overlap(void)
{
    ALL_PHASES {
        test_name = "clean write, then an overlap";
        wave(IDLE_HIGH);
        bus(900, 0, 0x0aaa);
        low(1000, REC_FXCS);
        low_for(1010, REC_IOWR, 250);
        low(1400, REC_IOWR);
        low(1500, REC_IORD);
        high(1600, REC_IOWR);
        high(1700, REC_IORD);
        high(1800, REC_FXCS);
        run(ph, 3000);
        EXPECT_COUNTS(1, 2, 1, 1, 0, 0, 1, 0);
        expect(0, W, 0x0aaa);
    }
    ALL_PHASES {
        test_name = "overlap, then a clean read";
        wave(IDLE_HIGH);
        bus(900, 0, 0x0bbb);
        low(1000, REC_FXCS);
        low(1010, REC_IOWR);
        low(1100, REC_IORD);
        /* Still one overlap while one strobe bounces. */
        high(1200, REC_IOWR);
        low(1300, REC_IOWR);
        high(1400, REC_IOWR | REC_IORD);
        low_for(1500, REC_IORD, 250);
        high(1850, REC_FXCS);
        run(ph, 3000);
        CHECK_EQ(rec.n.rej_overlap, 1);
        CHECK_EQ(rec.n.writes, 2);
        CHECK_EQ(rec.n.reads, 2);
        CHECK_EQ(n_got, 1);
        expect(0, R, 0x0bbb); /* the first entry of its pulse: no SAME */
    }
}

static void test_long(void)
{
    ALL_PHASES {
        test_name = "overlong pulse with complete strobes";
        wave(IDLE_HIGH);
        low(1000, REC_FXCS);
        low_for(1010, REC_IOWR, 250);
        low_for(1400, REC_IORD, 250);
        high(9000, REC_FXCS);
        pulse1(10000, REC_IOWR, 0, 0, 5);
        run(ph, 12000);
        EXPECT_COUNTS(2, 2, 1, 1, 0, 1, 0, 0);
        expect(0, W, 5);
    }
    ALL_PHASES {
        test_name = "strobes during a long pulse are still counted";
        wave(IDLE_HIGH);
        low(1000, REC_FXCS);
        low_for(5000, REC_IOWR, 250);
        low_for(6000, REC_IORD, 250);
        high(9000, REC_FXCS);
        run(ph, 12000);
        EXPECT_COUNTS(1, 1, 1, 0, 0, 1, 0, 0);
    }
    ALL_PHASES {
        test_name = "a 1.5 us pulse is not long";
        wave(IDLE_HIGH);
        bus(900, 0, 3);
        low(1000, REC_FXCS);
        low_for(1100, REC_IOWR, 250);
        high(2500, REC_FXCS);
        run(ph, 4000);
        EXPECT_COUNTS(1, 1, 0, 1, 0, 0, 0, 0);
    }
}

static void test_pending_capacity(void)
{
    ALL_PHASES {
        test_name = "as many strobes as fit in a pulse";
        wave(IDLE_HIGH);
        low(1000, REC_FXCS);
        int n = 0;
        for (uint64_t t = 1000; t + 100 < 2950; t += 180, n++)
            low_for(t, REC_IOWR, 100);
        high(2950, REC_FXCS);
        run(ph, 4000);
        CHECK_EQ(rec.n.writes, n);
        CHECK_EQ(rec.n.rej_full, 0);
        CHECK_EQ(rec.n.rej_long, 0);
        CHECK_EQ(rec.n.entries + rec.n.rej_brief, n);
    }
    CHECK(REC_LONG_NS / REC_MIN_NS < REC_PENDING);
}

/*
 * The sampler being switched on or off: the three control lines and the bus
 * rise or fall one at a time, in every order and at various spacings.
 */
static void test_power_transitions(void)
{
    static const int orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2},
                                     {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    static const uint32_t line[3] = {REC_FXCS, REC_IOWR, REC_IORD};
    static const int spacing[] = {0, 20, 60, 100, 200, 500, 3000, 100000};

    for (int o = 0; o < 6; o++) {
        for (int s = 0; s < (int)(sizeof spacing / sizeof spacing[0]); s++) {
            uint64_t step = (uint64_t)spacing[s];
            ALL_PHASES {
                test_name = "staggered power-on";
                wave(0);
                for (int i = 0; i < 3; i++)
                    high(1000 + step * (uint64_t)i, line[orders[o][i]]);
                bus(1000 + step, 1, 0xffff);
                run(ph, 1500000);
                EXPECT_COUNTS(0, 0, 0, 0, 0, 0, 0, 0);
                CHECK_EQ(rec.alive, REC_ALIVE_SEEN);
                CHECK(!rec.already_on);
                long long d = (long long)rec.alive_ticks + ph -
                              (long long)(1000 + 2 * step);
                CHECK(d >= 0 && d < PERIOD);

                test_name = "staggered power-off";
                wave(IDLE_HIGH);
                bus(500, 1, 0xffff);
                for (int i = 0; i < 3; i++)
                    low(10000 + step * (uint64_t)i, line[orders[o][i]]);
                bus(10000 + step, 0, 0);
                run(ph, 500000);
                CHECK_EQ(n_got, 0);
                CHECK_EQ(rec.n.entries, 0);
            }
        }
    }
}

static void test_bus_alive(void)
{
    ALL_PHASES {
        test_name = "chatter before the bus comes alive";
        wave(0);
        high(1000, REC_CTRL_MASK);
        low_for(500000, REC_IOWR, 1000);
        run(ph, 3000000);
        CHECK_EQ(rec.alive, REC_ALIVE_SEEN);
        long long d = (long long)rec.alive_ticks + ph - 501000;
        CHECK(d >= 0 && d < PERIOD);

        test_name = "traffic after the bus is alive does not move the time";
        wave(0);
        high(1000, REC_CTRL_MASK);
        pulse1(2000000, REC_IOWR, 0, 0, 1);
        run(ph, 5000000);
        d = (long long)rec.alive_ticks + ph - 1000;
        CHECK(d >= 0 && d < PERIOD);

        test_name = "armed with the sampler already on";
        wave(IDLE_HIGH);
        for (uint64_t t = 1000; t < 100000; t += 5000)
            low_for(t, REC_IORD, 250);
        run(ph, 100000);
        CHECK_EQ(rec.alive, REC_ALIVE_ALREADY_ON);
        CHECK(rec.already_on);
        CHECK(rec.alive_ticks < 5000);

        test_name = "armed in the middle of a pulse";
        wave(REC_STROBES); /* /FXCS low, strobes high */
        bus(0, 0, 1);
        low_for(60, REC_IOWR, 100);
        high(300, REC_FXCS);
        pulse1(2000, REC_IOWR, 0, 0, 2);
        run(ph, 5000);
        EXPECT_COUNTS(1, 1, 0, 1, 0, 0, 0, 0);
        expect(0, W, 2);
        CHECK_EQ(rec.alive, REC_ALIVE_ALREADY_ON);
    }
}

int main(void)
{
    test_single();
    test_two_strobes();
    test_other_devices();
    test_address_then_data();
    test_data_is_last_sample_with_strobe_low();
    test_leading();
    test_back_to_back();
    test_sampler_off();
    test_glitch();
    test_brief();
    test_overlap();
    test_long();
    test_pending_capacity();
    test_power_transitions();
    test_bus_alive();
    return test_report();
}
