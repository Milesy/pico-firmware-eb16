/* The EB16 bus recorder. It only listens: see pins.c. */
#include <stdio.h>

#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include "pins.h"
#include "session.h"

/* The wiring to J4: GPIO 2 is /FXCS, then /IOWR, /IORD, A1 and D0..D15. */
#define CAPTURE_BASE PINS_FIRST

#define ENTRY_CAPACITY 32768u

static ring_slot_t slots[ENTRY_CAPACITY];
static capture_t capture;
static counters_t counters;
static session_t session;

int main(void)
{
    /* First, before anything else: GPIO 2..21 become safe inputs. */
    pins_make_safe();

    stdio_init_all();
    stdio_set_translate_crlf(&stdio_usb, false);
    capture_init(&capture, pio0, CAPTURE_BASE);
    counters_init(&counters, pio2, CAPTURE_BASE);
    session_init(&session, &capture, &counters, slots, ENTRY_CAPACITY);

    for (;;) {
        const char *unknown = session_poll(&session);
        if (unknown)
            printf("# refused: unknown command\n");
    }
}
