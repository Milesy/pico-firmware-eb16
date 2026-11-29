/*
 * Hardware capture of the control-line changes: a PIO state machine, and two
 * chained DMA channels that store each word and then the time.
 */
#ifndef EB16_CAPTURE_H
#define EB16_CAPTURE_H

#include "hardware/dma.h"
#include "hardware/pio.h"

#include "capture_ring.h"

/* The most a DMA address wrap covers: 32 KB. */
#define CAPTURE_SLOTS_LOG2 13
#define CAPTURE_SLOTS (1u << CAPTURE_SLOTS_LOG2)

typedef struct {
    PIO pio;
    uint sm;
    uint offset;
    uint pin_base; /* the GPIO carrying /FXCS */
    int dma_word;
    int dma_time;
    capture_ring_t ring;
} capture_t;

/* Claims the hardware. The time base is TIMER1 counting system clocks. */
void capture_init(capture_t *c, PIO pio, uint pin_base);

/*
 * Starts from empty. The first word reports the levels at the start. With
 * `with_dma` false nothing takes words from PIO, which tests overflow
 * detection.
 */
void capture_start(capture_t *c, bool with_dma);

/* Stops capturing. Words already in the rings stay readable. */
void capture_stop(capture_t *c);

/* True if PIO has had to drop a word because its queue was full. */
bool capture_queue_overflowed(const capture_t *c);

/* The slot the DMA will complete next: that of the pending time. */
static __force_inline uint32_t capture_written(const capture_t *c)
{
    uintptr_t next = dma_hw->ch[c->dma_time].write_addr;

    return (uint32_t)((next - (uintptr_t)c->ring.times) / sizeof(uint32_t));
}

static __force_inline bool capture_take(capture_t *c, uint32_t *word,
                                        uint32_t *time)
{
    return capture_ring_take(&c->ring, capture_written(c), word, time);
}

/* The current time, on the same count as the captured times. */
static __force_inline uint32_t capture_now(void)
{
    return timer1_hw->timerawl;
}

#endif
