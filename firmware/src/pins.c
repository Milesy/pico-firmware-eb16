/*
 * The only code that configures GPIO 2..21. They are inputs and are never
 * driven: do not pass them to gpio_init(), gpio_set_function() or
 * pio_gpio_init(), which clear the pad's output-disable bit. PIO can read
 * them without any of those.
 */
#include <stdio.h>

#include "hardware/structs/io_bank0.h"
#include "hardware/structs/pads_bank0.h"
#include "hardware/structs/sio.h"
#include "pico/platform.h"

#include "pins.h"

_Static_assert(PINS_PAD_PDE == PADS_BANK0_GPIO0_PDE_BITS, "PDE");
_Static_assert(PINS_PAD_PUE == PADS_BANK0_GPIO0_PUE_BITS, "PUE");
_Static_assert(PINS_PAD_SCHMITT == PADS_BANK0_GPIO0_SCHMITT_BITS, "SCHMITT");
_Static_assert(PINS_PAD_IE == PADS_BANK0_GPIO0_IE_BITS, "IE");
_Static_assert(PINS_PAD_OD == PADS_BANK0_GPIO0_OD_BITS, "OD");
_Static_assert(PINS_PAD_ISO == PADS_BANK0_GPIO0_ISO_BITS, "ISO");
_Static_assert(PINS_STATUS_OETOPAD == IO_BANK0_GPIO0_STATUS_OETOPAD_BITS,
               "OETOPAD");
_Static_assert(PINS_CTRL_FUNCSEL == IO_BANK0_GPIO0_CTRL_FUNCSEL_BITS,
               "FUNCSEL");
_Static_assert(PINS_FUNCSEL_SIO == GPIO_FUNC_SIO, "SIO");

#define PINS_MASK (((1u << PINS_COUNT) - 1u) << PINS_FIRST)

void pins_make_safe(void)
{
    sio_hw->gpio_oe_clr = PINS_MASK;

    for (int pin = PINS_FIRST; pin <= PINS_LAST; pin++) {
        /*
         * While still isolated: block the output at the pad and turn both
         * pulls off.
         */
        hw_write_masked(&pads_bank0_hw->io[pin],
                        PADS_BANK0_GPIO0_OD_BITS | PADS_BANK0_GPIO0_SCHMITT_BITS,
                        PADS_BANK0_GPIO0_OD_BITS | PADS_BANK0_GPIO0_SCHMITT_BITS |
                            PADS_BANK0_GPIO0_PUE_BITS |
                            PADS_BANK0_GPIO0_PDE_BITS);
        /* SIO, with the output enable also forced off here. */
        io_bank0_hw->io[pin].ctrl =
            (GPIO_FUNC_SIO << IO_BANK0_GPIO0_CTRL_FUNCSEL_LSB) |
            (IO_BANK0_GPIO0_CTRL_OEOVER_VALUE_DISABLE
             << IO_BANK0_GPIO0_CTRL_OEOVER_LSB);
        hw_set_bits(&pads_bank0_hw->io[pin], PADS_BANK0_GPIO0_IE_BITS);
        hw_clear_bits(&pads_bank0_hw->io[pin], PADS_BANK0_GPIO0_ISO_BITS);
    }
}

bool pins_report(void)
{
    pin_regs_t regs[PINS_COUNT];
    unsigned bad[PINS_COUNT];

    for (int i = 0; i < PINS_COUNT; i++) {
        int pin = PINS_FIRST + i;
        regs[i].pad = pads_bank0_hw->io[pin];
        regs[i].ctrl = io_bank0_hw->io[pin].ctrl;
        regs[i].status = io_bank0_hw->io[pin].status;
        regs[i].sio_oe = (sio_hw->gpio_oe >> pin) & 1u;
    }
    bool ok = pins_check_all(regs, bad);

    for (int i = 0; i < PINS_COUNT; i++) {
        printf("# pin gp%d pad=0x%03lx oe=%d %s", PINS_FIRST + i,
               (unsigned long)regs[i].pad,
               regs[i].sio_oe || (regs[i].status & PINS_STATUS_OETOPAD),
               bad[i] ? "UNSAFE" : "ok");
        for (int k = 0; k < PIN_BAD_KINDS; k++)
            if (bad[i] & (1u << k))
                printf(" %s", pin_bad_names[k]);
        printf("\n");
    }
    printf("# pins %s\n", ok ? "safe" : "UNSAFE: recording refused");
    return ok;
}
