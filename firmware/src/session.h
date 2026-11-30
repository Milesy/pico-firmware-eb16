/*
 * The recorder as the laptop sees it, on core 0: the commands "start" and
 * "stop" over USB serial, and one line of text for each thing sent back.
 *
 *   # eb16 recording version=V tick_hz=N entry_capacity=N
 *   # pin ... / # pins safe / # clock ... ok
 *   # armed                      capture is running
 *   SEQ TICKS R|W A1 DDDD [+]    an entry; "+": same pulse as the one before.
 *                                TICKS count from arming, DDDD is hex
 *   # status COUNTS              about once a second
 *   # event alive ticks=N already_on=0|1
 *   # event lost=0xNN            captured data was lost (LOST_* bits)
 *   # diag ...                   before the end: raw readings round pulses
 *                                with no strobe or with one ignored as carried
 *   # end COUNTS                 the final summary
 *   # refused: REASON
 *
 * COUNTS is key=value pairs: settled, ticks, pulses, writes, reads, entries,
 * nostrobe, long, overlap, brief, dropped, lost, most_waiting, pio_pulses,
 * pio_writes, pio_reads, alive_ticks, already_on. The alive keys are there
 * only once the bus has come alive. settled=1 means the counts were taken
 * while nothing was happening, so that the two sides can be compared exactly.
 */
#ifndef EB16_SESSION_H
#define EB16_SESSION_H

#include <stdbool.h>

#include "counters.h"
#include "recorder.h"

#define EB16_VERSION "0.1.0"
#define SESSION_LINE 64

typedef struct {
    capture_t *capture;
    counters_t *counters;
    ring_slot_t *slots;
    uint32_t capacity; /* of the entry ring: a power of two */
    ring_t entries;
    recorder_t recorder;
    bool recording;
    uint32_t said_lost;
    bool said_alive;
    uint64_t next_status_us;
    char line[SESSION_LINE];
    unsigned line_length;
} session_t;

void session_init(session_t *s, capture_t *capture, counters_t *counters,
                  ring_slot_t *slots, uint32_t capacity);

/*
 * To be called continually. Handles input, sends what has been recorded and
 * the periodic status. Returns a command line it does not know, or NULL.
 */
const char *session_poll(session_t *s);

#endif
