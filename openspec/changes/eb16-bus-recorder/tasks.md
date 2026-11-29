# Tasks

## 1. Setup

- [x] 1.1 Install the Arm cross-compiler, CMake and Pico SDK 2.x (ask the user before system-wide installs); verify the SDK's blink example builds for `pimoroni_pico_plus2_w_rp2350`
- [x] 1.2 Create `firmware/`, `host/` and `tests/`, a CMake project and a `.gitignore` for build output and recordings, with the SDK location taken from `PICO_SDK_PATH`; verify an empty firmware builds a UF2 from a clean directory

## 2. Strobe recognition

- [x] 2.1 Implement the hardware-free recognition state machine (per-strobe entries, same-pulse marker, held commit, rejection reasons, pulse and strobe totals, bus-alive) as in design.md, with laptop-compiled tests on synthetic sample streams; verify they cover every scenario under "Only EB16 accesses are recorded", "Entry contents" and "Non-access activity is rejected and counted", including write-then-read and two-write pulses with an 80 ns gap and differing A1 and data, the "Strobes falling with or before /FXCS" scenarios for reads and writes, leads either side of the cutoff, both strobes low when /FXCS falls, overlaps before and after clean strobes, brief strobes, overlong pulses with completed strobes, a strobe still low when /FXCS rises, and staggered power-on and power-off
- [x] 2.2 Implement the ring buffer with sequence numbers and a drop counter; verify with laptop tests of order, wrap-around, overflow counting and the resulting sequence gap

## 3. Firmware

Bench work in this group may leave J4 wired, but only with the sampler off throughout. No build, including test builds, drives GPIO 2..21. Test builds drive only GPIO 22, 26 and 27, which must have nothing connected.

- [ ] 3.1 Implement pin setup, register read-back and the refusal to arm on an unsafe pin; verify with laptop tests that the check refuses fake register readings for each unsafe setting (no real pin is ever mis-set), on the Pico that the report from its real registers is clean, and by review that nothing else configures GPIO 2..21
- [ ] 3.2 Implement the core 1 change-detecting sampling loop with 64-bit cycle-counter timestamps, running from RAM; verify from the disassembly that the loop calls nothing in flash, and measure on the Pico, using a test build that generates signals on spare pins, with core 0 busy sending over USB, that no path, with /FXCS high or low, exceeds 50 ns between samples, including strobe fall and end and strobes leading /FXCS, and that after a two-entry pulse it is sampling again within 0.17 us of /FXCS rising (if not, stop and revise the design towards PIO and DMA)
- [ ] 3.3 Implement the three PIO counters (/FXCS falls; /IOWR and /IORD strobes, checking /FXCS 150 ns after each falls); verify on the Pico, using a test build in which spare GPIOs (22, 26 and 27) generate known /FXCS and strobe trains for temporarily re-pointed counters and sampler, including repeated write-then-read and two-write pulses with an 80 ns gap, read and write strobes falling with and 80 ns before /FXCS, strobes ending before /FXCS falls or leading it by 200 ns, a 0.25 us /FXCS high time after a two-strobe pulse before a pulse with an 80 ns lead, pulses 0.9 us apart and other strobes while /FXCS is high, each repeated many times with the generator's phase varied against the sampling loop (both share one clock), that every expected entry and same-pulse marker appears, all PIO and core 1 counts equal the numbers sent, timestamps agree to within 0.2 us, and that the normal build contains no generator
- [ ] 3.4 Implement the USB protocol on core 0 (`start`, `stop`, header with version and pin report, entry lines with the same-pulse marker, periodic status with rejection, recorder and PIO counts, events, final summary, no silent output drops, buffer and all counters reset per recording); verify on the Pico by two start/stop runs from a serial terminal, and by pausing the reader during generated traffic to see that drops are counted

## 4. Laptop tools

- [ ] 4.1 Implement the shared parser and `record` (armed message, stop by Ctrl-C or duration, incremental writing, no overwrite, same-pulse marker, separate warnings for pulse, write and read count differences, completeness verdict and exit status); verify with tests against a fake serial stream covering every scenario in `specs/recording-transfer/spec.md` and each of the three differences
- [ ] 4.2 Implement `verify` (pairing, A1 = 1 read-back, idle check, overridable expected values, completeness gate, boot summary with multi-strobe pulse and A1 = 1 read counts); verify with tests on synthetic recordings covering every scenario in `specs/idle-verification/spec.md`, including pairs within one pulse and across pulses
- [ ] 4.3 Write the README (wiring table, power order, inputs-only warning, build, flashing with the sampler off, recording, checking, restoring other firmware) and pin the Python dependency; verify its build and test commands work from a clean copy and that it states read data is not meaningful with no board

## 5. Hardware acceptance (needs the user at the sampler)

- [ ] 5.1 With the user, flash with the sampler off and connect following the README, Pico powered first; record with the sampler off for 30 s and verify there are no entries and the sampler then boots and works normally
- [ ] 5.2 Record a whole boot, arming before power-on and running at least 30 s after it; verify the recording is complete, traffic starts about 1.14 s after bus-alive, write-then-read and two-write pulses both appear, and `verify` passes with the four idle values
- [ ] 5.3 Check for missed or false entries: verify idle pulse, write-strobe and read-strobe counts each match the PIO counts to within one; examine rejection counts and any power-on difference; compare with the earlier figures (about 65 reads near 1.14 s and 124 near 8 s; 185 of 189 reads following a write in the same pulse; 30 two-write pulses) and check for unpaired entries and differing A1 = 1 read-backs, explaining every discrepancy before accepting (differing read-backs may be leftover bus values)
- [ ] 5.4 Make a second boot recording that continues through switching the sampler off, with the Pico left powered; verify no false entries at either transition, the idle check passes again, all three idle counts match as in 5.3, and the boot access sequence is compared with the first run, with differences noted

## 6. Publication check

- [ ] 6.1 Verify that the files to be published contain no ROM images or machine-code listings, personal details or development-machine paths (search the tree, including sample recordings and test data)

## Optional follow-up

Not required for acceptance or completion.

- With an independent capture at 100 MS/s or faster of the control strobes at boot, narrow down the gap between two writes, the shortest /FXCS high time and the order and margins between strobe and /FXCS edges. If any falls outside the recorder's tested timing or thresholds, review the design.
