#include "hardware/structs/busctrl.h"
#include "hardware/structs/timer.h"
#include "hardware/timer.h"

#include "capture.h"
#include "capture.pio.h"

#define RING_BYTES_LOG2 (CAPTURE_SLOTS_LOG2 + 2)

/* DMA's address wrap needs each ring aligned to its own size. */
static volatile uint32_t ring_words[CAPTURE_SLOTS]
    __attribute__((aligned(1u << RING_BYTES_LOG2)));
static volatile uint32_t ring_times[CAPTURE_SLOTS]
    __attribute__((aligned(1u << RING_BYTES_LOG2)));

void capture_init(capture_t *c, PIO pio, uint pin_base)
{
    c->pio = pio;
    c->pin_base = pin_base;
    c->sm = (uint)pio_claim_unused_sm(pio, true);
    c->offset = pio_add_program(pio, &capture_program);
    c->dma_word = dma_claim_unused_channel(true);
    c->dma_time = dma_claim_unused_channel(true);
    capture_ring_init(&c->ring, ring_words, ring_times, CAPTURE_SLOTS);

    /* TIMER1 counts system clock cycles instead of microseconds. */
    timer1_hw->source = TIMER_SOURCE_CLK_SYS_BITS;

    /* A late copy of the timer distorts a time: DMA goes first on the bus. */
    busctrl_hw->priority =
        BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;
}

static void configure_dma(capture_t *c)
{
    /* One word from PIO, then on to the time channel. */
    dma_channel_config w = dma_channel_get_default_config((uint)c->dma_word);
    channel_config_set_transfer_data_size(&w, DMA_SIZE_32);
    channel_config_set_read_increment(&w, false);
    channel_config_set_write_increment(&w, true);
    channel_config_set_ring(&w, true, RING_BYTES_LOG2);
    channel_config_set_dreq(&w, pio_get_dreq(c->pio, c->sm, false));
    channel_config_set_chain_to(&w, (uint)c->dma_time);
    channel_config_set_high_priority(&w, true);

    /* One reading of the timer, then back to waiting for a word. */
    dma_channel_config t = dma_channel_get_default_config((uint)c->dma_time);
    channel_config_set_transfer_data_size(&t, DMA_SIZE_32);
    channel_config_set_read_increment(&t, false);
    channel_config_set_write_increment(&t, true);
    channel_config_set_ring(&t, true, RING_BYTES_LOG2);
    channel_config_set_chain_to(&t, (uint)c->dma_word);
    channel_config_set_high_priority(&t, true);

    dma_channel_configure((uint)c->dma_time, &t, ring_times,
                          &timer1_hw->timerawl, 1, false);
    dma_channel_configure((uint)c->dma_word, &w, ring_words,
                          &c->pio->rxf[c->sm], 1, true);
}

void capture_start(capture_t *c, bool with_dma)
{
    capture_stop(c);
    capture_ring_init(&c->ring, ring_words, ring_times, CAPTURE_SLOTS);

    pio_sm_config s = capture_program_get_default_config(c->offset);
    sm_config_set_in_pins(&s, c->pin_base);
    sm_config_set_in_shift(&s, false, false, 32); /* left, no autopush */
    sm_config_set_out_shift(&s, true, false, 32); /* right, no autopull */
    sm_config_set_fifo_join(&s, PIO_FIFO_JOIN_RX);
    pio_sm_init(c->pio, c->sm, c->offset, &s);

    /* x: control levels that cannot match, so the first read is reported. */
    pio_sm_exec(c->pio, c->sm, pio_encode_mov_not(pio_x, pio_null));
    c->pio->fdebug = 1u << (PIO_FDEBUG_RXSTALL_LSB + c->sm);

    if (with_dma)
        configure_dma(c);
    pio_sm_set_enabled(c->pio, c->sm, true);
}

void capture_stop(capture_t *c)
{
    pio_sm_set_enabled(c->pio, c->sm, false);

    /* Let a pair in progress finish. */
    busy_wait_us(2);

    /* Disable both before aborting, so that neither restarts the other. */
    hw_clear_bits(&dma_hw->ch[c->dma_word].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_clear_bits(&dma_hw->ch[c->dma_time].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort((uint)c->dma_word);
    dma_channel_abort((uint)c->dma_time);
}

bool capture_queue_overflowed(const capture_t *c)
{
    return c->pio->fdebug & (1u << (PIO_FDEBUG_RXSTALL_LSB + c->sm));
}
