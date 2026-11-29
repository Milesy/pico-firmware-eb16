/*
 * Decodes capture while it runs: takes each pulse's readings and time as they
 * arrive, puts entries in the entry ring, watches for the bus coming alive and
 * detects anything lost on the way. recorder_run() is for core 1.
 */
#ifndef EB16_RECORDER_H
#define EB16_RECORDER_H

#include "alive.h"
#include "capture.h"
#include "pulse.h"
#include "reader.h"
#include "ring.h"
#include "timebase.h"

/* Reasons captured data was lost. Any makes the recording incomplete. */
#define LOST_READ_QUEUE 0x01u /* the reading state machine stalled */
#define LOST_TIME_QUEUE 0x02u /* the pulse-time state machine stalled */
#define LOST_READ_RING 0x04u  /* the readings ring was overrun */
#define LOST_TIME_RING 0x08u  /* the pulse-time ring was overrun */
#define LOST_PAIRING 0x10u    /* readings and pulse times do not agree */

/*
 * Diagnostics: the raw readings round a pulse that gave no strobe, or that had
 * one ignored as carried over. Only the first DIAG_RECORDS are kept.
 */
#ifndef DIAG_RECORDS
#define DIAG_RECORDS 96 /* the bench build, short of RAM, keeps fewer */
#endif
#define DIAG_READINGS 20 /* from the start of the pulse */
#define DIAG_BEFORE 4    /* the last readings of the pulse before */

typedef struct {
    uint64_t ticks, before_ticks; /* this pulse's /FXCS fall, and the last's */
    uint32_t pulse;               /* counted from 0 */
    uint32_t length;              /* readings the pulse took */
    uint32_t carried;             /* strobe bits carried into it */
    uint32_t before[DIAG_BEFORE]; /* the last is the closing reading */
    uint32_t readings[DIAG_READINGS];
} diag_t;

typedef struct {
    capture_t *capture;
    ring_t *entries;

    /* Private to recorder_run(). */
    reader_t readings, times;
    pulse_state_t pulses;
    timebase_t clock;
    uint64_t start; /* entry times count from here */
    uint32_t tail[DIAG_BEFORE]; /* the last pulse's last readings */
    uint64_t tail_ticks;
    diag_t diag[DIAG_RECORDS];
    uint32_t suspicious; /* pulses that qualified, kept or not */
    alive_t alive;  /* alive.at is on the timer's count, not from start */

    /* Shared between the cores. */
    volatile uint32_t lost;         /* LOST_* */
    volatile uint32_t most_waiting; /* readings: the highest backlog */
    volatile bool hold;             /* test builds: stop taking anything */
    volatile bool stop;             /* finish what has arrived and return */
    volatile bool running, done;
} recorder_t;

/*
 * Starts capture from empty, on the calling core. Then run recorder_run() on
 * the other. `entries` must have been initialised.
 */
void recorder_start(recorder_t *r, capture_t *capture, ring_t *entries);

/* The decoding loop. Runs from RAM with interrupts off, until r->stop. */
void recorder_run(recorder_t *r);

#endif
