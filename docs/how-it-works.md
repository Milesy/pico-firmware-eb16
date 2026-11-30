# How the EB16 recorder works

This explains the inside of the firmware, and how it differs from the
[sigrok-pico](https://github.com/pico-coder/sigrok-pico) logic analyser
firmware that was used on the same Pico to study the bus first. To wire, build
and run the recorder, see the [README](../README.md).

- [In one minute](#in-one-minute)
- [Compared with sigrok-pico](#compared-with-sigrok-pico)
- [The hardware at work](#the-hardware-at-work)
- [Capturing a pulse](#capturing-a-pulse)
- [From readings to entries](#from-readings-to-entries)
- [Strobes that straddle two pulses](#strobes-that-straddle-two-pulses)
- [Knowing that nothing was lost](#knowing-that-nothing-was-lost)
- [Time](#time)
- [Getting entries to the laptop](#getting-entries-to-the-laptop)
- [Only listening](#only-listening)
- [Which to use](#which-to-use)

## In one minute

The sampler's CPU bus is busy all the time, but only a tiny part of it is meant
for the EB16: the moments when the select line **/FXCS** is low. The recorder
lets the Pico's hardware wait for those moments, reads all the signals only
while they last, and turns each read or write strobe into one line of text:

```
 SEQ  TICKS       R/W  A1  DATA
 3    376573370    W    1  0101        write the register address 0x101
 4    376573510    W    0  0d05        write 0x0D05 to it
 5    376573576    R    1  0d05  +     read with A1 = 1, same /FXCS pulse
```

(Three lines from a real boot recording, spaced out and annotated. A tick is
1/150,000,000 s.)

It is a **purpose-built recorder for one bus**. A logic analyser records what
the wires did. This records what the sampler asked the effects board to do.

## Compared with sigrok-pico

> **What this comparison is based on.** The source of the RP2350 port
> [c1570/sigrok-rp2350](https://github.com/c1570/sigrok-rp2350) at commit
> `69f2ca9`. The analyser image actually flashed to this project's Pico is a
> different build from the ones in that repository, and its exact source has not
> been identified. Statements below about sigrok-pico describe that source; its
> own figures were not re-measured here.

No sigrok-pico code is used in the recorder. The basic idea of a PIO state
machine reading pins at a fixed rate, with DMA storing the readings, is common
to both. The difference is **when** it reads and **what happens next**.

![Continuous sampling against sampling gated by /FXCS](images/sampling.svg)

### The two pipelines

**sigrok-pico:** sample everything, always; ship the samples.

```mermaid
flowchart LR
    A[Pins] -->|"every sample tick"| B["PIO: one instruction,<br/>in pins, N"]
    B --> C["DMA: two buffer halves,<br/>each starting the other"]
    C --> D["Core 0: run-length<br/>encode a full half"]
    D -->|USB| E["PC: sigrok / PulseView<br/>triggers and decodes"]
```

**EB16 recorder:** wait for /FXCS, read only the pulse, ship the accesses.

```mermaid
flowchart LR
    A[Pins] -->|"only while /FXCS is low"| B["PIO: wait, then read<br/>every 40 ns"]
    B --> C["DMA: readings ring<br/>and pulse-time ring"]
    C --> D["Core 1: find strobes,<br/>reject noise"]
    D --> F["Entry buffer"]
    F --> G["Core 0: one text<br/>line per access"]
    G -->|USB| E["PC: save, then<br/>check"]
```

### Why that matters for a whole boot

Take the reference boot recording: about 58.6 s from the bus coming alive to
the end of the recording, with 41,673 /FXCS pulses in it. /FXCS was low for
**under 0.1%** of that time.

| | Sampling 20 signals at 12 MHz | EB16 recorder |
|---|---|---|
| Data produced inside the Pico | 4 bytes × 12 million = **48 MB/s** | nothing while /FXCS is high |
| Over those 58.6 s | about **2.8 GB** before compression | 41,868 entries, about **1.1 MB** of text |
| What has to cross USB | the samples | the accesses |

sigrok-pico can hold a short capture entirely in memory: with the 440,000-byte
buffer in that source, about 110,000 samples of 20 signals, or **about 9 ms** at
12 MHz. Longer captures are streamed while sampling. Its run-length encoding
shrinks quiet signals well, but D0 to D15 and A1 are the CPU's shared bus and
change constantly. Its own notes put USB throughput at a few hundred kilobytes
a second in their test.

It could, and did, cover a long stretch of boot on **just the control lines**,
which change far less. That capture is where this project's first timing figures
came from. It could not also hold the data.

### Feature by feature

| | sigrok-pico (source above) | EB16 recorder |
|---|---|---|
| Purpose | any signals, any protocol | one bus, one question |
| PIO program | a single `in pins, N`, paced by the clock divider | waits for /FXCS, reads, counts, gives up on long pulses |
| When pins are read | every sample tick | only while /FXCS is low |
| Sample rate | selectable | fixed: one reading per 40 ns (25 MHz) |
| System clock | 120 MHz base | the rated 150 MHz |
| Time of a sample | its position in the stream | one hardware time stamp per pulse, plus position within it |
| DMA | two halves chained to each other | one endless channel into a ring, plus a chained pair for times |
| Falling behind | aborts the capture and tells the host | detects it and marks the recording incomplete |
| Work on the Pico | compress and send samples | decode strobes, reject noise, count, send entries |
| Cross-check | a byte count at the end, to check the transfer | that capture missed nothing: three separate PIO counters |
| Triggers | in software on the PC | /FXCS itself is the trigger, in hardware, every time |
| Activity while /FXCS is high | **seen** | **never seen** |
| Output | samples, for sigrok to decode | decoded accesses in a text file |
| PC software | sigrok-cli or PulseView | two small Python tools |

## The hardware at work

```mermaid
flowchart TB
    bus["J4 socket, 5 V<br/>/FXCS /IOWR /IORD A1 D0..D15"] --> gpio["GPIO 2..21<br/>inputs only"]

    subgraph pio0["PIO block 0: capture"]
        smr["SM 'capture'<br/>reads pins"]
        smt["SM 'capture_time'<br/>signals each pulse"]
        smr -- "IRQ at each /FXCS fall" --> smt
    end

    subgraph pio2["PIO block 2: independent counters"]
        c1["/FXCS falls"]
        c2["write strobes"]
        c3["read strobes"]
    end

    gpio --> smr
    gpio --> c1 & c2 & c3

    smr -- "DMA" --> rr[("readings ring<br/>8,192 words")]
    smt -- "DMA pair copies<br/>TIMER1" --> tr[("pulse-time ring<br/>8,192 words")]

    rr --> core1["Core 1<br/>decoder, in RAM,<br/>interrupts off"]
    tr --> core1
    core1 --> er[("entry buffer<br/>32,768 entries")]
    er --> core0["Core 0<br/>commands and output"]
    c1 & c2 & c3 --> core0
    core0 <-- "USB serial" --> laptop["Laptop"]
```

The two capture rings take 64 KB and the entry buffer 384 KB of the chip's
520 KB of RAM. The board's 8 MB of PSRAM and its wireless chip are not used.
DMA and core 1 are given priority on the chip's internal bus.

## Capturing a pulse

### One reading, one word

GPIO 2 to 21 are wired in an order chosen so that a single 32-bit read holds a
whole snapshot of the bus, with no bit shuffling:

```
 bit   0       1       2       3    4 ........................ 19
     +-------+-------+-------+----+------------------------------+
     | /FXCS | /IOWR | /IORD | A1 | D0 ..................... D15 |
     +-------+-------+-------+----+------------------------------+
 GPIO  2       3       4       5    6 ........................ 21
```

So the reading `0x0000000a` means /FXCS low, /IOWR high, /IORD low, A1 high and
data `0x0000`: a read with A1 = 1 is in progress.

### The capture state machine

This is the whole of [`capture.pio`](../firmware/src/capture.pio). It runs with
no help from either core.

```mermaid
stateDiagram-v2
    direction TB
    [*] --> Resync
    Resync: Wait for /FXCS high
    Armed: Wait for /FXCS to fall
    Stamp: Signal the time-stamp machine
    Sample: Read all pins, every 40 ns

    Resync --> Armed
    Armed --> Stamp: /FXCS falls
    Stamp --> Sample
    Sample --> Sample: /FXCS still low
    Sample --> Armed: a reading shows /FXCS high (closes the pulse)
    Sample --> Resync: 64 readings and still low (too long)
```

Two details do a lot of work:

- **The 64-reading limit.** With the sampler off, every line reads low. Without
  a limit, /FXCS "low" would fill memory for ever. With it, one pulse is cut
  off after about 2.5 µs and nothing more is read until /FXCS goes high.
- **Waiting for high first.** If /FXCS is already low when recording starts,
  nothing is read until it has been high.

A PIO program can only count to 32 with the instruction used here, so the
sampling loop is written out twice. That makes the 33rd reading come 7 clock
cycles after the 32nd instead of 6. The decoder allows for it.

### One time stamp per pulse

The readings say what happened inside a pulse, and each one's position says when
within it. All that is missing is when the pulse **started**. The hardware takes
that without involving a core:

```mermaid
sequenceDiagram
    participant R as PIO capture
    participant T as PIO capture_time
    participant D1 as DMA "take"
    participant D2 as DMA "time"
    participant M as pulse-time ring

    Note over R: /FXCS falls
    R->>T: raise PIO interrupt flag
    T->>D1: push a word (requests DMA)
    D1->>D1: take the word and discard it
    D1->>D2: chain: start the next channel
    D2->>M: copy TIMER1's count
    D2->>D1: chain back: wait for the next pulse
    R->>R: meanwhile, reading every 40 ns
```

The pushed word's only job is to pace the DMA. What gets stored is the timer.

Earlier designs tried to time-stamp **every change** on the control lines. On
the Pico, those copies queued behind one another when changes came close
together, and times were off by up to 233 ns. Once per pulse, they have time to
finish.

## From readings to entries

Here is one real pulse from the sampler, and the two entries that come out of
it:

![One real pulse holding a write and a read, and its two entries](images/pulse.svg)

Core 1 walks through each pulse's readings with the rules in
[`pulse.h`](../firmware/src/pulse.h):

```mermaid
flowchart TD
    start(["a whole pulse and its<br/>time have arrived"]) --> long{"64 readings with<br/>/FXCS low?"}
    long -- yes --> rl["count 'long'<br/>no entries from this pulse"]
    long -- no --> each["follow each strobe<br/>through the readings"]
    each --> mine{"carried over from<br/>the previous pulse?"}
    mine -- yes --> ign["ignore until it<br/>has been high"]
    mine -- no --> both{"/IOWR and /IORD<br/>low together?"}
    both -- yes --> ov["count one 'overlap'<br/>no entry for it"]
    both -- no --> len{"seen in at least<br/>2 readings?"}
    len -- no --> br["count 'brief'<br/>(or leave it for the next pulse<br/>if it has only just begun)"]
    len -- yes --> ent["entry:<br/>time of its first reading<br/>A1 and data from its last"]
```

Why the data comes from the **last** reading with the strobe and /FXCS both low:
that is the moment closest to the strobe's rising edge, with the bus still
settled. The reading after it may already show the next thing.

A strobe shorter than 40 ns can be seen at most once, so it is rejected. One
longer than about 87 ns is always seen twice. Real strobes are about 250 ns.

The decoder is plain C with no hardware calls, so the same code is tested on the
laptop, including with raw readings saved from the sampler.

## Strobes that straddle two pulses

/IOWR and /IORD do not wait politely for /FXCS. A strobe can fall slightly
**before** /FXCS does, so a strobe already low in the first reading has to count.
But then a strobe that is still low as one pulse ends could be counted twice. So
the decoder remembers, from one pulse to the next, which strobes have **already
been had**. Those are "carried", and ignored until they go high.

| As a pulse ends, a strobe is... | Meaning | Next pulse |
|---|---|---|
| low in the last reading with /FXCS low, and still low in the closing reading | this pulse has had it | ignores it |
| only first seen low, or only just begun, as /FXCS rose | it is early for the next pulse | records it |
| low during a "pulse" with no reading with /FXCS low | nothing new was had | keeps whatever was already carried |

Getting that wrong was the one serious bug found on real hardware. During boot,
/FXCS sometimes **bounces** as it falls:

![The /FXCS bounce, the first rule that lost the write, and the rule now](images/bounce.svg)

The first version lost 17 and 25 data writes in two boots, while reporting both
recordings as complete. The separate hardware counters disagreed with the
decoder by exactly that number, which is what they are there to show. The
readings from those moments are now tests.

One limit remains: if a carried strobe rises and falls again while /FXCS is
high, the recorder cannot see that, and treats it as the same strobe.

## Knowing that nothing was lost

A recording with holes that looks whole would be worse than none. Loss is
checked at each stage:

| Where it could go wrong | How it is noticed |
|---|---|
| PIO has a word to store and its queue is full | the chip's hardware "stall" flag, for each capture state machine |
| DMA laps the decoder in either ring | a marker word is overwritten (below) |
| Readings and time stamps get out of step | one ring has work and the other none for over 1 ms |
| The entry buffer fills (laptop too slow) | each dropped entry is counted, and leaves a gap in `SEQ` |
| The decoder misses or merges a strobe | the independent counters differ (a warning, not a verdict) |

The first four make the recording **incomplete**.

### The marker in the ring

DMA writes round and round and never waits. The decoder leaves a marker in the
slot just behind where it is reading:

```
 normal:      DMA is ahead, filling free slots

     [ free ][ free ][ MARK ][ new ][ new ][ new ][ free ][ free ]
                       ^      ^                    ^
                       |      decoder reads here   DMA writes here
                       marker

 overrun:     to reach anything not yet read, DMA must first cross the marker

     [ new  ][ new  ][ ???? ][ ??? ][ new ][ new ][ new  ][ new  ]
                       ^
                       marker gone  =>  data lost, say so
```

The decoder writes the new marker **before** checking the old one. If the old one
is still whole, DMA had not passed it when the new one went in. In the readings
ring the marker is `0xffffffff`, which the pins cannot produce: some of its bits
belong to GPIOs that always read 0 here. A time stamp can be any value, so in
that ring an overrun could be missed 1 time in 2³².

### A second opinion in hardware

Three more state machines, in a different PIO block, count /FXCS falls, and the
write and read strobes that go with them. They share the pins with capture and
nothing else: no DMA, no rings, no decoder. Each status line shows both sets of
figures side by side:

```
 pulses=41673  writes=41679  reads=189      <- decoder
 pio_pulses=41673  pio_writes=41679  pio_reads=189      <- counters
```

They can legitimately differ for activity too brief or unusual for one side to
see, so a difference is a warning to look into. The
[README](../README.md#recording) lists the differences seen so far.

### What it can sustain

Without end, the decoder manages about 3.8 million readings a second, or roughly
290,000 ordinary pulses a second (inferred from bench backlogs, not measured
directly). The sampler's boot comes near that only for a few milliseconds, which
the ring absorbs. The highest backlogs seen in boot recordings on the sampler
were between 755 and 1,502 of the 8,192 slots. Faster traffic overruns the ring,
and that is detected.

## Time

- TIMER1 is set to count system clock cycles, so a tick is 1/150,000,000 s
  (6.7 ns). Its 32-bit count wraps about every 28.6 s, and the firmware extends
  it, including through long quiet spells.
- An entry's time is its pulse's time stamp plus the position of the first
  reading with its strobe low. A strobe already low when /FXCS fell is timed
  from the fall.
- The time stamp is taken a little after /FXCS falls. That delay matters for
  absolute time, but not for the interval between two entries.
- Ticks start at zero when recording is armed. Because capture sees nothing
  while /FXCS is high, core 1 separately watches the three control lines for the
  moment the **bus comes alive**: all three high for 1 ms. Subtract that to get
  time since about power-on.

## Getting entries to the laptop

Each waiting entry is packed into 12 bytes:

```
  bytes  0..3          4..7        8..9      10..11
       +-------------+-----------+---------+----------------------------+
       | ticks 0..31 | sequence  |  data   | ticks 32..44 | 3 flag bits |
       +-------------+-----------+---------+----------------------------+
                                             flags: read, A1, same pulse
```

Core 1 only puts entries in and core 0 only takes them out. Core 1 **never
waits**: if the buffer is full, the entry is dropped and counted. A slow laptop
can therefore cost entries, which is reported, but cannot disturb capture
timing.

```mermaid
sequenceDiagram
    participant L as record.py
    participant P as Pico, core 0
    participant S as Sampler

    L->>P: start
    P-->>L: header, pin report, clock report
    Note over P: any unsafe pin or wrong clock: refused
    P-->>L: armed
    Note over L,S: now switch the sampler on
    S->>P: bus traffic
    P-->>L: bus-alive event, then entries
    P-->>L: status line with counts, each second
    L->>P: stop (Ctrl-C)
    P-->>L: remaining entries, diagnostics, end summary
    L->>L: judge it, append complete=1 or 0
```

The stream is the file format: plain text that can be read by eye. See
[`session.h`](../firmware/src/session.h) for each line. `verify.py` then pairs
addresses with data and checks the idle traffic against values measured
independently.

## Only listening

J4's data lines are the sampler CPU's own bus. A Pico pin that drove one could
stop the sampler working, so the recorder does not rely on any single setting.
For each of GPIO 2 to 21, [`pins.c`](../firmware/src/pins.c) does this before
anything else in `main()`:

```
   anything that might ask to drive the pin
                    |
          [1] output enable off              (SIO)
                    |
          [2] output enable forced off       (GPIO override)
                    |
          [3] output disabled at the pad     (holds even if something asks)
                    |
                 the pin  ----- pull-up off, pull-down off ----->  J4
                    |
              input enabled  ---> PIO and cores only read
```

The registers are then read back and checked, at every start of a recording. If
any pin fails, the recorder refuses to record. PIO can read pins without taking
them over, so capture and the counters change no pin settings. Serial output on
the UART pins is disabled and no wireless code is built in.

The sigrok-pico source also makes its channels inputs, which is the normal and
reasonable thing for a logic analyser. It does so with the SDK's
`gpio_init_mask()` and sets the direction to input. It does not add the pad-level
output block, and it does not change the pulls, which leaves the chip's
reset default, a weak pull-down, on.

These protections are software. The electrical condition still applies: the
GPIOs tolerate 5 V only **while the Pico is powered**, so follow the
[power order](../README.md#power-order). Between reset and `main()` the chip's
reset settings apply, which the firmware cannot change.

## Which to use

| You want to... | Use |
|---|---|
| record what the sampler asks of the EB16, over a whole boot or longer | **the recorder** |
| know that a recording has no known losses | **the recorder** |
| see signals while /FXCS is high | **the analyser** |
| see signals other than these 20, or analogue levels | **the analyser** |
| check exact edge timing, or see ringing, over a short window at a higher sample rate | **the analyser**, within its limits |
| check the recorder against something that shares none of its code | **the analyser** |

The recorder's specialisation is also its blind spot: it can only ever show what
it was built to look for. Its first timing assumptions came from the analyser,
and a faster independent capture is still the way to question them.

Both run on the same Pico and the same wiring. Switching between them means
flashing the other UF2, [with the sampler off](../README.md#flashing).

## Going further

- The socket it listens to, pin by pin: [the J4 port](j4-port.md)
- What the recorder must do: [`openspec/specs/`](../openspec/specs/)
- Why it is built this way, and what failed first:
  [design record](../openspec/changes/archive/2026-11-30-eb16-bus-recorder/design.md)
  (a record of the time it was written)
- The measured limits: [README](../README.md#what-it-can-and-cannot-see)
- The figures are drawn by
  [`images/make_figures.py`](images/make_figures.py)
