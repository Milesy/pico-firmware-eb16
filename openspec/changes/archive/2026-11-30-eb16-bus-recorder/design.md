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

Earlier approaches, all tried on the Pico with signals generated on spare pins:

| Approach | Result |
|---|---|
| A core polling the pins and running recognition, 150 MHz | Gaps of 0.46 to 1.73 us between reads; most pulses missed |
| PIO capturing each change of the control lines, DMA copying it and then a timer count, 150 MHz | Capture exact; time differences off by up to 233 ns |
| The same at 200 MHz | Capture exact; off by 115 to 125 ns |

In the last two, DMA took about 12 cycles for each change and its time, and closely spaced changes fell behind. That is inferred from the times.

The method below was then tried as an experiment (`spikes/gated-capture/`, with its notes) at the rated 150 MHz, against checks written before it was built. From 1,014,300 generated pulses it produced exactly the 1,012,000 expected entries, nothing extra or lost; it captured nothing with the lines held low; entry times were within 113 ns of each other as generated; and no queue stalled. One check failed: decoding cost 31.1 cycles a reading against a limit of 30, about 4.8 million readings a second, measured after capture had finished. The experiment did not cover ring overruns, long recordings, brief or overlapping strobes, A1 and D4..D15, bus-alive, the independent counters, USB or the sampler.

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

### Rated 150 MHz system clock
All builds run at the SDK's default 150 MHz. 200 MHz, planned for the change-capture method, is dropped with it: this method meets its timing at the rated speed. The recording gives the tick rate.

### Capture only while /FXCS is low
A PIO state machine waits for /FXCS to fall and then reads all the pins every 6 cycles (40 ns) until a reading shows /FXCS high, which closes the pulse. One DMA channel, never re-armed, moves the readings into a ring in RAM. A reading's position gives its time within the pulse; the 33rd comes 7 cycles after the 32nd, because the loop is written out twice to count to 64. The inputs form one run from GPIO 2 (/FXCS, /IOWR, /IORD, A1, D0..D15), so a reading needs no remapping. PIO only reads the pins and needs no change to their function or pad settings.

After 64 readings with /FXCS low (about 2.56 us) the pulse is cut off with no closing reading, and nothing more is read until /FXCS has been high. The same wait at the start means lines already low give nothing. So the sampler being off cannot fill the buffer.

Other devices' strobes while /FXCS is high are never read, so their rate during boot costs nothing. This is also the method's limit: nothing that happens while /FXCS is high can be seen. The general fixed-rate approach is the one sigrok-pico uses; its code is not used, and it does not gate capture on a pin.

- The three earlier approaches: see Context.
- Reading at a fixed rate all the time: every reading would have to be examined by a core.
- Pacing a DMA copy of the timer from a state machine whose queue it does not read: requests are expected to stop once the queue fills (from the RP2040 datasheet, section 2.5.3.2; not tested).
- GPIO interrupts: latency is too long and variable for a 0.25 us strobe.

### One time for each pulse
At each /FXCS fall the sampling state machine raises a PIO interrupt flag. A second state machine waits for it and pushes a word, whose arrival paces a DMA channel that takes that word and chains to one copying the raw count of a hardware timer, set to count system clock cycles (6.7 ns), into a second ring. This uses a DMA request in the supported way: the channel it paces reads that queue. It happens once a pulse, so copies do not queue behind one another as they did when every change had one.

The pulse's time plus a reading's position gives each entry's time. Decoding extends the 32-bit count to 64 bits; while no pulses arrive it reads the timer often enough not to miss a wrap, about every 28 s. The file records ticks from arming plus the tick rate.

### A core decodes pulse by pulse
Core 1 runs from RAM with interrupts off, has bus priority along with DMA, takes each pulse's readings and time as they arrive, and puts entries in the entry ring. Readings whose control levels match the one before change nothing and are passed over quickly. Capture does not wait for decoding.

The load is far smaller than for change capture. In the boot capture the busiest millisecond holds about 3.9 million readings a second, the busiest 2 ms about 7,600 readings in 531 pulses, and the whole 18 s about 124,000. These are estimates from the 83 ns capture.

The speed requirement is on the complete recorder: 700 mixed pulses within 2 ms with nothing lost and at most three quarters of the reading ring (6,144) waiting. It replaces cycle limits for each reading or change. It is more lenient than the experiment's failed check, which stays failed.

**What the decoder can keep up.** Without end it manages about 3.8 million readings a second at about 13 readings a pulse, including the diagnostic work below; this is inferred from backlogs on the bench, not measured directly. Above that the reading ring fills: a continuous generated pattern at about 3.9 million overran it within a quarter of a second, and the overrun was reported. A pulse costs time of its own, so very short pulses such as bounces lower the rate in readings. The boot capture's busiest 2 ms is at about this rate, for that long only, and fits in the ring; over its busiest 100 ms the rate is about 0.1 million. Recordings on the sampler had highest backlogs of 755 and 1,502.

The limit was first half the ring (4,096). The complete recorder did not meet it, and it was relaxed after that failure. The test sends 700 pulses, half with two strobes, in under 1.84 ms, about 11,900 readings by estimate, against about 7,600 estimated for the boot capture's busiest 2 ms. Every entry was correct with nothing lost; the highest backlog was about 5,150 as first built and about 4,790 after fewer reads of the DMA positions and bus priority for core 1. A higher optimisation level made no real difference; a tight loop over unchanged readings (about 5,560) and counting strobes in one word (about 4,900) made it worse. At about 4,790, some 3,400 slots stayed free. The cost is less spare capacity. The sampler boot recordings keep the 4,096 limit, so that real traffic shows whether the margin is enough.

### Recognition of a pulse is a pure function of its readings
A decoder with no hardware calls takes a pulse's readings, and the strobe levels left at the end of the previous pulse, and produces entries, rejections and counts. It replaces the earlier state machine driven by line changes.

1. A strobe low in the first reading belongs to the pulse, unless it is carried from an earlier one; then it is ignored until a reading shows it high. A strobe is carried if it was low in a pulse's last reading with /FXCS low and is low in the closing reading. A pulse with no reading with /FXCS low carries nothing new and keeps what was carried while still low. Whether a carried strobe rose and fell in between cannot be seen. A strobe seen in too few readings as /FXCS rises, and still low, is neither counted nor carried: the next pulse may have it.
2. A strobe falling within the pulse belongs to it. Each belonging strobe is added to the write- or read-strobe count.
3. A strobe's A1 and data come from the last reading that had it and /FXCS low.
4. If both strobes are low in a reading, that is one overlap, lasting until both are high. It produces no entry.
5. A strobe seen in only one reading is rejected as too brief. So one shorter than 40 ns is not accepted and one longer than 80 ns is, or longer than about 87 ns where it spans the later 33rd reading, over 1.2 us into a pulse; between, either can happen. Real strobes are about 250 ns.
6. The second and later entries of a pulse are marked as sharing it. Entries are passed on when the closing reading arrives.
7. A pulse reaching 64 readings with /FXCS low is counted as too long and gives no entries. Strobes after that are not seen, so the recorder's counts can then differ from the independent ones.

An entry's time is that of the first reading with its strobe low, so a strobe already low in the first reading gets the time /FXCS fell. In the experiment a strobe leading by 1 us was stamped up to 1,020 ns late. In the boot capture, none of the 9,879 pulses with strobes showed one low in a sample before the first with /FXCS low; with samples 83 ns apart, shorter leads would not show.

**Found on the sampler.** The first rule carried any strobe that was low in the closing reading. In two boot recordings that lost 17 and 25 data writes, while reporting no captured data lost; the independent write count was higher by exactly that number, and an address followed by no data showed where. Diagnostic readings from the second showed the cause. The data write's strobe falls first, and /FXCS bounces as it falls: low, high again, usually before the first reading with it low, then low again about 80 ns after the first fall. That made a "pulse" of one closing reading with /IOWR low, and the real pulse's strobe was taken as carried. All 25 losses were this, or in one case the next strobe being already low as the address pulse closed. The earlier boot capture, at 83 ns resolution, had not shown either. Raw readings from those events are now laptop test cases. The independent counts exposed the fault; neither the completeness verdict nor the idle check did.

A bounce still counts as a pulse with no strobe, in the recorder and in the independent count.

With the fix, a third boot recording on the sampler had pulse, write and read counts equal to the independent ones, no address left without data, and 18 pulses with no strobe, each a bounce followed by its write 80 to 93 ns later. Leaving out the periodic idle writes, the accesses of its two boot bursts match those of the two earlier recordings except for exactly the data writes they lost (17 and 25), and one read value. Which accesses shared a pulse varied between boots: 2, 10 and 5 of the 189 reads had a pulse to themselves.

A strobe never seen to fall cannot be told from an early one. A strobe stuck low when recording starts can therefore be recorded, if its pulse otherwise looks valid. Overlap and long-pulse rejection still apply: at power-off /FXCS stays low, so that pulse is cut off as too long.

The same-pulse marker is stored because timestamps alone are not a reliable way to recover which entries shared a pulse, and that is needed to compare with the measured two-strobe counts.

### Bus-alive is watched by a core
Capture sees nothing while /FXCS is high, so before the first pulse a core watches the three control lines. The bus-alive time is the first moment they have all stayed high for 1 ms. The time limit rejects chatter. At power-on the boot capture shows them all high for about 205 ms; once other devices are running, no quiet spell reaches 1 ms. So if any of the three is high at arming, the sampler is taken to be on already: the first all-high observation is used and marked "already on", because it is not a power-on time. Traffic starts about a second later, so microsecond precision is ample.

### Lost data is detected
- If either state machine's queue is full when it has something to push, a hardware stall flag is set. A stalled sampling machine also distorts the times within its pulse, so this counts as loss.
- If DMA laps the decoder in either ring, readings or pulse times, it overwrites a marker the decoder leaves in the slot behind its read position. A reading could by chance equal a marker, so detection must not rest on a value alone that the pins can produce for long.

Any of these is reported and makes the recording incomplete. The pulses decoded and the pulse times taken must also agree. The reading ring holds 8,192 words, the most a DMA address wrap covers (32 KB). The pulse-time ring is the same size, more pulses than the reading ring can hold.

### Pin safety
For GPIO 2..21, first thing in `main`: output enable off, pad output-disable bit set (a hardware block that holds even if a peripheral asks to drive), pulls off, input enable on, isolation removed. The pad output-disable and pulls are set before input is enabled and isolation removed. The pins are then read back from the registers for the pin report and checked again at every arm. UART stdio is disabled. No wireless code is linked. The edge counters only read.

Between reset and `main` the chip's reset defaults apply (isolated, input disabled, weak pull-down). Firmware cannot change this; it is a very light load.

### Bench testing with J4 wired
Unplugging the breadboard wiring is impractical, so bench tests run with J4 connected and the sampler off. Every build, including test builds, makes GPIO 2..21 safe in the same way. Test builds generate signals only on GPIO 0, 1, 26, 27 and 28, which have nothing connected. Capture and the counters start at GPIO 26 instead of 2: GPIO 26, 27 and 28 carry /FXCS, /IOWR and /IORD, and because PIO's pin numbering wraps from 31 to 0, GPIO 0 and 1 are read as D2 and D3. This tests captured data as well as timing. GPIO 29, read as A1, and the J4 pins read as the other data bits are not driven, so those bits are not exercised. GPIO 26 to 28 are not 5 V tolerant, which is why they must stay unconnected. The safety check is tested on the laptop with fake register readings instead of mis-setting a real pin, which shows that bad readings are refused but not that a real faulty pad is detected.

### Independent pulse and strobe counts in PIO
Three PIO state machines, separate from the capture state machines, DMA and decoding, count /FXCS falling edges and the /IOWR and /IORD strobes that belong to pulses. Each strobe counter waits to see its strobe high and then fall. While the strobe stays low it watches /FXCS, and counts the strobe once if /FXCS is low at any point; it then waits for the strobe to rise. This is the recorder's membership rule, with no delay constant: a strobe that ends first, one already counted in an earlier pulse and one never seen to fall are left out.

Differences from the recorder can still come from edges closer together than a counter or capture can resolve, including a strobe rising just as /FXCS falls; from a strobe that rose and fell again between two pulses, which a counter counts and the recorder ignores; from a strobe already stuck low at the start, which the recorder may record and a counter cannot count; and from strobes late in an overlong pulse. Status messages carry these counts beside the decoder's own totals of pulses examined and write and read strobes seen, including rejected ones. The decoder counts these directly, because pulses can no longer be derived from entries plus rejections.

A pulse count alone cannot reveal two writes merged into one by a missed gap; the write count can. Very short glitches may be seen by a counter but not by capture, or the other way round, so a difference during power transitions is a warning to examine, while during idle the figures should match. A PWM counter was rejected because it can only count on odd-numbered GPIOs and /FXCS is on GPIO 2.

### RAM ring buffer between cores
A single-producer, single-consumer ring of fixed-size entries in SRAM, using as much as is practical (at least 32,768 entries, about 40 s of idle traffic if each pulse holds one strobe, and about three boots). When full, new entries are dropped and counted; the producer never waits. Sequence numbers are assigned before the drop decision, so a loss also shows as a gap. Entries are streamed as they arrive, so length is not limited by RAM and the 8 MB PSRAM is unnecessary. At 12 bytes each, 32,768 entries take 384 KB, and the two capture rings 64 KB, of the chip's 520 KB; whether the rest is enough for code, stacks and USB is confirmed when they are built together.

### Line-based text over USB serial
The laptop sends `start` or `stop`. The recorder sends `#`-prefixed header, status (about once a second, including any lost changes and the highest capture backlog), event and end lines, and one line per entry: `seq ticks R|W a1 dddd`, followed by `+` when it shares a pulse with the previous entry. At about 800 entries/s and under 40 bytes each this is far within USB capacity, can be read by eye, and the received stream is the file format, with the tool adding a closing completeness line. Core 0 must wait for USB space rather than rely on a stdio layer that drops output after a timeout. A binary format would save bandwidth that is not needed.

USB is chosen over Wi-Fi because the cable already powers the Pico.

### Python laptop tools
`record` (needs pyserial) and `verify` (standard library only), with parsing and pairing in a shared module so tests need no hardware. The idle window defaults to the part of the recording from 15 s after bus-alive to the end, past the reads at about 8 s; options allow another start. Expected values are given as `address=value` options. Gap and interval limits are as in the spec; the 50 ms gap limit allows for the sampler's own scheduling jitter and still exposes sustained loss.

## Risks / Trade-offs

- [A burst outpaces decoding] → Test the complete recorder above the boot capture's peak; report the largest backlog and any loss; check both on a real boot.
- [Boot traffic is denser than the 83 ns capture shows] → The same reports; an incomplete recording cannot pass.
- [A pulse time is paired with the wrong pulse] → Compare the number of pulses with the number of times; any difference counts as loss.
- [A real new strobe is taken for one carried over] → It is a recorder and independent count difference, which is warned about and examined.
- [The independent counters share the input hardware with capture] → They are separate state machines with their own logic, but cannot reveal a fault common to the inputs; the comparison with the earlier boot figures is the outside check.
- [An unrelated or stuck strobe left low is recorded as an access] → Overlap and long-pulse rejection; check recordings for unexpected entries, unpaired data and count differences, including across power transitions.
- [A glitch seen in two readings is accepted] → Check brief rejections, unpaired data and entry counts on the sampler.
- [Ringing splits one strobe in two] → The two-reading minimum rejects short fragments; compare entry and two-strobe pulse counts with the earlier measurements. The PIO counter may see the same ringing, so matching counts do not rule this out.
- [Matching idle values could hide occasional loss] → The idle check is joined by the PIO pulse and strobe counts, the zero-discard requirement and a comparison of boot read and two-strobe pulse counts with the earlier measurements.
- [Sampling skew between data and strobe] → All pins are read by one instruction, and data is stable through the write strobe.
- [Read data may be leftover bus values] → Recorded as seen; documented as not meaningful with no board fitted.
- [Idle values differ because sampler settings changed] → The failure output shows what was seen and expected values can be overridden. Confirm a changed value with an independent capture before accepting it.
- [Wiring mistake or powering in the wrong order damages the Pico or stops the sampler] → README states wiring and power order; the pin report is checked with the sampler off before it is ever switched on; flash with the sampler off.
- [Entering the bootloader with J4 connected] → Only with the sampler off, so no 5 V is present if power drops.

## Migration Plan

Flash the UF2 over BOOTSEL with the sampler off. To go back, flash the logic-analyser firmware the same way. Nothing on the sampler changes.

## Open Questions

None open for this change. Shown on the sampler: whole boots recorded with every boot write and read strobe matching the independent counts; the idle values, which exercise A1 and the data lines; and a recording continued through switch-off with no false entry. There, /FXCS stayed low long enough to be cut off as one overlong pulse, which gave no entry, and the independent counts took one more write and read strobe in that second. In accepted boot recordings the independent pulse count ended 0 or 1 above the recorder's before switch-off; that is taken to be a bounce too short to be read, but no readings of it were saved. How long before /FXCS real strobes fall has not been measured more finely; a faster independent capture could do that, but is optional.
