/*
 * Decides from register readings whether a recorder input pin is safe.
 * Hardware-free, so that unsafe readings can be tested without ever
 * mis-setting a real pin.
 */
#ifndef EB16_PINS_CHECK_H
#define EB16_PINS_CHECK_H

#include <stdbool.h>
#include <stdint.h>

/* The GPIOs wired to J4. */
#define PINS_FIRST 2
#define PINS_LAST 21
#define PINS_COUNT (PINS_LAST - PINS_FIRST + 1)

/* RP2350 register fields; pins.c checks them against the SDK's definitions. */
#define PINS_PAD_PDE (1u << 2)
#define PINS_PAD_PUE (1u << 3)
#define PINS_PAD_SCHMITT (1u << 1)
#define PINS_PAD_IE (1u << 6)
#define PINS_PAD_OD (1u << 7)
#define PINS_PAD_ISO (1u << 8)
#define PINS_STATUS_OETOPAD (1u << 13)
#define PINS_CTRL_FUNCSEL 0x1fu
#define PINS_FUNCSEL_SIO 5u

typedef struct {
    uint32_t pad;    /* PADS_BANK0 GPIOn */
    uint32_t ctrl;   /* IO_BANK0 GPIOn_CTRL */
    uint32_t status; /* IO_BANK0 GPIOn_STATUS */
    bool sio_oe;     /* the pin's bit in SIO GPIO_OE */
} pin_regs_t;

#define PIN_BAD_OUTPUT 0x01u  /* output enabled */
#define PIN_BAD_NO_OD 0x02u   /* pad output-disable block not set */
#define PIN_BAD_PULL_UP 0x04u /* both pulls together are the bus keeper */
#define PIN_BAD_PULL_DOWN 0x08u
#define PIN_BAD_NO_INPUT 0x10u
#define PIN_BAD_ISOLATED 0x20u
#define PIN_BAD_FUNCTION 0x40u
#define PIN_BAD_KINDS 7

static const char *const pin_bad_names[PIN_BAD_KINDS] = {
    "output-enabled", "output-disable-clear", "pull-up", "pull-down",
    "input-disabled", "isolated",             "function-not-sio",
};

/* Returns 0 for a safe pin, otherwise the PIN_BAD_* bits that apply. */
static inline unsigned pins_check_one(const pin_regs_t *r)
{
    unsigned bad = 0;

    if (r->sio_oe || (r->status & PINS_STATUS_OETOPAD))
        bad |= PIN_BAD_OUTPUT;
    if (!(r->pad & PINS_PAD_OD))
        bad |= PIN_BAD_NO_OD;
    if (r->pad & PINS_PAD_PUE)
        bad |= PIN_BAD_PULL_UP;
    if (r->pad & PINS_PAD_PDE)
        bad |= PIN_BAD_PULL_DOWN;
    if (!(r->pad & PINS_PAD_IE))
        bad |= PIN_BAD_NO_INPUT;
    if (r->pad & PINS_PAD_ISO)
        bad |= PIN_BAD_ISOLATED;
    if ((r->ctrl & PINS_CTRL_FUNCSEL) != PINS_FUNCSEL_SIO)
        bad |= PIN_BAD_FUNCTION;
    return bad;
}

/*
 * Checks all the pins. bad[i] is filled in for GPIO PINS_FIRST + i. Returns
 * true only if every pin is safe.
 */
static inline bool pins_check_all(const pin_regs_t regs[PINS_COUNT],
                                  unsigned bad[PINS_COUNT])
{
    bool ok = true;

    for (int i = 0; i < PINS_COUNT; i++) {
        bad[i] = pins_check_one(&regs[i]);
        if (bad[i])
            ok = false;
    }
    return ok;
}

#endif
