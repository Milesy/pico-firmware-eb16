/* The capture ring reader against a simulated DMA writer. */
#include "../firmware/src/capture_ring.h"
#include "test.h"

#define SLOTS 16u

static uint32_t words[SLOTS], times[SLOTS];
static capture_ring_t r;
static uint32_t wrote;

static void start(void)
{
    capture_ring_init(&r, words, times, SLOTS);
    wrote = 0;
}

static void write_one(void)
{
    words[wrote % SLOTS] = 1000 + wrote;
    times[wrote % SLOTS] = 2000 + wrote;
    wrote++;
}

static bool take(uint32_t *w, uint32_t *t)
{
    return capture_ring_take(&r, wrote % SLOTS, w, t);
}

int main(void)
{
    uint32_t w, t;

    test_name = "in order over many turns, never lost";
    for (uint32_t burst = 1; burst < SLOTS; burst++) {
        start();
        uint32_t expect = 0;
        for (int turn = 0; turn < 50; turn++) {
            for (uint32_t i = 0; i < burst; i++)
                write_one();
            while (take(&w, &t)) {
                CHECK_EQ(w, 1000 + expect);
                CHECK_EQ(t, 2000 + expect);
                expect++;
            }
            CHECK(!capture_ring_check(&r));
        }
        CHECK_EQ(expect, wrote);
        CHECK_EQ(r.most_waiting, burst);
    }

    /*
     * With the reader stopped at any position, the ring holds SLOTS - 1 unread
     * words. One more overwrites the marker and must be detected, and so must
     * any larger number, including whole turns.
     */
    for (uint32_t offset = 0; offset < 2 * SLOTS; offset++) {
        for (uint32_t extra = 0; extra <= 4 * SLOTS; extra++) {
            test_name = "lap detection";
            start();
            for (uint32_t i = 0; i < offset; i++) {
                write_one();
                CHECK(take(&w, &t));
            }
            for (uint32_t i = 0; i < extra; i++)
                write_one();
            uint32_t expect = offset, got = 0;
            while (take(&w, &t)) {
                CHECK_EQ(w, 1000 + expect);
                expect++;
                got++;
            }
            capture_ring_check(&r);
            CHECK_EQ(r.lost, extra >= SLOTS);
            if (extra < SLOTS)
                CHECK_EQ(got, extra);
        }
    }

    test_name = "writer laps while words are being read";
    start();
    for (uint32_t i = 0; i < 10; i++)
        write_one();
    CHECK(take(&w, &t));
    for (uint32_t i = 0; i < SLOTS; i++)
        write_one();
    CHECK(!take(&w, &t));
    CHECK(r.lost);
    CHECK(!take(&w, &t)); /* and stays lost */

    return test_report();
}
