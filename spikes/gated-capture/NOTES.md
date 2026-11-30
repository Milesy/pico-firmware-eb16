# Spike: capture only while /FXCS is low

> **Historical record.** The method was adopted. The recorder in `firmware/` is
> built on it; what it must do is in `openspec/specs/`, and the change that
> built it is archived under `openspec/changes/archive/`. The code here is the
> experiment, not the recorder. The text below the line was written at the time.
>
> Later work corrected two of its results:
>
> - **Alignment was not varied within a pulse.** Capture starts at each /FXCS
>   fall on the generator's own clock, so random quiet times between pulses did
>   not move strobes against the readings. The firmware's tests add jitter
>   inside pulses.
> - **The 113 ns timing figure** compared strobes leading /FXCS with when they
>   fell rather than with the /FXCS fall. Compared correctly, the same capture
>   in the firmware measured 33 ns.
>
> Its rule for a strobe "carried over from the previous pulse" also proved wrong
> on the sampler, where it lost data writes. See the archived design.

---

An experiment, kept apart from the OpenSpec change `eb16-bus-recorder`, which
was paused meanwhile: its design and tasks then described the earlier capture
method. Nothing here is finished recorder code.

## Question

Can PIO, reading the pins at a fixed rate only while /FXCS is low, record the
EB16 accesses correctly at the chip's rated 150 MHz, without filling up while
the sampler is off?

## Idea

- PIO waits for /FXCS to fall, then reads all the pins every 40 ns until it
  sees /FXCS high. One DMA channel stores the readings. Within a pulse, a
  reading's position gives its time.
- At each fall the sampling state machine signals a second one, which paces
  the copy of a timer count: one time per pulse.
- The number of readings per pulse is capped, so a long low period (sampler
  off) cannot fill the buffer.
- Other devices' traffic while /FXCS is high is never read.

The general fixed-rate method is the one sigrok-pico uses. No code is taken
from it.

## Pass checks (set before building)

Taken from what the recorder must do, not from what is convenient to measure.

| # | Check |
|---|---|
| 1 | System clock 150 MHz, configured and measured |
| 2 | /FXCS held low (as with the sampler off) gives no pulses however long it lasts, and capture works again afterwards |
| 3 | At least 1,000,000 generated pulses, with the generator's timing varied: every expected entry, with the right direction, D2/D3 value and same-pulse marker, and nothing extra. Includes write-then-read and two writes with 80 ns gaps; strobes falling with and 80 ns before /FXCS; /FXCS high for 0.25 us before a pulse; data changing at the instant a strobe ends; other devices' strobes while /FXCS is high |
| 4 | Strobes falling 250 ns and 1 us before /FXCS are recorded; strobes ending before /FXCS falls are not; a strobe carried over from the previous pulse is not recorded twice |
| 5 | Times between any two entries of a trial are within 0.2 us of those generated, for strobes leading /FXCS by 100 ns or less |
| 6 | No reading or pulse time is ever lost or mispaired: no PIO queue stall, and as many pulse times as pulses |
| 7 | An overlong pulse is reported as long and gives no entries |
| 8 | Processing handles at least 5,000,000 readings per second (30 cycles each). The boot capture's busiest millisecond produces about 3.9 million per second; its busiest 2 ms, 7,628 readings, fits in an 8,192-reading buffer |

**Stopping point:** one session. If a failure needs a change to the idea
itself, not just a bug fix, stop and review.

## Safety

As for the recorder: GPIO 2..21 are set up by `firmware/src/pins.c` and never
driven. The test build drives only GPIO 0, 1, 26, 27 and 28, which must have
nothing connected. J4 may stay wired, with the sampler off.

## Differences from the current spec, if this were adopted

Capture cannot see anything while /FXCS is high. So, known before testing:

- A strobe already low when /FXCS falls is timed from the start of the pulse,
  not from its own falling edge. In the boot capture no strobe was seen low
  before /FXCS, so at 83 ns resolution this would not matter for real
  traffic; for a strobe leading by a long time the timestamp would be late by
  the whole lead.
- "Carried over from the previous pulse" can only be inferred: a strobe low at
  the end of one pulse and at the start of the next is taken to be the same
  strobe, even if it rose and fell in between.
- "Never seen to fall" cannot be told apart from an early strobe, except for
  the first pulse.

## Results

On a Pico at 150 MHz, USB kept busy, signals generated on the spare pins.
**Seven checks passed. Check 8 failed, narrowly.**

| # | Result | |
|---|---|---|
| 1 | pass | Configured and measured at 150 MHz |
| 2 | pass | Lines low for 3 s: no readings and no pulse times, and none when they rose; the next pattern gave all 440 entries. /FXCS falling and staying low for 1 s: 64 readings, one pulse time |
| 3 | pass | 1,014,300 pulses; 1,012,000 entries expected and the same number got, none mismatched |
| 4 | pass | Part of the same trials: the early, ended-before and carried-over cases |
| 5 | pass | Worst spread between entry times 113 ns (limit 200) |
| 6 | pass | No queue stall; pulses and pulse times matched in every trial |
| 7 | pass | 2,300 overlong pulses reported long, with no entries from them |
| 8 | **FAIL** | 31.1 cycles per reading, about 4.8 million per second (limit 30, or 5 million) |

Known from the start, and seen: a strobe leading /FXCS by 1 us was stamped up
to 1,020 ns late.

The first full run already passed checks 1 to 7. Only the decoder was changed
afterwards, with the sampler-off test and all the trials run again each time:

| Decoder | Cycles per reading |
|---|---|
| As first built (-O2) | 38.9 |
| Skipping readings with unchanged control levels (-O2) | 31.0 |
| The same skip as a separate tight loop (-O2) | 32.9 |
| The first skip, built with -O3 (the code here) | 31.1 |

**About check 8.** The limit stays failed. For scale: the measured rate is
above the boot capture's busiest millisecond (about 3.9 million readings per
second), by less than the margin the check asked for, and that capture's
busiest 2 ms (7,628 readings) fits in the buffer. Those boot figures are
estimates from an 83 ns control-line capture. The cost was measured on the
test pattern, decoding after capture had finished, not on boot traffic with
capture, storage of entries and USB all running.

## Not covered by this spike

- Detection of the reading ring being overrun, and of loss under a reader that
  runs while capture does. The earlier prototype's marker method may serve.
- Wrapping of the pulse-time ring and extending the 32-bit time.
- The independent pulse and strobe counters, bus-alive time, same-pulse and
  rejection counts beyond those above, A1 and D4 to D15 (not driven), and
  brief or overlapping strobes.
- The sampler itself: all signals here were generated.

## Running it

Set `PICO_SDK_PATH`, then `cmake -S spikes/gated-capture -B build/spike` and
`cmake --build build/spike`. Over USB serial, `o` runs the sampler-off test
and `r` the trials. Sampler off; GPIO 0, 1, 26, 27 and 28 unconnected.
