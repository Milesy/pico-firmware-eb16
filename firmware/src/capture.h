/*
 * Hardware capture of /FXCS pulses: one PIO state machine reads the pins while
 * /FXCS is low and DMA stores the readings in one ring. A second signals each
 * pulse, and chained DMA stores its time in another.
 */
#ifndef EB16_CAPTURE_H
#define EB16_CAPTURE_H

#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/structs/timer.h"

/* The most a DMA address wrap covers: 32 KB each. */
#define CAPTURE_SLOTS_LOG2 13
#define CAPTURE_SLOTS (1u << CAPTURE_SLOTS_LOG2)

extern volatile uint32_t capture_readings[CAPTURE_SLOTS];
/* Timer counts, in system clock cycles: one for each pulse, in order. */
extern volatile uint32_t capture_times[CAPTURE_SLOTS];

typedef struct {
    PIO pio;
    uint sm_read, sm_time;
    uint offset_read, offset_time;
    uint pin_base; /* the GPIO carrying /FXCS */
    int dma_read, dma_take, dma_time;
} capture_t;

/* Claims the hardware. The time base is TIMER1 counting system clocks. */
void capture_init(capture_t *c, PIO pio, uint pin_base);

/* Starts from empty, at the first slot of both rings. */
void capture_start(capture_t *c);

/*
 * Stops the state machines, so that nothing more is captured, while DMA goes
 * on to store what they had already read.
 */
void capture_pause(capture_t *c);

/* Stops capturing. What is in the rings stays there. */
void capture_stop(capture_t *c);

/* True if either state machine has found its queue full since the start. */
bool capture_stalled(const capture_t *c);

/* The slot of each ring that DMA will fill next. */
static __force_inline uint32_t capture_readings_next(const capture_t *c)
{
    uintptr_t next = dma_hw->ch[c->dma_read].write_addr;

    return (uint32_t)((next - (uintptr_t)capture_readings) / sizeof(uint32_t));
}

static __force_inline uint32_t capture_times_next(const capture_t *c)
{
    uintptr_t next = dma_hw->ch[c->dma_time].write_addr;

    return (uint32_t)((next - (uintptr_t)capture_times) / sizeof(uint32_t));
}

#endif
