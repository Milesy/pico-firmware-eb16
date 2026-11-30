# Proposal

## Why

What the sampler writes to and reads from the empty EB16 socket during boot is still unknown. A general logic analyser can only hold a few milliseconds of the 16-bit bus, so it cannot cover a boot. A recorder that keeps only the EB16 accesses produces little enough data to record all of it.

## What Changes

- New firmware for the Pico Plus 2 W that listens on J4, recognises EB16 bus strobes, and records each one, including both when one /FXCS pulse holds two: timestamp, read or write, A1 and 16-bit data.
- The records go to the laptop over the Pico's USB connection while recording runs, so a recording is armed before the sampler is switched on and covers the whole boot.
- Lost, rejected or possibly missed pulses and strobes are counted and reported, so an incomplete recording cannot pass as complete.
- A laptop tool arms the recorder, saves the recording to a file, and stops it.
- A laptop check pairs address and data entries in a saved recording and compares the idle traffic with the values from the independent capture.
- Documentation covering wiring, the power order and how to make a recording.

Out of scope: answering the sampler or driving any signal, wireless transfer, recording without a laptop attached, and interpreting the boot traffic beyond listing it.

## Capabilities

### New Capabilities

- `bus-recording`: passive recognition and time-stamping of EB16 bus strobes, including the electrical safety behaviour and the accounting for anything not recorded.
- `recording-transfer`: arming and stopping from the laptop, delivery of records over USB, the saved file, and whether that file is complete.
- `idle-verification`: checking a saved recording against the known idle register writes.

### Modified Capabilities

None. The project has no specs yet.

## Impact

- First code in this repository: Pico firmware, laptop tools, their tests and a README.
- New build dependencies: the Raspberry Pi Pico SDK, an Arm cross-compiler and CMake, none currently found on the command path. Python on the laptop.
- Hardware: flashing the recorder replaces the logic-analyser firmware now used on the Pico; reflashing that restores it.
- The repository will be public: no ROM-derived material and no machine-specific paths or personal details.
