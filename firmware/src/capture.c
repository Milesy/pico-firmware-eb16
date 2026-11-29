#include "hardware/structs/busctrl.h"
#include "hardware/timer.h"

#include "capture.h"
#include "capture.pio.h"

#define RING_BYTES_LOG2 (CAPTURE_SLOTS_LOG2 + 2)
#define PULSE_IRQ 0

/* DMA's address wrap needs each ring aligned to its own size. */
volatile uint32_t capture_readings[CAPTURE_SLOTS]
    __attribute__((aligned(1u << RING_BYTES_LOG2)));
volatile uint32_t capture_times[CAPTURE_SLOTS]
    __attribute__((aligned(1u << RING_BYTES_LOG2)));
static volatile uint32_t signal_word; /* taken and not used */

void capture_init(capture_t *c, PIO pio, uint pin_base)
{
    c->pio = pio;
    c->pin_base = pin_base;
    c->sm_read = (uint)pio_claim_unused_sm(pio, true);
    c->sm_time = (uint)pio_claim_unused_sm(pio, true);
    c->offset_read = pio_add_program(pio, &capture_program);
    c->offset_time = pio_add_program(pio, &capture_time_program);
    c->dma_read = dma_claim_unused_channel(true);
    c->dma_take = dma_claim_unused_channel(true);
    c->dma_time = dma_claim_unused_channel(true);

    /* TIMER1 counts system clock cycles instead of microseconds. */
    timer1_hw->source = TIMER_SOURCE_CLK_SYS_BITS;

    /*
     * A late copy of the timer distorts a time, and the decoder on core 1 has
     * bursts to keep up with: DMA and core 1 go before core 0 on the bus.
     */
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS |
                           BUSCTRL_BUS_PRIORITY_DMA_R_BITS |
                           BUSCTRL_BUS_PRIORITY_PROC1_BITS;
}

static uint32_t stall_flags(const capture_t *c)
{
    return ((1u << c->sm_read) | (1u << c->sm_time)) << PIO_FDEBUG_RXSTALL_LSB;
}

static void start_dma(capture_t *c)
{
    /* The readings: one channel that never needs re-arming. */
    dma_channel_config r = dma_channel_get_default_config((uint)c->dma_read);
    channel_config_set_read_increment(&r, false);
    channel_config_set_write_increment(&r, true);
    channel_config_set_ring(&r, true, RING_BYTES_LOG2);
    channel_config_set_dreq(&r, pio_get_dreq(c->pio, c->sm_read, false));
    channel_config_set_high_priority(&r, true);
    dma_channel_configure((uint)c->dma_read, &r, capture_readings,
                          &c->pio->rxf[c->sm_read],
                          dma_encode_endless_transfer_count(), true);

    /*
     * The times: take the signal word from its queue, then chain to a copy of
     * the timer, then wait for the next.
     */
    dma_channel_config w = dma_channel_get_default_config((uint)c->dma_take);
    channel_config_set_read_increment(&w, false);
    channel_config_set_write_increment(&w, false);
    channel_config_set_dreq(&w, pio_get_dreq(c->pio, c->sm_time, false));
    channel_config_set_chain_to(&w, (uint)c->dma_time);
    channel_config_set_high_priority(&w, true);

    dma_channel_config t = dma_channel_get_default_config((uint)c->dma_time);
    channel_config_set_read_increment(&t, false);
    channel_config_set_write_increment(&t, true);
    channel_config_set_ring(&t, true, RING_BYTES_LOG2);
    channel_config_set_chain_to(&t, (uint)c->dma_take);
    channel_config_set_high_priority(&t, true);

    dma_channel_configure((uint)c->dma_time, &t, capture_times,
                          &timer1_hw->timerawl, 1, false);
    dma_channel_configure((uint)c->dma_take, &w, &signal_word,
                          &c->pio->rxf[c->sm_time], 1, true);
}

void capture_start(capture_t *c)
{
    capture_stop(c);

    pio_sm_config r = capture_program_get_default_config(c->offset_read);
    sm_config_set_in_pins(&r, c->pin_base);
    sm_config_set_in_shift(&r, true, true, 32);   /* autopush */
    sm_config_set_out_shift(&r, true, false, 32); /* right, no autopull */
    sm_config_set_fifo_join(&r, PIO_FIFO_JOIN_RX);
    pio_sm_init(c->pio, c->sm_read, c->offset_read, &r);

    pio_sm_config t = capture_time_program_get_default_config(c->offset_time);
    sm_config_set_fifo_join(&t, PIO_FIFO_JOIN_RX);
    pio_sm_init(c->pio, c->sm_time, c->offset_time, &t);

    pio_interrupt_clear(c->pio, PULSE_IRQ);
    c->pio->fdebug = stall_flags(c);
    start_dma(c);

    /* The time machine first, so that it cannot miss the first signal. */
    pio_sm_set_enabled(c->pio, c->sm_time, true);
    pio_sm_set_enabled(c->pio, c->sm_read, true);
}

void capture_pause(capture_t *c)
{
    pio_set_sm_mask_enabled(c->pio, (1u << c->sm_read) | (1u << c->sm_time),
                            false);
}

void capture_stop(capture_t *c)
{
    capture_pause(c);
    busy_wait_us(2); /* let a copy in progress finish */

    /* Disable all before aborting, so that none restarts another. */
    const int channels[] = {c->dma_read, c->dma_take, c->dma_time};
    for (int i = 0; i < 3; i++)
        hw_clear_bits(&dma_hw->ch[channels[i]].al1_ctrl,
                      DMA_CH0_CTRL_TRIG_EN_BITS);
    for (int i = 0; i < 3; i++)
        dma_channel_abort((uint)channels[i]);
}

bool capture_stalled(const capture_t *c)
{
    return c->pio->fdebug & stall_flags(c);
}
