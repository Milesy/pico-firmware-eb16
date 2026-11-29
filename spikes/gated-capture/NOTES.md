# Spike: capture only while /FXCS is low

An experiment, kept apart from the OpenSpec change `eb16-bus-recorder`, which
is paused: its design and tasks describe the earlier capture method. Nothing
here is finished recorder code.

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

None yet.
