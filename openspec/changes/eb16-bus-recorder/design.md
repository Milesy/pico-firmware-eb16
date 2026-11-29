# Design

## Context

See proposal.md - Why. There is no code yet. Wiring, safety rules and measured bus behaviour come from the project configuration; the requirements are in `specs/`.

The load is small apart from its timing. Idle is about 800 pulses/s. An earlier control-line-only capture counted 9,883 /FXCS pulses in about 18 s after power-on: 9,875 contained /IOWR and 189 /IORD (65 at about 1.14 s, 124 at about 8 s).

A strobe lasts about 0.25 us. A pulse holds one (0.42 us) or two (0.83 us): write then read, which accounts for 185 of the 189 boot reads with 0.17 to 0.25 us between the strobes, or two writes (30 cases). Treating a pulse as one cycle, or rejecting any pulse containing both strobes, would therefore lose most boot reads and their writes.

A 12 MHz control-line capture of a whole boot gives these timings. Each interval is only known to within 83 ns (one sample).

| Interval | Samples (pulses) |
|---|---|
| Gap between two writes in one pulse | 2 (26), 3 (4); mean about 0.18 us |
| Gap from write to read in one pulse | 2 (132), 3 (53) |
| /FXCS fall to first strobe first seen low | 0 (7667), 1 (2212) |
| Last strobe end to /FXCS rise | 1 (547), 2 (9302), 3 (30) |
| Shortest /FXCS high between pulses with strobes | 4 (0.25 to 0.42 us) |

Shorter high times, of 1 and 2 samples, occurred only among strobe-free glitches at power-on. A first strobe seen in the same sample as /FXCS may have fallen up to 83 ns before it. A gap of 2 samples may be little more than 83 ns, hence tests at 80 ns.

## Goals / Non-Goals

**Goals:**
- Timing that is easy to reason about, with a way to prove on hardware that nothing was missed.
- Strobe recognition that can be tested on the laptop without a Pico.

**Non-Goals:**
- Pairing or decoding on the Pico.
- Wi-Fi, PSRAM, flash storage or standalone operation.
- Laptop operating systems other than Linux being tested.

## Decisions

### C with the Pico SDK
Board `pimoroni_pico_plus2_w_rp2350`, built with CMake. MicroPython cannot meet the timing, and Arduino cores add a layer between the code and the pad settings that safety depends on.

### One core polls the pins
Core 1 does nothing but read all GPIOs in one register read, in a loop running from RAM with interrupts off and no flash access, no SDK calls that may block and no USB. Core 0 handles USB and commands.

The loop compares only the control lines (/FXCS, /IOWR, /IORD) with the previous sample, and calls recognition when they change or a low pulse passes its time limit. This includes changes while /FXCS is high, because a strobe's fall time is needed if /FXCS falls just after it. Other devices' strobes therefore add work. It keeps the previous sample, so when a strobe ends, that sample is the last one with the strobe low and supplies A1 and data. This keeps the common path to a few instructions.

Targets, checked during implementation:
- no more than 50 ns between samples on every path, with /FXCS high or low, including handling a strobe's fall or end;
- after /FXCS rises, committing the pulse's entries leaves the loop sampling again within 0.17 us. This is measured from /FXCS rising, not from the last strobe ending, which can be 0.25 us or more earlier. Against a shortest high time of at least 0.25 us it leaves 80 ns spare.

The first target also covers the 80 ns gap between strobes, with 30 ns spare.

50 ns is only 7.5 cycles at 150 MHz. This is tight and unproven, particularly on paths that read the time, so measure it before building on it.

- PIO sampling into DMA: capture is guaranteed by hardware, but needs variable-length framing, a bound for when /FXCS stays low with the sampler off, and a separate means of time-stamping. It is the fallback if polling misses the targets or the PIO counts disagree. The recognition code has no hardware calls, so it would be reused, fed with the sample changes.
- GPIO interrupts: latency is too long and variable for a 0.25 us strobe.

### Recognition is a pure function of sample changes
A small state machine with no hardware calls takes (previous sample, new sample, time) and produces entries, rejections and counts:

1. It arms only after seeing /FXCS high. Lines that are already low (sampler off) produce nothing. While /FXCS is high it remembers when each strobe that is low fell, and forgets it when that strobe rises.
2. A falling /FXCS starts a pulse. A strobe that is low in that sample and fell no more than the lead limit earlier joins the pulse with its own fall time. One that fell earlier is ignored until it has risen.
3. A strobe that joins the pulse, or falls within it, starts a candidate with its own timestamp, and is added to the write- or read-strobe count. It ends when the strobe rises, or when /FXCS rises with it still low. A1 and data come from the sample before that change.
4. If the other strobe is low at any time during a candidate, it becomes one overlap, which lasts until both are high. It produces no entry.
5. A candidate shorter than a minimum width is rejected as too brief. A duration is used because the number of samples per strobe depends on the loop path.
6. Finished entries are held in a small buffer and committed when /FXCS rises, the second and later ones marked as sharing the pulse. The buffer covers as many strobes of minimum width as fit within the pulse limit.
7. If /FXCS stays low past about 2 us, the held entries are discarded, one "too long" pulse is counted and the machine waits for /FXCS high. The limit leaves room above the 0.83 us two-strobe pulse.

The lead limit is 150 ns. With up to 50 ns of sampling uncertainty, this accepts every lead up to 100 ns and rejects every one from 200 ns, as the spec requires. Accepting any strobe still low, with no limit, was rejected because it would admit strobes unrelated to the pulse, for instance at power transitions.

The lead limit, minimum width and pulse limit are named constants, to be confirmed against real pulses. Holding entries handles power transitions without a special "sampler is on" mode: a lone strobe falling early at power-off is followed by the other strobe or by the timeout. A normal-length pulse with one clean strobe at a transition is indistinguishable from a real access; the checks on real power cycles cover this.

Rejecting only the overlap, not its whole pulse, keeps clean strobes next to it. Emitting each entry as its strobe ends was rejected: it would let strobes from overlong pulses through and add work inside the shortest gap.

The same-pulse marker is stored because timestamps alone are not a reliable way to recover which entries shared a pulse, and that is needed to compare with the measured two-strobe counts.

The bus-alive time is the first moment /FXCS, /IOWR and /IORD have all stayed high for 1 ms. The time limit rejects chatter. If recording is armed with the sampler already on, it is marked as such, because it is then not a power-on time.

### Time from the cycle counter
Core 1 reads its CPU cycle counter (6.7 ns per tick at 150 MHz) and extends it to 64 bits; it loops far more often than the roughly 28 s wrap. The system timer's 1 us step is too coarse for the 0.9 us spacing. The file records ticks from arming plus the tick rate, so no precision is lost to conversion.

### Pin safety
For GPIO 2..21, first thing in `main`: output enable off, pad output-disable bit set (a hardware block that holds even if a peripheral asks to drive), pulls off, input enable on, isolation removed. The pad output-disable and pulls are set before input is enabled and isolation removed. The pins are then read back from the registers for the pin report and checked again at every arm. UART stdio is disabled. No wireless code is linked. The edge counters only read.

Between reset and `main` the chip's reset defaults apply (isolated, input disabled, weak pull-down). Firmware cannot change this; it is a very light load.

### Bench testing with J4 wired
Unplugging the breadboard wiring is impractical, so bench tests run with J4 connected and the sampler off. Every build, including test builds, makes GPIO 2..21 safe in the same way. Test builds generate signals only on GPIO 22, 26 and 27, which have nothing connected, and point the sampler and counters at those. The safety check is tested on the laptop with fake register readings instead of mis-setting a real pin, which shows that bad readings are refused but not that a real faulty pad is detected.

### Independent pulse and strobe counts in PIO
Three PIO state machines, sharing nothing with core 1's loop, count /FXCS falling edges and the /IOWR and /IORD strobes that belong to pulses. Each strobe counter waits for its strobe to fall and checks 150 ns later, the lead limit, whether /FXCS is low. That includes strobes falling inside a pulse and those leading it.

This differs from the recorder's rule in known ways. A strobe falling less than 150 ns before /FXCS rises is missed by PIO, and a second strobe arriving during the 150 ns wait after a very short one can be missed too. Real strobes of about 250 ns, ending before /FXCS rises, avoid both. A strobe that is low for less than 150 ns while leading /FXCS may also be classed differently. Status messages carry these beside core 1's own totals of pulses examined and write and read strobes seen, including rejected ones. Core 1 counts these directly, because pulses can no longer be derived from entries plus rejections.

A pulse count alone cannot reveal two writes merged into one by a missed gap; the write count can. Very short glitches may be seen by PIO but not by polling, and a strobe leading /FXCS by close to the limit may be classed differently, so a difference during power transitions is a warning to examine, while during idle the figures should match. A PWM counter was rejected because it can only count on odd-numbered GPIOs and /FXCS is on GPIO 2.

### RAM ring buffer between cores
A single-producer, single-consumer ring of fixed-size entries in SRAM, using as much as is practical (at least 32,768 entries, about 40 s of idle traffic if each pulse holds one strobe, and about three boots). When full, new entries are dropped and counted; the producer never waits. Sequence numbers are assigned before the drop decision, so a loss also shows as a gap. Entries are streamed as they arrive, so length is not limited by RAM and the 8 MB PSRAM is unnecessary.

### Line-based text over USB serial
The laptop sends `start` or `stop`. The recorder sends `#`-prefixed header, status (about once a second), event and end lines, and one line per entry: `seq ticks R|W a1 dddd`, followed by `+` when it shares a pulse with the previous entry. At about 800 entries/s and under 40 bytes each this is far within USB capacity, can be read by eye, and the received stream is the file format, with the tool adding a closing completeness line. Core 0 must wait for USB space rather than rely on a stdio layer that drops output after a timeout. A binary format would save bandwidth that is not needed.

USB is chosen over Wi-Fi because the cable already powers the Pico.

### Python laptop tools
`record` (needs pyserial) and `verify` (standard library only), with parsing and pairing in a shared module so tests need no hardware. The idle window defaults to the part of the recording from 15 s after bus-alive to the end, past the reads at about 8 s; options allow another start. Expected values are given as `address=value` options. Gap and interval limits are as in the spec; the 50 ms gap limit allows for the sampler's own scheduling jitter and still exposes sustained loss.

## Risks / Trade-offs

- [Polling misses a strobe or a gap through bus contention between cores or a slow path] → Keep core 1's code and data in separate RAM banks where possible; compare with the PIO counts; fall back to PIO and DMA.
- [Ringing splits one strobe in two] → The minimum width rejects short fragments; compare entry and two-strobe pulse counts with the earlier measurements. The PIO counter may see the same ringing, so matching counts do not rule this out.
- [Matching idle values could hide occasional loss] → The idle check is joined by the PIO pulse and strobe counts, the zero-discard requirement and a comparison of boot read and two-strobe pulse counts with the earlier measurements.
- [Sampling skew between data and strobe] → All pins come from one register read, and data is stable through the write strobe.
- [Read data may be leftover bus values] → Recorded as seen; documented as not meaningful with no board fitted.
- [Idle values differ because sampler settings changed] → The failure output shows what was seen and expected values can be overridden. Confirm a changed value with an independent capture before accepting it.
- [Wiring mistake or powering in the wrong order damages the Pico or stops the sampler] → README states wiring and power order; the pin report is checked with the sampler off before it is ever switched on; flash with the sampler off.
- [Entering the bootloader with J4 connected] → Only with the sampler off, so no 5 V is present if power drops.

## Migration Plan

Flash the UF2 over BOOTSEL with the sampler off. To go back, flash the logic-analyser firmware the same way. Nothing on the sampler changes.

## Open Questions

None that affects the approach. The measured timings are limited to 83 ns resolution, and the order of /FXCS and a strobe first seen in the same sample is unknown; the lead allowance covers either order. A faster independent capture could narrow these limits, but is optional.
