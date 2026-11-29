/* Time extension and bus-alive detection. */
#include "../firmware/src/alive.h"
#include "../firmware/src/timebase.h"
#include "test.h"

#define WRAP (1ull << 32)
#define MARGIN 150000u

static void test_timebase(void)
{
    test_name = "captured counts across many wraps";
    static const uint64_t steps[] = {1, 135, 150000, WRAP / 3, WRAP - 1};
    for (int s = 0; s < 5; s++) {
        timebase_t t = {.base = WRAP - 1000};
        uint64_t truth = t.base;
        for (int i = 0; i < 1000; i++) {
            truth += steps[s];
            CHECK_EQ(timebase_extend(&t, (uint32_t)truth), truth);
        }
    }

    test_name = "long silences, kept up by idle calls";
    timebase_t t = {.base = 12345};
    uint64_t truth = 12345;
    for (int i = 0; i < 100; i++) {
        /* Ten wraps of silence, with the idle call twice in each. */
        for (int k = 0; k < 20; k++) {
            truth += WRAP / 2;
            timebase_idle(&t, (uint32_t)truth, MARGIN);
            CHECK_EQ(t.base, truth - MARGIN);
        }
        /* A count taken just before the last idle call, stored after it. */
        CHECK_EQ(timebase_at(&t, (uint32_t)(truth - 100)), truth - 100);
        truth += 135;
        CHECK_EQ(timebase_extend(&t, (uint32_t)truth), truth);
    }

    test_name = "idle never moves the base back";
    t = (timebase_t){.base = 5000000};
    timebase_idle(&t, 5000010, MARGIN);
    CHECK_EQ(t.base, 5000000);
}

#define MS 150000ull

static void test_alive(void)
{
    alive_t a;

    test_name = "sampler off then on";
    alive_init(&a, MS);
    for (uint64_t t = 0; t < 10 * MS; t += 150)
        alive_observe(&a, 0, t);
    CHECK_EQ(a.state, ALIVE_NO);
    for (uint64_t t = 10 * MS; t < 11 * MS; t += 150)
        alive_observe(&a, ALIVE_LINES, t);
    CHECK_EQ(a.state, ALIVE_NO); /* not yet 1 ms */
    alive_observe(&a, ALIVE_LINES, 11 * MS);
    CHECK_EQ(a.state, ALIVE_SEEN);
    CHECK_EQ(a.at, 10 * MS);
    alive_observe(&a, 0, 12 * MS); /* later traffic does not move it */
    alive_observe(&a, ALIVE_LINES, 20 * MS);
    CHECK_EQ(a.at, 10 * MS);

    test_name = "chatter and lines rising one at a time";
    alive_init(&a, MS);
    alive_observe(&a, 0, 0);
    alive_observe(&a, 1, 10);
    alive_observe(&a, 3, 20);
    alive_observe(&a, ALIVE_LINES, 100);
    alive_observe(&a, ALIVE_LINES, MS / 2);
    alive_observe(&a, 5, MS / 2 + 1);
    for (uint64_t t = MS; t <= 2 * MS; t += 1000)
        alive_observe(&a, ALIVE_LINES, t);
    CHECK_EQ(a.state, ALIVE_SEEN);
    CHECK_EQ(a.at, MS);

    for (uint32_t first = 1; first <= ALIVE_LINES; first++) {
        test_name = "already on when watching starts";
        alive_init(&a, MS);
        alive_observe(&a, first, 500);
        alive_observe(&a, ALIVE_LINES, 900);
        CHECK_EQ(a.state, ALIVE_ALREADY_ON);
        CHECK_EQ(a.at, first == ALIVE_LINES ? 500 : 900);
    }
}

int main(void)
{
    test_timebase();
    test_alive();
    return test_report();
}
