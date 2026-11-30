# EB16 bus recorder

Firmware for a Pimoroni Pico Plus 2 W that records what an Akai S3000XL does at
its EB16 effects board socket (J4) when no EB16 is fitted, through a whole
boot. It sends each access to a laptop over USB: time, read or write, A1 and 16
bits of data.

**Status:** works. Tested on the Pico with signals it generates itself, and on
one S3000XL: whole boots were recorded with the idle values matching, every
write and read strobe of the boot matching the independent counts, and no false
entry at switch-on or switch-off.

**[How it works](docs/how-it-works.md)** explains the firmware with diagrams,
including how it differs from the sigrok-pico logic analyser firmware.
**[The J4 port](docs/j4-port.md)** names and explains all 44 pins, with a
numbered photo.

> **The recorder only listens. Nothing may ever drive J4.** A driven or
> shorted data line stops the sampler working. The firmware keeps GPIO 2 to 21
> as inputs, with their outputs blocked at the pad and no pull-ups or
> pull-downs, and refuses to record if a check of the registers disagrees.
> You work inside the sampler at your own risk.

## Wiring

Needs the RP2350 **A4** stepping, whose GPIOs tolerate 5 V while the Pico is
powered. J4's signals are 5 V and are connected directly. For the pin numbers
on the board, see [the J4 port](docs/j4-port.md#pin-numbers).

| Pico GPIO | J4 pin | Signal |
|---|---|---|
| 2 | 9 | /FXCS |
| 3 | 15 | /IOWR |
| 4 | 16 | /IORD |
| 5 | 33 | A1 |
| 6 to 21 | 17 to 32, in order | D0 to D15 |
| Ground | 43 or 44 | Ground |

- **Never connect J4's +5 V (pins 2, 41 and 42) to the Pico.**
- Follow the GPIO numbers printed on the Pico. It has ground pins between its
  GPIOs, and a data line put in a ground hole stops the sampler booting.
- GPIO 26 to 28 do not tolerate 5 V. The recorder does not use them.

## Power order

The GPIOs tolerate 5 V only while the Pico is powered. So:

1. **Power the Pico first** (plug its USB cable into the laptop).
2. Then switch the sampler on.
3. Switch the sampler off first.
4. **Unplug the Pico last.**

Never unplug the Pico, or its USB cable, while the sampler is on.

## Building

On Ubuntu:

```sh
sudo apt install cmake gcc-arm-none-eabi libnewlib-arm-none-eabi \
    libstdc++-arm-none-eabi-newlib build-essential git python3-venv
```

Get the Pico SDK (2.3.1 was used) with its TinyUSB submodule, and say where it
is:

```sh
git clone --branch 2.3.1 https://github.com/raspberrypi/pico-sdk.git
git -C pico-sdk submodule update --init lib/tinyusb
export PICO_SDK_PATH=$PWD/pico-sdk
```

Then, in this repository:

```sh
cmake -S firmware -B build/firmware
cmake --build build/firmware
```

The firmware is `build/firmware/eb16_recorder.uf2`. The first build may
download and build the SDK's `picotool`.

Tests on the laptop need no Pico:

```sh
make -C tests test      # firmware logic and laptop tools
make -C tests mutate    # checks that the decoder tests notice broken rules
```

## Flashing

**Only with the sampler off.**

1. Unplug the Pico's USB cable.
2. Hold its **BOOT** button, plug the cable in, and let go.
3. Copy `eb16_recorder.uf2` to the `RP2350` drive that appears. The Pico
   restarts on its own.

Once it runs this firmware, `stty -F /dev/ttyACM0 1200` also restarts it into
the bootloader (use its serial port's name).

**Other firmware**, such as a logic analyser, is restored the same way: copy
its UF2 file to the drive.

## Recording

Set up the laptop tool once:

```sh
python3 -m venv .venv
.venv/bin/pip install -r host/requirements.txt
```

Your user needs access to the serial port (on Ubuntu, the `dialout` group).

With the sampler off and the Pico plugged in:

```sh
mkdir -p recordings
.venv/bin/python host/record.py recordings/my-boot.eb16rec
```

Wait for **`Armed: switch the sampler on now.`**, then switch it on. For a
whole boot, wait at least 30 seconds after that, then press Ctrl-C.
(`--duration SECONDS` stops it by itself, and `--port` names the serial port if
it is not found.)

At the end the tool says whether the recording is **complete**. It is
incomplete if captured data was lost, entries were discarded or are missing, or
the recorder's final summary did not arrive. It never overwrites a file.

A warning that an independent count differs from the recorder's does not make
a recording incomplete. Counters in separate hardware count the pulses and
strobes. They can differ for strobes too brief to record, for a strobe that
rose and fell again between two pulses, for one stuck low from the start, and
for strobes late in an overlong pulse. Any difference while the sampler is idle
needs explaining.

Seen on the sampler, with nothing missing from the recording:

- during boot, an independent pulse count 0 or 1 higher than the recorder's,
  taken to be an /FXCS bounce too short for it to read;
- at switch-off, one overlong pulse, with one more write and read strobe in the
  independent counts;
- 18 to 26 pulses with no strobe during boot, from /FXCS bounces. These are
  rejections, and do not make the counts differ.

### The `eb16capture` shortcut

`bin/eb16capture` records and then checks, from any directory. Once the laptop
tool is set up, link it into a directory on your `PATH`, from this repository:

```sh
ln -s "$PWD/bin/eb16capture" ~/.local/bin/eb16capture
```

```sh
eb16capture                  # recordings/<date and time>.eb16rec
eb16capture mixer-test       # recordings/mixer-test.eb16rec
eb16capture --help
```

Start it with the sampler off, switch the sampler on when it says it is armed,
and press Ctrl-C once to stop.

## Checking a recording

```sh
python3 host/verify.py recordings/my-boot.eb16rec
```

It pairs each address with its data, summarises the boot, and checks the idle
traffic: from 15 s after the bus came alive, registers 0x238 to 0x23B must each
be written about every 10 ms with the values measured by an independent logic
capture (0x03A5, 0x0417, 0x1246 and 0x2D9F). It needs at least 5 s of idle
traffic, and an incomplete recording cannot pass.

The values depend on the sampler's settings. Give others with, for example,
`--expect 0x238=0x03A5`, after confirming them some other way. `--idle-from`
and `--idle-to` move the window.

**With no board fitted, nothing is expected to answer a read.** The data
recorded for a read may be whatever was left on the bus, so do not read meaning
into it.

## The recording file

Plain text, one line each. Lines starting `#` hold the firmware version, the
pin and clock reports, a status each second, events and the final summary
(see `firmware/src/session.h`). Lines starting `# diag`, sent at the end, hold
the raw readings round pulses that had no strobe, or had one ignored as already
had by an earlier pulse. The others are entries:

```
SEQ TICKS R|W A1 DDDD [+]
```

`TICKS` count from arming, at `tick_hz` (150 MHz). `DDDD` is D0 to D15 in hex.
`+` marks an entry from the same /FXCS pulse as the one before.

## What it can and cannot see

It reads the pins every 40 ns, only while /FXCS is low.

- A strobe already low when /FXCS falls is timed from that fall.
- A strobe that a pulse read while /FXCS was low, still low as that pulse ended
  and at the start of the next, is taken to be one strobe, even if it rose in
  between.
- On the sampler /FXCS can bounce as it falls. That shows as an extra pulse
  with no strobe.
- A strobe stuck low when recording starts may be recorded.
- A strobe shorter than 40 ns is rejected; one longer than about 87 ns is
  accepted.
- A pulse with /FXCS low for about 2.5 us or more gives no entries.
- Under a burst of 700 pulses in under 2 ms it lost nothing, with up to about
  5,300 of its 8,192 capture slots waiting.
- It cannot keep up without end above about 3.8 million readings a second
  (roughly 290,000 ordinary pulses a second). The sampler's boot comes near that
  rate only for a few milliseconds. Traffic that overruns it is detected, and
  the recording is marked incomplete.

What the recorder must do is in `openspec/specs/`. The reasons, and what was
tried first, are in
`openspec/changes/archive/2026-11-30-eb16-bus-recorder/design.md`.

## Tests on a Pico

These use a test build that **drives GPIO 0, 1, 26, 27 and 28**. Nothing may be
connected to those pins. J4 may stay wired only with the **sampler off**. It
never drives GPIO 2 to 21.

```sh
cmake -S firmware -B build/bench -DEB16_BENCH=ON
cmake --build build/bench
```

Flash `build/bench/eb16_bench.uf2`. Over USB serial it takes single letters
(listed at the top of `firmware/src/bench_main.c`). `tests/pico_session.py`
tests the USB protocol, with `flood`, `burst` and `heavy` on this build and
`runs` on the recorder firmware. A1 and D0, D1 and D4 to D15 are not driven by
these tests.

Flash the recorder firmware again afterwards.

`spikes/gated-capture/` holds the experiment that the capture method came from.
