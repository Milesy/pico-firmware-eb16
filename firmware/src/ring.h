/*
 * Single-producer, single-consumer ring of recorded entries.
 *
 * Hardware-free, so that it can be tested on the laptop. The producer never
 * waits: when the ring is full the new entry is dropped and counted. Every
 * entry takes a sequence number first, so a loss also shows as a gap.
 */
#ifndef EB16_RING_H
#define EB16_RING_H

#include <stdbool.h>
#include <stdint.h>

#define ENTRY_READ 0x1u       /* /IORD strobe; otherwise /IOWR */
#define ENTRY_A1 0x2u         /* A1 was high */
#define ENTRY_SAME_PULSE 0x4u /* same /FXCS pulse as the previous entry */

/* An entry as the two sides see it. */
typedef struct {
    uint64_t ticks;
    uint32_t seq;
    uint16_t data;
    uint8_t flags;
} entry_t;

/* An entry as stored: 12 bytes, with 45 bits of time. */
typedef struct {
    uint32_t ticks_lo;
    uint32_t seq;
    uint16_t data;
    uint16_t ticks_hi_flags; /* bits 0-12: ticks 32-44; bits 13-15: flags */
} ring_slot_t;

_Static_assert(sizeof(ring_slot_t) == 12, "ring slot size");

typedef struct {
    ring_slot_t *slots;
    uint32_t mask;     /* capacity - 1; the capacity is a power of two */
    uint32_t head;     /* written by the producer only */
    uint32_t tail;     /* written by the consumer only */
    uint32_t next_seq; /* producer only */
    uint32_t dropped;  /* written by the producer only */
} ring_t;

/* Only call while neither side is using the ring. */
static inline void ring_init(ring_t *r, ring_slot_t *slots, uint32_t capacity)
{
    r->slots = slots;
    r->mask = capacity - 1;
    r->head = 0;
    r->tail = 0;
    r->next_seq = 0;
    r->dropped = 0;
}

static inline __attribute__((always_inline)) void
ring_push(ring_t *r, uint64_t ticks, uint16_t data, uint8_t flags)
{
    uint32_t seq = r->next_seq++;
    uint32_t head = r->head;
    uint32_t tail = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);

    if (head - tail > r->mask) {
        __atomic_store_n(&r->dropped, r->dropped + 1, __ATOMIC_RELAXED);
        return;
    }
    ring_slot_t *s = &r->slots[head & r->mask];
    s->ticks_lo = (uint32_t)ticks;
    s->seq = seq;
    s->data = data;
    s->ticks_hi_flags =
        (uint16_t)(((uint32_t)(ticks >> 32) & 0x1fffu) | ((uint32_t)flags << 13));
    __atomic_store_n(&r->head, head + 1, __ATOMIC_RELEASE);
}

static inline bool ring_pop(ring_t *r, entry_t *out)
{
    uint32_t tail = r->tail;

    if (__atomic_load_n(&r->head, __ATOMIC_ACQUIRE) == tail)
        return false;
    const ring_slot_t *s = &r->slots[tail & r->mask];
    out->ticks = (uint64_t)s->ticks_lo |
                 ((uint64_t)(s->ticks_hi_flags & 0x1fffu) << 32);
    out->seq = s->seq;
    out->data = s->data;
    out->flags = (uint8_t)(s->ticks_hi_flags >> 13);
    __atomic_store_n(&r->tail, tail + 1, __ATOMIC_RELEASE);
    return true;
}

#endif
