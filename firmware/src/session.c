#include <stdio.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "pins.h"
#include "session.h"
#include "sysclock.h"

#define STATUS_US 1000000u
/* Entries sent before looking at the input again. */
#define ENTRIES_PER_POLL 256

static session_t *running_session; /* for core 1 */

static void core1_main(void)
{
    recorder_run(&running_session->recorder);
    for (;;)
        __wfe();
}

void session_init(session_t *s, capture_t *capture, counters_t *counters,
                  ring_slot_t *slots, uint32_t capacity)
{
    memset(s, 0, sizeof *s);
    s->capture = capture;
    s->counters = counters;
    s->slots = slots;
    s->capacity = capacity;
}

static void send_entry(const entry_t *e)
{
    printf("%lu %llu %c %u %04x%s\n", (unsigned long)e->seq,
           (unsigned long long)e->ticks, e->flags & ENTRY_READ ? 'R' : 'W',
           e->flags & ENTRY_A1 ? 1 : 0, e->data,
           e->flags & ENTRY_SAME_PULSE ? " +" : "");
}

/* Sends up to `limit` entries. Output waits for the laptop; see CMakeLists. */
static void send_entries(session_t *s, int limit)
{
    entry_t e;

    while (limit-- && ring_pop(&s->entries, &e))
        send_entry(&e);
}

typedef struct {
    pulse_counts_t n;
    counter_values_t pio;
    bool settled;
} snapshot_t;

static bool same_counts(counter_values_t a, counter_values_t b)
{
    return a.pulses == b.pulses && a.writes == b.writes && a.reads == b.reads;
}

/*
 * The decoder's counts and the independent ones, taken in a quiet moment if
 * one comes: nothing counted over longer than a pulse, and nothing waiting to
 * be decoded.
 */
static snapshot_t take_snapshot(const session_t *s)
{
    const recorder_t *r = &s->recorder;
    snapshot_t snap = {0};

    for (int attempt = 0; attempt < 200 && !snap.settled; attempt++) {
        counter_values_t before = counters_read(s->counters);
        busy_wait_us(5);
        bool idle = capture_readings_next(s->capture) ==
                    *(const volatile uint32_t *)&r->readings.at;
        snap.n = *(const volatile pulse_counts_t *)&r->pulses.n;
        snap.pio = counters_read(s->counters);
        snap.settled = idle && same_counts(before, snap.pio);
    }
    return snap;
}

/*
 * The time now, from arming. The decoder moves the base on from the other core,
 * and reading its 64 bits takes two steps: read until two readings agree.
 */
static uint64_t ticks_now(const recorder_t *r)
{
    const volatile uint64_t *base = &r->clock.base;
    timebase_t clock = {.base = *base};

    while (clock.base != *base)
        clock.base = *base;
    return timebase_at(&clock, timer1_hw->timerawl) - r->start;
}

static void send_counts(session_t *s, const char *what, snapshot_t snap)
{
    recorder_t *r = &s->recorder;
    const pulse_counts_t *n = &snap.n;

    printf("# %s settled=%d ticks=%llu pulses=%lu writes=%lu reads=%lu "
           "entries=%lu nostrobe=%lu long=%lu overlap=%lu brief=%lu "
           "dropped=%lu lost=0x%02lx most_waiting=%lu pio_pulses=%lu "
           "pio_writes=%lu pio_reads=%lu",
           what, snap.settled,
           (unsigned long long)ticks_now(r),
           (unsigned long)n->pulses, (unsigned long)n->writes,
           (unsigned long)n->reads, (unsigned long)n->entries,
           (unsigned long)n->rej_nostrobe, (unsigned long)n->rej_long,
           (unsigned long)n->rej_overlap, (unsigned long)n->rej_brief,
           (unsigned long)__atomic_load_n(&s->entries.dropped,
                                          __ATOMIC_RELAXED),
           (unsigned long)r->lost, (unsigned long)r->most_waiting,
           (unsigned long)snap.pio.pulses, (unsigned long)snap.pio.writes,
           (unsigned long)snap.pio.reads);
    if (__atomic_load_n(&r->alive.state, __ATOMIC_ACQUIRE) != ALIVE_NO)
        printf(" alive_ticks=%llu already_on=%d",
               (unsigned long long)(r->alive.at - r->start),
               r->alive.state == ALIVE_ALREADY_ON);
    printf("\n");
}

static void send_events(session_t *s)
{
    recorder_t *r = &s->recorder;

    if (!s->said_alive &&
        __atomic_load_n(&r->alive.state, __ATOMIC_ACQUIRE) != ALIVE_NO) {
        s->said_alive = true;
        printf("# event alive ticks=%llu already_on=%d\n",
               (unsigned long long)(r->alive.at - r->start),
               r->alive.state == ALIVE_ALREADY_ON);
    }
    if (r->lost != s->said_lost) {
        s->said_lost = r->lost;
        printf("# event lost=0x%02lx\n", (unsigned long)s->said_lost);
    }
}

static void start(session_t *s)
{
    if (s->recording) {
        printf("# refused: already recording\n");
        return;
    }
    printf("# eb16 recording version=%s tick_hz=%u entry_capacity=%lu\n",
           EB16_VERSION, SYSCLOCK_HZ, (unsigned long)s->capacity);
    /* Checked before every recording. */
    bool pins = pins_report();
    bool clock = sysclock_report();
    if (!pins || !clock) {
        printf("# refused: unsafe pins or wrong clock\n");
        return;
    }

    /* Everything starts from empty and from zero. */
    multicore_reset_core1();
    ring_init(&s->entries, s->slots, s->capacity);
    s->said_lost = 0;
    s->said_alive = false;
    counters_start(s->counters);
    recorder_start(&s->recorder, s->capture, &s->entries);
    running_session = s;
    multicore_launch_core1(core1_main);
    while (!s->recorder.running)
        tight_loop_contents();
    s->recording = true;
    s->next_status_us = time_us_64() + STATUS_US;
    printf("# armed\n");
}

/* The raw readings kept round suspicious pulses; the laptop tools skip them. */
static void send_diagnostics(const recorder_t *r)
{
    uint32_t kept = r->suspicious < DIAG_RECORDS ? r->suspicious : DIAG_RECORDS;

    printf("# diag suspicious=%lu kept=%lu\n", (unsigned long)r->suspicious,
           (unsigned long)kept);
    for (uint32_t i = 0; i < kept; i++) {
        const diag_t *d = &r->diag[i];

        printf("# diag pulse=%lu at=%llu previous_at=%llu length=%lu "
               "carried=0x%lx before",
               (unsigned long)d->pulse, (unsigned long long)d->ticks,
               (unsigned long long)d->before_ticks, (unsigned long)d->length,
               (unsigned long)d->carried);
        for (int k = 0; k < DIAG_BEFORE; k++)
            printf(" %08lx", (unsigned long)d->before[k]);
        printf(" readings");
        for (uint32_t k = 0; k < DIAG_READINGS && k < d->length; k++)
            printf(" %08lx", (unsigned long)d->readings[k]);
        printf("\n");
    }
}

static void stop(session_t *s)
{
    if (!s->recording) {
        printf("# refused: not recording\n");
        return;
    }
    /* Freeze capture and the counts, then let the decoder finish. */
    capture_pause(s->capture);
    counters_stop(s->counters);
    s->recorder.stop = true;
    while (!s->recorder.done)
        tight_loop_contents();
    capture_stop(s->capture);
    send_entries(s, -1);
    send_events(s);
    send_diagnostics(&s->recorder);

    snapshot_t last = {.n = s->recorder.pulses.n,
                       .pio = counters_read(s->counters),
                       .settled = true};
    send_counts(s, "end", last);
    s->recording = false;
}

const char *session_poll(session_t *s)
{
    int c;

    while ((c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
        if (c != '\n' && c != '\r') {
            if (s->line_length < SESSION_LINE - 1)
                s->line[s->line_length++] = (char)c;
            continue;
        }
        if (!s->line_length)
            continue;
        s->line[s->line_length] = '\0';
        s->line_length = 0;
        if (strcmp(s->line, "start") == 0)
            start(s);
        else if (strcmp(s->line, "stop") == 0)
            stop(s);
        else
            return s->line;
    }

    if (s->recording) {
        send_entries(s, ENTRIES_PER_POLL);
        send_events(s);
        if (time_us_64() >= s->next_status_us) {
            s->next_status_us += STATUS_US;
            send_counts(s, "status", take_snapshot(s));
        }
    }
    return NULL;
}
