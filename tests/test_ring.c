#include "../firmware/src/ring.h"
#include "test.h"

#define CAP 8u

static ring_slot_t slots[CAP];

int main(void)
{
    ring_t r;
    entry_t e;

    test_name = "order and field round trip";
    ring_init(&r, slots, CAP);
    CHECK(!ring_pop(&r, &e));
    for (unsigned flags = 0; flags < 8; flags++)
        ring_push(&r, 0x1abc00000000ull + flags, (uint16_t)(0xfff0 + flags),
                  (uint8_t)flags);
    for (unsigned i = 0; i < 8; i++) {
        CHECK(ring_pop(&r, &e));
        CHECK_EQ(e.seq, i);
        CHECK_EQ(e.ticks, 0x1abc00000000ull + i);
        CHECK_EQ(e.data, 0xfff0 + i);
        CHECK_EQ(e.flags, i);
    }
    CHECK(!ring_pop(&r, &e));
    CHECK_EQ(r.dropped, 0);

    test_name = "wrap-around";
    ring_init(&r, slots, CAP);
    r.head = r.tail = UINT32_MAX - 2; /* the indices wrap too */
    for (unsigned i = 0; i < 100; i++) {
        ring_push(&r, i, (uint16_t)i, 0);
        ring_push(&r, i, (uint16_t)(i + 1000), 0);
        CHECK(ring_pop(&r, &e));
        CHECK_EQ(e.data, i);
        CHECK(ring_pop(&r, &e));
        CHECK_EQ(e.data, i + 1000);
        CHECK_EQ(e.seq, 2 * i + 1);
    }
    CHECK_EQ(r.dropped, 0);

    test_name = "overflow drops the new entry, counts it and leaves a gap";
    ring_init(&r, slots, CAP);
    for (unsigned i = 0; i < CAP + 5; i++)
        ring_push(&r, i, (uint16_t)i, 0);
    CHECK_EQ(r.dropped, 5);
    CHECK(ring_pop(&r, &e));
    CHECK_EQ(e.seq, 0);
    ring_push(&r, 99, 99, 0); /* room again */
    for (unsigned i = 1; i < CAP; i++) {
        CHECK(ring_pop(&r, &e));
        CHECK_EQ(e.seq, i);
        CHECK_EQ(e.data, i);
    }
    CHECK(ring_pop(&r, &e));
    CHECK_EQ(e.seq, CAP + 5); /* 5 numbers are missing */
    CHECK_EQ(e.data, 99);
    CHECK(!ring_pop(&r, &e));
    CHECK_EQ(r.dropped, 5);

    return test_report();
}
