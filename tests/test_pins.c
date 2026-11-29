/* The pin safety check, given made-up register readings. */
#include "../firmware/src/pins_check.h"
#include "test.h"

static const pin_regs_t good = {
    .pad = PINS_PAD_OD | PINS_PAD_IE | PINS_PAD_SCHMITT | (1u << 4),
    .ctrl = PINS_FUNCSEL_SIO | (2u << 14),
    .status = 0,
    .sio_oe = false,
};

/* One unsafe pin, at every position, must be refused and named. */
static void refused(const char *name, pin_regs_t wrong, unsigned want)
{
    test_name = name;
    for (int at = 0; at < PINS_COUNT; at++) {
        pin_regs_t regs[PINS_COUNT];
        unsigned bad[PINS_COUNT];
        for (int i = 0; i < PINS_COUNT; i++)
            regs[i] = good;
        regs[at] = wrong;
        CHECK(!pins_check_all(regs, bad));
        for (int i = 0; i < PINS_COUNT; i++)
            CHECK_EQ(bad[i], i == at ? want : 0);
    }
}

int main(void)
{
    pin_regs_t regs[PINS_COUNT], r;
    unsigned bad[PINS_COUNT];

    test_name = "all pins safe";
    for (int i = 0; i < PINS_COUNT; i++)
        regs[i] = good;
    CHECK(pins_check_all(regs, bad));
    CHECK_EQ(PINS_COUNT, 20);

    r = good, r.sio_oe = true;
    refused("SIO output enable", r, PIN_BAD_OUTPUT);
    r = good, r.status = PINS_STATUS_OETOPAD;
    refused("output enable from a peripheral", r, PIN_BAD_OUTPUT);
    r = good, r.pad &= ~PINS_PAD_OD;
    refused("no output-disable block", r, PIN_BAD_NO_OD);
    r = good, r.pad |= PINS_PAD_PUE;
    refused("pull-up", r, PIN_BAD_PULL_UP);
    r = good, r.pad |= PINS_PAD_PDE;
    refused("pull-down", r, PIN_BAD_PULL_DOWN);
    r = good, r.pad |= PINS_PAD_PUE | PINS_PAD_PDE;
    refused("bus keeper", r, PIN_BAD_PULL_UP | PIN_BAD_PULL_DOWN);
    r = good, r.pad &= ~PINS_PAD_IE;
    refused("input disabled", r, PIN_BAD_NO_INPUT);
    r = good, r.pad |= PINS_PAD_ISO;
    refused("isolated", r, PIN_BAD_ISOLATED);
    r = good, r.ctrl = 6; /* handed to a PIO block */
    refused("wrong function", r, PIN_BAD_FUNCTION);
    r = (pin_regs_t){.pad = 0x116, .ctrl = 0x1f};
    refused("reset state", r,
            PIN_BAD_NO_OD | PIN_BAD_PULL_DOWN | PIN_BAD_NO_INPUT |
                PIN_BAD_ISOLATED | PIN_BAD_FUNCTION);

    return test_report();
}
