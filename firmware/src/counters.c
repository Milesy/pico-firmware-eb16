#include "counters.h"
#include "counters.pio.h"

void counters_init(counters_t *c, PIO pio, uint pin_base)
{
    c->pio = pio;
    c->pin_base = pin_base;
    for (int i = 0; i < 3; i++)
        c->sm[i] = (uint)pio_claim_unused_sm(pio, true);
    c->offset_falls = pio_add_program(pio, &count_falls_program);
    c->offset_strobes = pio_add_program(pio, &count_strobes_program);
}

/* The pins are only read: their function and pad settings are left alone. */
void counters_start(counters_t *c)
{
    uint32_t mask = 0;

    for (int i = 0; i < 3; i++) {
        pio_sm_set_enabled(c->pio, c->sm[i], false);
        mask |= 1u << c->sm[i];
    }

    pio_sm_config f = count_falls_program_get_default_config(c->offset_falls);
    sm_config_set_in_pins(&f, c->pin_base);
    pio_sm_init(c->pio, c->sm[0], c->offset_falls, &f);

    for (int i = 1; i < 3; i++) {
        pio_sm_config s =
            count_strobes_program_get_default_config(c->offset_strobes);
        sm_config_set_in_pins(&s, c->pin_base + (uint)i);
        sm_config_set_in_pin_count(&s, 1);
        sm_config_set_jmp_pin(&s, c->pin_base);
        pio_sm_init(c->pio, c->sm[i], c->offset_strobes, &s);
    }

    for (int i = 0; i < 3; i++)
        pio_sm_exec(c->pio, c->sm[i], pio_encode_mov_not(pio_x, pio_null));
    pio_enable_sm_mask_in_sync(c->pio, mask);
}

void counters_stop(counters_t *c)
{
    for (int i = 0; i < 3; i++)
        pio_sm_set_enabled(c->pio, c->sm[i], false);
}

static uint32_t read_one(PIO pio, uint sm)
{
    pio_sm_exec(pio, sm, pio_encode_mov_not(pio_isr, pio_x));
    pio_sm_exec(pio, sm, pio_encode_push(false, false));
    return pio_sm_get_blocking(pio, sm);
}

counter_values_t counters_read(const counters_t *c)
{
    return (counter_values_t){read_one(c->pio, c->sm[0]),
                              read_one(c->pio, c->sm[1]),
                              read_one(c->pio, c->sm[2])};
}
