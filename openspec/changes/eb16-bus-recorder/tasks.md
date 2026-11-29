# Tasks

## 1. Setup

- [x] 1.1 Install the Arm cross-compiler, CMake and Pico SDK 2.x (ask the user before system-wide installs); verify the SDK's blink example builds for `pimoroni_pico_plus2_w_rp2350`
- [x] 1.2 Create `firmware/`, `host/` and `tests/`, a CMake project and a `.gitignore` for build output and recordings, with the SDK location taken from `PICO_SDK_PATH`; verify an empty firmware builds a UF2 from a clean directory

## 2. Strobe recognition

- [x] 2.1 Implement the hardware-free recognition state machine (per-strobe entries, same-pulse marker, held commit, rejection reasons, pulse and strobe totals, bus-alive) as in design.md, with laptop-compiled tests on synthetic sample streams; verify they cover every scenario under "Only EB16 accesses are recorded", "Entry contents" and "Non-access activity is rejected and counted", including write-then-read and two-write pulses with an 80 ns gap and differing A1 and data, the "Strobes falling with or before /FXCS" scenarios for reads and writes, leads either side of the cutoff, both strobes low when /FXCS falls, overlaps before and after clean strobes, brief strobes, overlong pulses with completed strobes, a strobe still low when /FXCS rises, and staggered power-on and power-off
- [x] 2.2 Implement the ring buffer with sequence numbers and a drop counter; verify with laptop tests of order, wrap-around, overflow counting and the resulting sequence gap

## 3. Firmware

Bench work in this group may leave J4 wired, but only with the sampler off throughout. No build, including test builds, drives GPIO 2..21. Test builds drive only GPIO 0, 1, 26, 27 and 28, which must have nothing connected.

- [x] 3.1 Implement pin setup, register read-back and the refusal to arm on an unsafe pin; verify with laptop tests that the check refuses fake register readings for each unsafe setting (no real pin is ever mis-set), on the Pico that the report from its real registers is clean, and by review that nothing else configures GPIO 2..21
- [x] 3.2 Move the experiment's capture into the firmware at the rated 150 MHz with a hardware-free pulse decoder, and remove the 200 MHz setup, the change capture and its test build, and the change-driven recognition and its tests; verify with laptop tests on readings taken every 40 ns from synthetic waveforms at every alignment that they cover the scenarios under "Only EB16 accesses are recorded", "Strobes falling with or before /FXCS belong to the pulse", "Entry contents" and "Non-access activity is rejected and counted", including brief, overlapping, overlong and staggered power-on and power-off cases, and that deliberately breaking each decoder rule makes them fail; and on the Pico, with the build reporting a configured and measured 150 MHz clock, that at least 1,000,000 pulses of the experiment's patterns give exactly the expected entries, same-pulse markers and D2/D3 values, with timestamps within 0.2 us, and that the experiment's sampler-off checks pass
- [x] 3.3 Decode on core 1 while capture runs, with the entry ring, loss detection, highest backlog, 64-bit times and bus-alive detection; verify with laptop tests of the ring readers, time extension and bus-alive rules, and on the Pico that the decoding loop calls nothing in flash, that generated patterns including brief and overlapping strobes are decoded exactly while capture runs, that a forced stall of each state machine's queue and a forced overrun of each ring are each detected with no false report in normal runs, that times stay right over more than 70 s including a silent gap longer than one timer wrap, that bus-alive is found for generated off-then-on and already-on cases, and that nothing is captured with the lines held low
- [x] 3.4 Implement the three PIO counters (/FXCS falls; /IOWR and /IORD strobes, each strobe seen to fall counted once if /FXCS is low while it is still low); verify on the Pico with the 3.3 patterns, plus strobes carried over between pulses and already low when counting starts, that the PIO and decoder counts equal the numbers expected, including while capture runs and with the documented differences for overlong pulses, and that the normal build contains no generator
- [x] 3.5 Implement the USB protocol on core 0 (`start`, `stop`, header with version and pin report, entry lines with the same-pulse marker, periodic status with rejection, recorder and PIO counts, lost captured data and highest backlog, events, final summary, no silent output drops, buffers, loss flags and all counters reset per recording, refusal to start on an unsafe pin); verify on the Pico by two start/stop runs from a serial terminal, by pausing the reader during generated traffic to see that drops are counted while no captured data is lost, and with the complete recorder and the reader running that 700 mixed one-strobe and two-strobe pulses within 2 ms, and separately 3 million control changes a second for 100 ms with accesses among them, are recorded exactly, with nothing lost and never more than three quarters of the reading ring (6,144) waiting

## 4. Laptop tools

- [x] 4.1 Implement the shared parser and `record` (armed message, stop by Ctrl-C or duration, incremental writing, no overwrite, same-pulse marker, largest capture backlog, separate warnings for pulse, write and read count differences, completeness verdict including lost captured data, and exit status); verify with tests against a fake serial stream covering every scenario in `specs/recording-transfer/spec.md` and each of the three differences
- [x] 4.2 Implement `verify` (pairing, A1 = 1 read-back, idle check, overridable expected values, completeness gate, boot summary with multi-strobe pulse and A1 = 1 read counts); verify with tests on synthetic recordings covering every scenario in `specs/idle-verification/spec.md`, including pairs within one pulse and across pulses
- [ ] 4.3 Write the README (wiring table, power order, inputs-only warning, build, flashing with the sampler off, recording, checking, restoring other firmware) and pin the Python dependency; verify its build and test commands work from a clean copy and that it states read data is not meaningful with no board

## 5. Hardware acceptance (needs the user at the sampler)

- [ ] 5.1 With the user, flash with the sampler off and connect following the README, Pico powered first; record with the sampler off for 30 s and verify there are no entries and the sampler then boots and works normally
- [ ] 5.2 Record a whole boot, arming before power-on and running at least 30 s after it; verify the recording is complete with no captured data lost, note the highest backlog (it must be at most 4,096), and check that traffic starts about 1.14 s after bus-alive, write-then-read and two-write pulses both appear, and `verify` passes with the four idle values
- [ ] 5.3 Check for missed or false entries: confirm no captured data was lost and review the highest backlog; confirm there are no unexplained brief rejections or unexpected entries; verify idle pulse, write-strobe and read-strobe counts each match the PIO counts to within one; examine rejection counts and any power-on difference; compare with the earlier figures (about 65 reads near 1.14 s and 124 near 8 s; 185 of 189 reads following a write in the same pulse; 30 two-write pulses) and check for unpaired entries and differing A1 = 1 read-backs, explaining every discrepancy before accepting (differing read-backs may be leftover bus values)
- [ ] 5.4 Make a second boot recording that continues through switching the sampler off, with the Pico left powered; verify no false entries at either transition, no captured data lost and a highest backlog of at most 4,096, that the idle check passes again, all three idle counts match as in 5.3, and the boot access sequence is compared with the first run, with differences noted

## 6. Publication check

- [ ] 6.1 Verify that the files to be published contain no ROM images or machine-code listings, personal details or development-machine paths (search the tree, including sample recordings and test data)

## Optional follow-up

Not required for acceptance or completion.

- With an independent capture at 100 MS/s or faster of the control strobes at boot, narrow down the gap between two writes, the shortest /FXCS high time and the order and margins between strobe and /FXCS edges. If any falls outside the recorder's tested timing or thresholds, review the design.
