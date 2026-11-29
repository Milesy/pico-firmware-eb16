#include <stdio.h>

#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "pico/stdlib.h"

#include "sysclock.h"

/* The frequency counter's tolerance: 0.5 %. */
#define SLACK_KHZ (SYSCLOCK_HZ / 1000u / 200u)

void sysclock_set(void)
{
    /* On failure the old clock stays, and sysclock_report() refuses. */
    set_sys_clock_khz(SYSCLOCK_HZ / 1000u, false);
}

bool sysclock_report(void)
{
    uint32_t configured = clock_get_hz(clk_sys);
    uint32_t measured =
        frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_SYS);
    uint32_t want = SYSCLOCK_HZ / 1000u;
    bool ok = configured == SYSCLOCK_HZ && measured >= want - SLACK_KHZ &&
              measured <= want + SLACK_KHZ;

    printf("# clock configured_hz=%lu measured_khz=%lu vreg_select=%d "
           "(default %d) %s\n",
           (unsigned long)configured, (unsigned long)measured,
           (int)vreg_get_voltage(), (int)VREG_VOLTAGE_DEFAULT,
           ok ? "ok" : "WRONG: recording refused");
    return ok;
}
