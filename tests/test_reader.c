/* The ring reader against a simulated DMA writer. */
#include "../firmware/src/reader.h"
#include "test.h"

#define SLOTS 16u

static uint32_t ring[SLOTS];
static reader_t r;
static uint32_t wrote, consumed;

static void start(void)
{
    reader_init(&r, ring, SLOTS, READER_MARK_TIME);
    wrote = consumed = 0;
}

static void write_n(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, wrote++)
        ring[wrote % SLOTS] = 1000 + wrote;
}

/* Reads `n` slots, as a decoder would, then consumes them. */
static bool take(uint32_t n, bool expect_good)
{
    for (uint32_t i = 0; i < n; i++)
        if (expect_good)
            CHECK_EQ(ring[(r.at + i) & r.mask], 1000 + consumed + i);
    consumed += n;
    return reader_consume(&r, n);
}

int main(void)
{
    test_name = "in order over many turns, taken in chunks of every size";
    for (uint32_t burst = 1; burst < SLOTS; burst++) {
        for (uint32_t chunk = 1; chunk <= burst; chunk++) {
            start();
            for (int turn = 0; turn < 40; turn++) {
                write_n(burst);
                while (reader_waiting(&r, wrote % SLOTS)) {
                    uint32_t w = reader_waiting(&r, wrote % SLOTS);
                    CHECK(take(w < chunk ? w : chunk, true));
                }
                CHECK(reader_check(&r));
            }
            CHECK_EQ(consumed, wrote);
        }
    }

    /*
     * With the reader stopped at any position, SLOTS - 1 unread slots fit.
     * One more overwrites the marker and must be detected, as must any larger
     * number, whole turns included.
     */
    for (uint32_t offset = 0; offset < 2 * SLOTS; offset++) {
        for (uint32_t extra = 0; extra <= 4 * SLOTS; extra++) {
            test_name = "lap detection";
            start();
            for (uint32_t i = 0; i < offset; i++) {
                write_n(1);
                CHECK(take(1, true));
            }
            write_n(extra);
            uint32_t w;
            while (!r.lost && (w = reader_waiting(&r, wrote % SLOTS)))
                take(w < 3 ? w : 3, extra < SLOTS);
            reader_check(&r);
            CHECK_EQ(r.lost, extra >= SLOTS);
        }
    }

    test_name = "lapped between reading and consuming";
    start();
    write_n(10);
    CHECK_EQ(reader_waiting(&r, wrote % SLOTS), 10);
    write_n(SLOTS - 10 + 1);
    CHECK(!reader_consume(&r, 4));
    CHECK(!reader_check(&r)); /* and stays lost */

    return test_report();
}
