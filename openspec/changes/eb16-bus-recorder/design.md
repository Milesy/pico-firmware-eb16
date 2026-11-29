# Design

## Context

See proposal.md - Why. Wiring, safety rules and measured bus behaviour come from the project configuration; the requirements are in `specs/`.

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

Other devices make /IOWR and /IORD far busier during boot than at idle. In the same capture, counting every change of /FXCS, /IOWR and /IORD (minimum figures, at this resolution):

- the peak is about 2.5 million changes per second, for at least 10 ms, and about 1.2 million per second over the busiest 100 ms, some 8.47 s after the lines come up;
- only 2.9% of all changes have /FXCS low before or after them.

A first version polled the pins from core 1 and ran recognition inside that loop. On the Pico at 150 MHz, generating signals on spare pins while USB was busy, the longest gap between samples was 0.46 to 1.73 us depending on the path, against a 50 ns limit. Of 8,000 pulses and 12,000 entries sent, about 3,975 and 1,525 were recorded. The same signals 20 times slower, with thresholds scaled, gave all 12,000 entries and exact counts, so speed was the failure. The gaps include profiling code whose cost was not measured separately.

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

### 200 MHz system clock
All builds run the system clock at 200 MHz, set just after the pins are made safe, at the default core voltage. A build that cannot set it does not record. The recording gives the tick rate, and times are converted using the actual rate.

At 150 MHz the capture prototype recorded all 2,700,400 generated changes in order with the right previous D2 and D3, and detected both forced overflows. Its timing failed: time differences were off by up to 233 ns against a limit then of 50 ns. Changes generated 8 cycles apart were stamped 12 to 13 cycles apart, and the lag grew until a longer gap; the pattern was the same with core 1's bus load off. This points to the chained DMA pair taking about 12 cycles a change, an inference from those times rather than a direct measurement.

At 200 MHz the longest read interval is 35 ns. Capture was again exact in three runs of 2,700,400 changes, and both overflows were detected. Time differences were off by 115 to 125 ns, still missing the limit then of 75 ns. DMA still took about 12 cycles a change, and the lag built over the six closely spaced changes in the test; the earlier estimate of about 65 ns had not allowed for all of them. Without the group of changes 50 ns apart, two diagnostic runs gave 80 and 70 ns, so dropping it would not have met that limit reliably.

The tight limit served only the rule for how early a strobe may fall before /FXCS. With that rule replaced (see Recognition), the limit is 150 ns. This was chosen after seeing these results; it stays within the 200 ns the Timestamps requirement allows between two entries.

200 MHz is understood to be above the RP2350's rated 150 MHz; this has not been checked against its datasheet. Passing bench tests would not make it a supported speed or show that it works at all temperatures or on other boards. Using it in the finished recorder accepts that. If the board is unreliable at the default voltage, the work stops; the voltage is not raised without revisiting this decision.

- Pacing a second DMA channel for the time from a second PIO state machine: a DMA request follows the data or space in that state machine's own queue, so a channel that reads the timer would never empty it, and requests are expected to stop once it fills. This is a reading of the RP2040 datasheet (section 2.5.3.2), not tested, and the RP2350 text was not checked. Having that state machine supply the time itself was not found to fit its registers and cycle budget.
- Staying at 150 MHz: the 233 ns measured there exceeds the 200 ns timestamp requirement, and could make a real strobe look too brief.

### PIO captures control-line changes
One PIO state machine reads all the pins in one instruction, over and over, and compares /FXCS, /IOWR and /IORD with the previous read. When they differ it pushes one 32-bit word holding the new control levels and A1 and D0..D15 from the **previous** read. That previous read is the last one before the change, so when a strobe ends it supplies the values seen while the strobe was low, which is what recognition needs. The first word after starting gives the initial levels. The inputs form one run from GPIO 2 (/FXCS, /IOWR, /IORD, A1, D0..D15), so no remapping is needed.

The longest interval between reads, just after a change, must be at most 50 ns. A loop of 7 cycles (35 ns at 200 MHz) does it. This is fixed by the instruction sequence and checked there. It also covers the 80 ns gap between strobes. PIO only reads the pins and needs no change to their function or pad settings.

- Polling from a core: measured too slow (see Context).
- Storing every read: at 25 million reads a second a core has about 6 cycles to examine each, which is too few.
- GPIO interrupts: latency is too long and variable for a 0.25 us strobe.

### DMA stores each word with a time
One DMA channel moves a word from PIO into a ring in RAM and chains to a second, which copies the raw count of a hardware timer set to count system clock cycles (5 ns) into a matching ring, then chains back. The 1 us system timer tick is too coarse, and a core's cycle counter cannot be read by DMA. Decoding extends the 32-bit count to 64 bits; while no words arrive it reads the timer often enough not to miss a wrap, about every 21 s. The file records ticks from arming plus the tick rate.

A time is taken when the second transfer runs, not when the pins were read. A constant delay cancels out, but a varying one does not. **The difference between any two recorded change times must be within 150 ns of the true difference.** This keeps entry timestamps within their 200 ns requirement and real strobes above the minimum width. DMA is given bus priority, and the prototype measures the spread, including changes about 50 ns apart.

Each ring holds 8,192 words, the most a DMA address wrap covers (32 KB).

### A core decodes the changes, with a short path for most
Core 1 takes words in order, rebuilds the previous and new samples, and passes them to recognition. Capture does not wait for it, so there is no deadline per change, only a rate and a limit on backlog.

Most changes have /FXCS high before and after. These need only the strobe fall times, in case /FXCS follows, plus bus-alive tracking until that is found, so they take a short path. Its results must be identical to full recognition, which the laptop tests compare. Targets on the Pico:

- at most 40 cycles for such a change;
- at most 400 cycles for any other.

Replaying the boot capture with these costs gives a worst backlog of about 1,400 changes; with every change at 260 cycles it is about 115,000. 40 cycles is a target until measured. The decoder records the highest backlog reached.

Core 1 runs from RAM with interrupts off. Time limits (the long pulse and bus-alive) are applied only once every earlier captured change has been handled: the decoder reads the timer first, then confirms that nothing is waiting.

### Lost changes are detected
Two things can lose changes before recognition. If PIO's input queue is full, its non-blocking push drops the word and sets a hardware stall flag. If DMA laps the decoder in the ring, it overwrites a marker that the decoder leaves in the slot behind its read position. Either one is reported and makes the recording incomplete. The prototype forces both to show that they are detected.

### Recognition is a pure function of sample changes
A small state machine with no hardware calls takes (previous sample, new sample, time) and produces entries, rejections and counts:

1. It arms only after seeing /FXCS high. Lines that are already low (sampler off) produce nothing. While /FXCS is high it remembers when each strobe seen to fall did so, and forgets it when that strobe rises.
2. A falling /FXCS starts a pulse. A strobe that is low in that sample joins the pulse with its own fall time if it was seen to fall, in that sample or while /FXCS was high. One already low in the previous pulse, or never seen to fall, is ignored until it has risen.
3. A strobe that joins the pulse, or falls within it, starts a candidate with its own timestamp, and is added to the write- or read-strobe count. It ends when the strobe rises, or when /FXCS rises with it still low. A1 and data come from the sample before that change.
4. If the other strobe is low at any time during a candidate, it becomes one overlap, which lasts until both are high. It produces no entry.
5. A candidate shorter than a minimum width is rejected as too brief. A duration is used because the number of reads per strobe varies.
6. Finished entries are held in a small buffer and committed when /FXCS rises, the second and later ones marked as sharing the pulse. The buffer covers as many strobes of minimum width as fit within the pulse limit.
7. If /FXCS stays low past about 2 us, the held entries are discarded, one "too long" pulse is counted and the machine waits for /FXCS high. The limit leaves room above the 0.83 us two-strobe pulse.

There is no limit on how long before /FXCS a joining strobe fell. In the boot capture, none of the 9,879 pulses with strobes showed one low in a sample before the first with /FXCS low; with samples 83 ns apart, shorter leads would not show. The rule therefore records strobes falling with or just before /FXCS without having to judge how long before.

- A lead limit (150 ns, then 175 ns) was dropped: telling leads apart needs more precise times than capture gives. What it guarded against was admitting an unrelated strobe, such as one stuck low. That can now be recorded if the pulse otherwise looks valid. Overlap and long-pulse rejection remain; at power-off /FXCS stays low, so that pulse is discarded as too long.

The minimum width is 80 ns. With up to 150 ns of timing error, no strobe length is certain to be rejected: a badly timed short glitch, most likely among closely spaced changes, could be accepted. Only a strobe longer than 230 ns is certain to pass, which leaves real strobes of about 250 ns just 20 ns clear in the worst allowed case. Errors measured so far are smaller (at most 125 ns). Recordings on the sampler are checked for unexpected brief rejections and extra entries.

The minimum width and pulse limit are named constants, to be confirmed against real pulses. Holding entries handles power transitions without a special "sampler is on" mode: a lone strobe falling early at power-off is followed by the other strobe or by the timeout. A normal-length pulse with one clean strobe at a transition is indistinguishable from a real access; the checks on real power cycles cover this.

Rejecting only the overlap, not its whole pulse, keeps clean strobes next to it. Emitting each entry as its strobe ends was rejected: it would let strobes from overlong pulses through and add work inside the shortest gap.

The same-pulse marker is stored because timestamps alone are not a reliable way to recover which entries shared a pulse, and that is needed to compare with the measured two-strobe counts.

The bus-alive time is the first moment /FXCS, /IOWR and /IORD have all stayed high for 1 ms. The time limit rejects chatter. At power-on the capture shows them all high for about 205 ms; once other devices are running, no quiet spell reaches 1 ms. So if any of the three is high at arming, the sampler is taken to be on already: the first all-high sample is used and marked "already on", because it is not a power-on time.

### Pin safety
For GPIO 2..21, first thing in `main`: output enable off, pad output-disable bit set (a hardware block that holds even if a peripheral asks to drive), pulls off, input enable on, isolation removed. The pad output-disable and pulls are set before input is enabled and isolation removed. The pins are then read back from the registers for the pin report and checked again at every arm. UART stdio is disabled. No wireless code is linked. The edge counters only read.

Between reset and `main` the chip's reset defaults apply (isolated, input disabled, weak pull-down). Firmware cannot change this; it is a very light load.

### Bench testing with J4 wired
Unplugging the breadboard wiring is impractical, so bench tests run with J4 connected and the sampler off. Every build, including test builds, makes GPIO 2..21 safe in the same way. Test builds generate signals only on GPIO 0, 1, 26, 27 and 28, which have nothing connected. Capture and the counters start at GPIO 26 instead of 2: GPIO 26, 27 and 28 carry /FXCS, /IOWR and /IORD, and because PIO's pin numbering wraps from 31 to 0, GPIO 0 and 1 are read as D2 and D3. This tests captured data as well as timing. GPIO 29, read as A1, and the J4 pins read as the other data bits are not driven, so those bits are not exercised. GPIO 26 to 28 are not 5 V tolerant, which is why they must stay unconnected. The safety check is tested on the laptop with fake register readings instead of mis-setting a real pin, which shows that bad readings are refused but not that a real faulty pad is detected.

### Independent pulse and strobe counts in PIO
Three PIO state machines, separate from the capture state machine, DMA and decoding, count /FXCS falling edges and the /IOWR and /IORD strobes that belong to pulses. Each strobe counter waits to see its strobe high and then fall. While the strobe stays low it watches /FXCS, and counts the strobe once if /FXCS is low at any point; it then waits for the strobe to rise. This is the recorder's membership rule, with no delay constant: a strobe that ends first, one already counted in an earlier pulse and one never seen to fall are left out.

Differences from the recorder can still come from edges closer together than a counter or capture can resolve, including a strobe rising just as /FXCS falls. Status messages carry these counts beside the decoder's own totals of pulses examined and write and read strobes seen, including rejected ones. The decoder counts these directly, because pulses can no longer be derived from entries plus rejections.

A pulse count alone cannot reveal two writes merged into one by a missed gap; the write count can. Very short glitches may be seen by a counter but not by capture, or the other way round, so a difference during power transitions is a warning to examine, while during idle the figures should match. A PWM counter was rejected because it can only count on odd-numbered GPIOs and /FXCS is on GPIO 2.

### RAM ring buffer between cores
A single-producer, single-consumer ring of fixed-size entries in SRAM, using as much as is practical (at least 32,768 entries, about 40 s of idle traffic if each pulse holds one strobe, and about three boots). When full, new entries are dropped and counted; the producer never waits. Sequence numbers are assigned before the drop decision, so a loss also shows as a gap. Entries are streamed as they arrive, so length is not limited by RAM and the 8 MB PSRAM is unnecessary.

### Line-based text over USB serial
The laptop sends `start` or `stop`. The recorder sends `#`-prefixed header, status (about once a second, including any lost changes and the highest capture backlog), event and end lines, and one line per entry: `seq ticks R|W a1 dddd`, followed by `+` when it shares a pulse with the previous entry. At about 800 entries/s and under 40 bytes each this is far within USB capacity, can be read by eye, and the received stream is the file format, with the tool adding a closing completeness line. Core 0 must wait for USB space rather than rely on a stdio layer that drops output after a timeout. A binary format would save bandwidth that is not needed.

USB is chosen over Wi-Fi because the cable already powers the Pico.

### Python laptop tools
`record` (needs pyserial) and `verify` (standard library only), with parsing and pairing in a shared module so tests need no hardware. The idle window defaults to the part of the recording from 15 s after bus-alive to the end, past the reads at about 8 s; options allow another start. Expected values are given as `address=value` options. Gap and interval limits are as in the spec; the 50 ms gap limit allows for the sampler's own scheduling jitter and still exposes sustained loss.

## Risks / Trade-offs

- [Bus contention delays the DMA copy of the timer, distorting times] → Give DMA bus priority; measure the spread in the prototype; stop and revise if it exceeds 150 ns.
- [200 MHz is unreliable on this board, or later under other conditions] → Require exact bench results at that speed and complete, verified recordings on the sampler; see the clock decision for what this cannot show.
- [Boot traffic is busier than the 83 ns capture shows] → Report the highest backlog and any lost change; the busy-bus test exceeds the measured peak; check both figures on a real boot.
- [Decoding falls behind during a long burst] → The 8,192-word ring absorbs bursts; overflow is detected and reported.
- [The independent counters share the input hardware with capture] → They are separate state machines with their own logic, but cannot reveal a fault common to the inputs; the comparison with the earlier boot figures is the outside check.
- [An unrelated strobe left low is recorded as an access] → Overlap and long-pulse rejection; check recordings for unexpected entries, unpaired data and count differences, including across power transitions.
- [Timing error lets a short glitch pass the minimum width, or makes a real strobe look brief] → Measure the error in the prototype; check brief rejections and entry counts on the sampler.
- [Ringing splits one strobe in two] → The minimum width rejects short fragments; compare entry and two-strobe pulse counts with the earlier measurements. The PIO counter may see the same ringing, so matching counts do not rule this out.
- [Matching idle values could hide occasional loss] → The idle check is joined by the PIO pulse and strobe counts, the zero-discard requirement and a comparison of boot read and two-strobe pulse counts with the earlier measurements.
- [Sampling skew between data and strobe] → All pins are read by one instruction, and data is stable through the write strobe.
- [Read data may be leftover bus values] → Recorded as seen; documented as not meaningful with no board fitted.
- [Idle values differ because sampler settings changed] → The failure output shows what was seen and expected values can be overridden. Confirm a changed value with an independent capture before accepting it.
- [Wiring mistake or powering in the wrong order damages the Pico or stops the sampler] → README states wiring and power order; the pin report is checked with the sampler off before it is ever switched on; flash with the sampler off.
- [Entering the bootloader with J4 connected] → Only with the sampler off, so no 5 V is present if power drops.

## Migration Plan

Flash the UF2 over BOOTSEL with the sampler off. To go back, flash the logic-analyser firmware the same way. Nothing on the sampler changes.

## Open Questions

None that changes the requirements. Whether PIO and DMA meet the timing and rate targets is settled by the prototype, the first remaining firmware task; if they do not, this design is revised before anything else is built. The measured timings are limited to 83 ns resolution, and the order of /FXCS and a strobe first seen in the same sample is unknown; the membership rule covers either order. A faster independent capture could narrow these limits, but is optional.
