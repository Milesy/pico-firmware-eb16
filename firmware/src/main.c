#include "pins.h"
#include "sysclock.h"

int main(void)
{
    /* First, before anything else: GPIO 2..21 become safe inputs. */
    pins_make_safe();
    sysclock_set();

    for (;;) {
    }
}
