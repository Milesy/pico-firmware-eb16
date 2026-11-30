# bus-recording Specification

## Purpose

Passively observes the sampler's EB16 socket and records every bus strobe addressed to the effects board, without affecting the sampler.

## Requirements

### Requirement: The recorder only listens
The recorder SHALL NOT drive any of GPIO 2..21 at any time while its firmware runs, and SHALL leave their internal pull-ups, pull-downs and bus-holding disabled once its pins are set up, which MUST happen before anything else it does after start-up.

#### Scenario: Pin configuration is reported
- **WHEN** a recording is started
- **THEN** the recorder reports, from the hardware's own configuration state, that GPIO 2..21 have output disabled and no pull-up or pull-down

#### Scenario: Unsafe configuration found
- **WHEN** any of GPIO 2..21 is found with its output enabled or a pull enabled
- **THEN** the recorder refuses to record and reports which pin failed

### Requirement: Only EB16 accesses are recorded
The recorder SHALL record one entry for each /IOWR or /IORD strobe belonging to an /FXCS pulse, including each of several in one pulse, except as "Non-access activity is rejected and counted" requires. A strobe belongs to a pulse if it falls while /FXCS is low, or as "Strobes falling with or before /FXCS belong to the pulse" requires. It SHALL record nothing for other strobe, A1 or data activity.

#### Scenario: Single write
- **WHEN** /FXCS pulses low with one /IOWR strobe inside the pulse
- **THEN** one write entry is recorded

#### Scenario: Single read
- **WHEN** /FXCS pulses low with one /IORD strobe inside the pulse
- **THEN** one read entry is recorded, holding whatever was on the bus

#### Scenario: Write then read in one pulse
- **WHEN** one /FXCS pulse holds an /IOWR strobe and then an /IORD strobe starting 80 ns after the write ends
- **THEN** a write entry and then a read entry are recorded

#### Scenario: Two writes in one pulse
- **WHEN** one /FXCS pulse holds two separate /IOWR strobes
- **THEN** two write entries are recorded in order

#### Scenario: Another device's strobe
- **WHEN** /IOWR or /IORD pulses while /FXCS stays high
- **THEN** nothing is recorded

### Requirement: Strobes falling with or before /FXCS belong to the pulse
A strobe still low when /FXCS falls SHALL belong to that pulse, as SHALL one falling with /FXCS, unless an earlier pulse already had it: it was low while that pulse's /FXCS was low and still low as it ended, even if it rose in between. One that ends before /FXCS falls MUST NOT belong. One that belongs SHALL be recorded under the same rejection rules as any other, and counted in the recorder's and independent strobe counts.

#### Scenario: Strobe falls together with /FXCS
- **WHEN** an /IOWR or /IORD strobe falls at the same moment as /FXCS
- **THEN** one entry of that direction is recorded and counted

#### Scenario: Strobe leads /FXCS
- **WHEN** an /IOWR or /IORD strobe falls 80 ns before /FXCS and is still low when /FXCS falls
- **THEN** one entry of that direction is recorded and counted, timestamped at the fall of /FXCS

#### Scenario: Strobe low long before /FXCS
- **WHEN** a strobe falls 1 microsecond before /FXCS, is still low when /FXCS falls and was not low when the previous pulse ended
- **THEN** one entry of that direction is recorded and counted, timestamped at the fall of /FXCS, if no rejection rule applies

#### Scenario: Strobe ends before /FXCS falls
- **WHEN** a strobe falls and rises again before /FXCS falls
- **THEN** it is neither recorded nor counted

#### Scenario: /FXCS bounces as it falls
- **WHEN** a write strobe falls, /FXCS falls, returns high for less than 80 ns and falls again within 80 ns of its first fall, with the strobe low until the real pulse
- **THEN** one write entry is recorded and counted

#### Scenario: Next strobe already low as a pulse ends
- **WHEN** a strobe first falls as one pulse's /FXCS rises and is still low when /FXCS next falls
- **THEN** it is recorded and counted once, in the second pulse

#### Scenario: Strobe carried over from the previous pulse
- **WHEN** a strobe that was low while one pulse's /FXCS was low is still low as it ends and when /FXCS next falls
- **THEN** the second pulse neither records nor counts it, even if it rose and fell again in between

### Requirement: Entry contents
Each entry SHALL hold a timestamp, read or write, the level of A1, D0..D15 as a 16-bit value with D0 least significant, and whether it came from the same /FXCS pulse as the previous entry. A1 and data MUST be the levels last seen while both /FXCS and that entry's strobe were low. The recorder SHALL NOT combine, filter or reorder entries.

#### Scenario: Address and data
- **WHEN** the sampler writes address 0x238 and then data 0x03A5 in separate pulses
- **THEN** two write entries appear in that order, A1 = 1 with 0x0238 as seen on the 16 data lines and then A1 = 0 with 0x03A5, neither marked as sharing a pulse

#### Scenario: Bus changes between two strobes
- **WHEN** A1 or the data differ between the two strobes of one pulse
- **THEN** each entry holds the levels seen during its own strobe, and the second entry is marked as sharing the first's pulse

### Requirement: Timestamps
Timestamps SHALL mark the falling edge of each entry's strobe, or for a strobe already low when /FXCS falls, the fall of /FXCS, with a resolution of 0.1 microseconds or finer, on one time base that never goes backwards or wraps within a recording. The recording SHALL also hold the time at which the bus control lines were first seen all high.

#### Scenario: Two strobes in one pulse
- **WHEN** two strobes in one /FXCS pulse start a known time apart
- **THEN** their entries have separate timestamps that differ by that interval to within 0.2 microseconds

#### Scenario: Strobe already low when /FXCS falls
- **WHEN** a strobe belonging to a pulse fell before /FXCS did
- **THEN** its entry's timestamp is that of the /FXCS fall to within 0.2 microseconds, relative to other entries

#### Scenario: Strobes in successive pulses
- **WHEN** strobes in two pulses start about 0.9 microseconds apart
- **THEN** their timestamps differ by that interval to within 0.2 microseconds

#### Scenario: Sampler switched on after arming
- **WHEN** recording is armed with the sampler off and the sampler is then switched on
- **THEN** the recording gives the time the bus came alive, from which times since power-on can be derived

### Requirement: Non-access activity is rejected and counted
The recorder SHALL NOT record: constantly low lines; any strobe of an /FXCS pulse far longer than a real one; /IOWR and /IORD low at the same time; or a strobe too brief to be real. An overlap, from first strobe low until both are high, counts once and does not reject other strobes in its pulse. Overlaps and brief strobes are counted per event; long pulses and pulses with no strobe, per pulse.

#### Scenario: Sampler off
- **WHEN** /FXCS, /IOWR, /IORD, A1 and D0..D15 all stay low
- **THEN** no access is recorded

#### Scenario: Power-on and power-off transitions
- **WHEN** the lines rise or fall at slightly different times as the sampler is switched on or off
- **THEN** no access is recorded from the period in which the lines are not all behaving as a bus

#### Scenario: Glitch on /FXCS
- **WHEN** /FXCS pulses low without either strobe going low
- **THEN** no access is recorded and the matching rejection count increases

#### Scenario: Overlap beside a clean strobe
- **WHEN** a pulse of normal length holds a clean strobe and, separately before or after it, a period in which /IOWR and /IORD are low together
- **THEN** only the clean strobe is recorded and one overlap is counted

#### Scenario: Overlong pulse with complete strobes
- **WHEN** a strobe starts and ends inside an /FXCS pulse that then stays low far longer than a real one
- **THEN** nothing from that pulse is recorded and one long pulse is counted

### Requirement: Ready for the next strobe
The recorder SHALL capture a strobe that starts 80 ns after the previous strobe in its pulse ends. It SHALL also capture every strobe of a pulse that follows a two-strobe pulse after /FXCS has been high for 0.25 microseconds.

#### Scenario: Write then read with a short gap
- **WHEN** a read starts 80 ns after a write ends in the same pulse, repeatedly
- **THEN** every write and read is recorded with its own values

#### Scenario: Two writes with a short gap
- **WHEN** a second write starts 80 ns after the first ends in the same pulse, repeatedly
- **THEN** both writes of every pulse are recorded separately with their own values

#### Scenario: Short /FXCS high time
- **WHEN** a two-strobe pulse is followed after 0.25 microseconds of /FXCS high by a pulse whose strobe falls 80 ns before it
- **THEN** every strobe of both pulses is recorded

### Requirement: Keeping up with bursts
The recorder SHALL record every access of a burst of 700 /FXCS pulses within 2 ms, mixing one-strobe and two-strobe pulses, while storing entries and sending them to the laptop, losing no captured data and never leaving more than three quarters of its capture buffer waiting.

#### Scenario: Burst denser than boot
- **WHEN** 700 mixed pulses arrive within 2 ms while the complete recorder is running with the laptop reading
- **THEN** every access is recorded, no captured data is lost and the largest backlog is at most three quarters of the capture buffer

### Requirement: Heavy traffic from other devices
The recorder SHALL record every access while /FXCS, /IOWR and /IORD together change 3 million times a second for 100 ms, as other devices use the shared strobes.

#### Scenario: Busy bus
- **WHEN** other devices' strobes bring the control lines to 3 million changes a second for 100 ms, with accesses among them
- **THEN** every access is recorded with its own values and no captured data is lost

### Requirement: Lost captured data is reported
The recorder SHALL detect any loss of captured bus data before it is examined for strobes, and report it separately from discarded entries. It SHALL report the largest backlog of captured data waiting to be examined.

#### Scenario: Capture overflows
- **WHEN** captured data is lost because it is not taken or examined in time
- **THEN** the recorder reports the loss for that recording, even if no entry was discarded

#### Scenario: Nothing lost
- **WHEN** a recording ends with no captured data lost
- **THEN** the recorder reports that none was lost, with the largest backlog reached

### Requirement: Nothing is lost silently
The recorder SHALL capture every access of a boot. It SHALL count entries it had to discard, every /FXCS pulse it examined, and every write and read strobe belonging to a pulse, including rejected ones; in an overlong pulse, strobes after about 2.5 us need not be counted. It SHALL also count /FXCS falling edges, and the write and read strobes belonging to pulses, independently of strobe recognition, so that missed or merged activity can be detected.

#### Scenario: Normal boot
- **WHEN** a whole boot is recorded with the laptop reading normally
- **THEN** the discarded count is zero

#### Scenario: Independent counts while idle
- **WHEN** the sampler is idle
- **THEN** over any reported interval each independent count (pulses, write strobes, read strobes) agrees with the recorder's corresponding count to within one

#### Scenario: Strobe late in an overlong pulse
- **WHEN** a strobe falls after /FXCS has been low for much longer than 2.5 microseconds
- **THEN** it is not recorded, the recorder need not count it, and a resulting difference from the independent count is reported as a warning

#### Scenario: Two writes seen as one
- **WHEN** recognition misses the gap between two writes in one pulse that the independent counter sees
- **THEN** the write-strobe counts differ although the pulse counts agree

#### Scenario: Laptop stops reading
- **WHEN** the laptop stops reading long enough to fill the recorder's buffer
- **THEN** capture timing is unaffected, and the number of discarded entries is reported once reading resumes
