# The J4 port

J4 is the 44-pin socket on the Akai S3000XL's main board that the EB16 effects
board plugs into. It carries the sampler CPU's bus, the serial audio on its way
out and back, two clocks and +5 V power. The recorder in this repository
listens to 20 of its signals.

> **Do not drive any J4 pin with the recorder.** A driven or shorted data line
> stops the sampler working. **Never connect J4's +5 V (pins 2, 41 and 42) to
> the Pico.** Treat every signal pin as 5 V. You work inside the sampler at your
> own risk.

Contents: [pin numbers](#pin-numbers) · [pin map](#pin-map) ·
[every pin](#every-pin) · [the register bus](#the-register-bus) ·
[the audio path](#the-audio-path) · [ready and enable](#ready-and-board-enable) ·
[wiring the recorder](#wiring-the-recorder) ·
[how this is known](#how-this-is-known)

## Pin numbers

<p align="center">
  <img src="images/j4-pins.jpg" width="420"
       alt="J4 on the S3000XL main board, with pins 1 to 44 numbered">
</p>

J4 on one S3000XL, with the pins numbered. In this view:

- **Pin 1** is top left, at the end by connector P14.
- **Odd** numbers run down the left row and **even** numbers down the right.
- **Pins 43 and 44** are at the far end.
- The board prints `1`, `2`, `43` and `44` beside the socket's ends, which is a
  quick way to check which way round you are looking.

The socket on the main board is **female**. A possible mating part is the Hirose
`PCN10-44P-2.54DSA(72)` (straight) or `PCN10-44P-2.54DS(72)` (right angle).
Neither has been checked for fit or pin numbering.

## Pin map

![J4 pin map, coloured by what each pin does](images/j4-map.svg)

## Every pin

The names are the ones Akai's schematics use. A leading `/` marks a signal drawn
with a bar over it: it is active when low.

**Direction** is as seen from the sampler: **out** goes to the effects board,
**in** comes back from it. **GP** is the Pico GPIO the recorder connects.

| Pin | Name | Direction | What it is and does | GP |
|--:|---|---|---|--:|
| 1 | FXP | in (inferred) | Disables the sampler's own pass-through when high. A 10 kΩ resistor on the main board holds it low. The EB16 schematic leaves it unconnected: see [ready and enable](#ready-and-board-enable). | |
| 2 | +5V | power | 5 V supply for the board. | |
| 3 | GND | power | Ground. | |
| 4 | GND | power | Ground. | |
| 5 | GND | power | Ground. | |
| 6 | GND | power | Ground. | |
| 7 | /NFCS | out | A chip select for another device, also wired to the J3 option socket. The EB16 does not use it. | |
| 8 | A4 | out | CPU address line 4, also wired to J3. The EB16 does not use it. | |
| 9 | /FXCS | out | **The effects board's chip select.** Low while the CPU is talking to this board. Decoded on the main board, and also wired to J3. | 2 |
| 10 | /FXRDY | in | Ready line to the CPU, through a logic chip on the main board, so a board can make the CPU wait. On the EB16 it comes from the effects chip's `WAIT` pin, with 1 kΩ to ground. | |
| 11 | /FRDY | out (inferred) | A ready signal passed towards the board, to the effects chip's `WAITOR` pin. With nothing fitted, the main board holds it low. Also wired to J3. | |
| 12 | F1OUT | out | Serial audio from the sampler's voices, stream 1. | |
| 13 | F0OUT | out | Serial audio from the sampler's voices, stream 0. | |
| 14 | /RST | out | Reset. Goes to the effects chip's reset pin. | |
| 15 | /IOWR | out | **CPU I/O write strobe.** Shared by every device, so it only means something here while /FXCS is low. | 3 |
| 16 | /IORD | out | **CPU I/O read strobe.** Shared in the same way. | 4 |
| 17 | D0 | both | **Data bus, bit 0** (least significant). | 6 |
| 18 | D1 | both | Data bus, bit 1. | 7 |
| 19 | D2 | both | Data bus, bit 2. | 8 |
| 20 | D3 | both | Data bus, bit 3. | 9 |
| 21 | D4 | both | Data bus, bit 4. | 10 |
| 22 | D5 | both | Data bus, bit 5. | 11 |
| 23 | D6 | both | Data bus, bit 6. | 12 |
| 24 | D7 | both | Data bus, bit 7. | 13 |
| 25 | D8 | both | Data bus, bit 8. | 14 |
| 26 | D9 | both | Data bus, bit 9. | 15 |
| 27 | D10 | both | Data bus, bit 10. | 16 |
| 28 | D11 | both | Data bus, bit 11. | 17 |
| 29 | D12 | both | Data bus, bit 12. | 18 |
| 30 | D13 | both | Data bus, bit 13. | 19 |
| 31 | D14 | both | Data bus, bit 14. | 20 |
| 32 | D15 | both | **Data bus, bit 15** (most significant). | 21 |
| 33 | A1 | out | CPU address line 1. For this board: **1 = register address, 0 = register data.** | 5 |
| 34 | A2 | out | CPU address line 2, also wired to J3. The EB16 does not use it. | |
| 35 | A3 | out | CPU address line 3, also wired to J3. The EB16 does not use it. | |
| 36 | /NSCS | out | A chip select for another device, also wired to J3. The EB16 does not use it. | |
| 37 | USYNC | out | Sync signal for the serial audio, from the sampler's voice chip. | |
| 38 | U1IN | in | Serial audio going back into the voice chip, stream 1. | |
| 39 | U0IN | in | Serial audio going back into the voice chip, stream 0. | |
| 40 | MCK | out | Master clock for the audio. The EB16 schematic calls its input `FS768M`, which points to 768 × the sample rate (about 33.9 MHz at 44.1 kHz). Not measured. | |
| 41 | +5V | power | 5 V supply. | |
| 42 | +5V | power | 5 V supply. | |
| 43 | GND | power | Ground. The recorder's ground goes here or to pin 44. | ground |
| 44 | GND | power | Ground. | ground |

J3 is the main board's socket for the IB-304 filter board.

## The register bus

Pins 9, 15, 16, 17 to 32 and 33 work together. The CPU reaches the effects board
as two 16-bit I/O ports, and A1 chooses between them: one takes a 10-bit
register **address**, the other carries 16 bits of **data**. So an access takes
two steps:

```mermaid
sequenceDiagram
    participant S as Sampler CPU
    participant B as Effects board
    Note over S,B: /FXCS goes low round the strobes
    S->>B: A1 = 1, address on D0..D15, pulse /IOWR
    alt writing a register
        S->>B: A1 = 0, data on D0..D15, pulse /IOWR
    else reading a register
        S->>B: A1 = 0, pulse /IORD
        B-->>S: board puts data on D0..D15
    end
```

Measured on the sampler:

- A strobe is low for about 0.25 µs.
- One /FXCS pulse holds one strobe (about 0.42 µs) or two (about 0.83 µs).
- **D0 to D15 and A1 are the CPU's shared bus** and change all the time, as do
  /IOWR and /IORD. Only what happens with /FXCS belongs to this board.
- With no board fitted, nothing is expected to answer a read, so the data seen
  may be whatever was left on the bus.
- /FXCS can bounce as it falls. See
  [how it works](how-it-works.md#strobes-that-straddle-two-pulses).

## The audio path

The EB16 sits **in series** with some of the sampler's serial audio. The audio
leaves on pins 13 and 12 and must come back on pins 39 and 38.

With no board fitted, a buffer chip on the main board (IC23, a 74AC244) sends it
straight back:

```mermaid
flowchart LR
    voice["Voice chip<br/>(IC20)"] -->|"U0OUT, U1OUT"| first["IC23, first half<br/>enabled by NFP low"]
    first -->|"F0OUT, F1OUT<br/>J4 13, 12"| second["IC23, second half<br/>enabled by FXP (J4 1) low"]
    second -->|"U0IN, U1IN<br/>J4 39, 38"| voice
```

`NFP` is a similar enable, wired to the J3 socket and held low by its own 10 kΩ
resistor.

On the EB16, a switch (a 74AC257) chooses what goes back: the incoming audio
unchanged, or the effects chip's output.

```mermaid
flowchart LR
    f["F0OUT, F1OUT<br/>J4 13, 12"] --> dsp["Effects chip<br/>(L7A1414)"]
    f --> switch["74AC257 switch"]
    dsp -->|"effects output"| switch
    dsp <-->|"delay memory"| ram["3 × 128K × 8 SRAM"]
    dsp -.->|"V0V16 selects"| switch
    switch --> u["U0IN, U1IN<br/>J4 39, 38"]
```

The signal that works the switch is called `V0V16`. This project takes it to
mean that the effects output replaces the audio only during voice slots 0 and
16, which matches how the sampler's firmware sets those two voices aside when it
finds a board. The format of the serial audio has not been measured.

## Ready and board enable

Three pins deal with making the CPU wait and with handing over from the
sampler's pass-through to a board.

With nothing fitted, as the main-board schematic draws it:

- the first half of IC23 holds **/FRDY** (pin 11) low;
- the second half copies /FRDY to **/FXRDY** (pin 10);
- **FXP** (pin 1) is held low by 10 kΩ, which keeps that second half switched
  on.

/FXRDY stayed low in a capture of this sampler that included it, and the
sampler runs normally, so low appears to mean "do not wait".

> **Open question: pin 1.** The EB16 schematic shows FXP unconnected. If that is
> right, the sampler's buffer would stay on with an EB16 fitted, and both would
> drive U0IN and U1IN at once. This project's inference is that a real board
> pulls pin 1 high, switching that half of IC23 off so that the board can drive
> U0IN, U1IN and /FXRDY itself. It has not been confirmed. **Anyone building a
> board for this socket should settle it first.**

## Wiring the recorder

| Pico GPIO | J4 pin | Signal |
|---|---|---|
| 2 | 9 | /FXCS |
| 3 | 15 | /IOWR |
| 4 | 16 | /IORD |
| 5 | 33 | A1 |
| 6 to 21 | 17 to 32, in order | D0 to D15 |
| Ground | 43 or 44 | Ground |

All of these are inputs. Follow the GPIO numbers printed on the Pico: it has
ground pins between its GPIOs, and a data line put in a ground hole stops the
sampler booting. Power the Pico before the sampler and unplug it last. The
[README](../README.md#wiring) has the full wiring and power rules.

## How this is known

| What | Source |
|---|---|
| All 44 names and numbers | Akai's service manual: the EB16 schematic (page 74) and the main-board schematic (page 57, where the socket is drawn as "to EB16 optional board"). The two agree on every pin. Page numbers are those of the PDF. |
| Which pins the EB16 uses | Page 74. It leaves 1, 7, 8 and 34 to 36 unconnected. |
| The pass-through, FXP and NFP | Page 57. |
| Signals shared with J3 | Page 57. |
| Where /FXRDY and /FXCS go on the main board | Pages 56 and 57. |
| Pin 1's position and the socket's layout | The socket and its printed numbers on one S3000XL (the photo above). |
| /FXCS, /IOWR, /IORD, A1 and D0 to D15 | **Measured** on that sampler, with a logic analyser and this recorder, with no EB16 fitted. |
| /FXRDY staying low | **Measured** in one earlier capture of that sampler. |
| The two I/O ports, the 10-bit address and the voices set aside for a board | This project's study of the sampler's firmware. Address followed by data is also seen on the sampler. |

**The other signal pins have not been probed.** What they do comes from the
schematics and their names. Where the schematics do not settle something, the
tables say "inferred". Nothing here has been checked with an EB16 fitted.
