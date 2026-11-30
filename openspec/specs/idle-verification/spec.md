# idle-verification Specification

## Purpose

Establishes that recordings can be trusted by comparing the sampler's idle traffic in a saved recording with values measured by an independent capture.

## Requirements

### Requirement: Entries are paired into register accesses
The check SHALL take entries in order, whether or not they share a pulse. A write with A1 = 1 sets the current register address (its low 10 bits); each following A1 = 0 read or write accesses it. It SHALL leave the saved recording unchanged and report A1 = 0 entries that have no preceding address.

#### Scenario: Normal pair
- **WHEN** a recording holds a write with A1 = 1 of 0x0238 followed by a write with A1 = 0 of 0x03A5
- **THEN** the check reads it as a write of 0x03A5 to register 0x238

#### Scenario: Data before any address
- **WHEN** an A1 = 0 entry comes before any A1 = 1 write
- **THEN** it is reported as unpaired and not assigned to a register

### Requirement: A read with A1 = 1 is an address read-back
The check SHALL treat a read with A1 = 1 as reading back the address: it MUST NOT change the current address, be assigned to a register or be reported as unpaired. The check SHALL report how many there are and how many differ from the current address in the low 10 bits, counting separately those with no current address. None of this affects the pass result.

#### Scenario: Matching read-back
- **WHEN** a write of 0x0100 with A1 = 1 is followed by a read of 0x0100 with A1 = 1 and then a read with A1 = 0
- **THEN** one matching address read-back is counted and the last read is of register 0x100

#### Scenario: Differing read-back
- **WHEN** the current address is 0x100 and a read with A1 = 1 returns 0x03A5
- **THEN** a differing read-back is counted and the next A1 = 0 entry still accesses 0x100

### Requirement: Idle acceptance check
Over an idle window of at least 5 seconds, the check SHALL pass only if registers 0x238, 0x239, 0x23A and 0x23B are each written, every such write has its expected value, and each register's median write interval is 8 to 12 ms with no gap over 50 ms. Order between the registers MUST NOT matter. It SHALL list any other idle accesses without failing on them.

#### Scenario: Matching recording
- **WHEN** the idle window shows writes of 0x238 = 0x03A5, 0x239 = 0x0417, 0x23A = 0x1246 and 0x23B = 0x2D9F at the required intervals
- **THEN** the check passes

#### Scenario: Wrong value or timing
- **WHEN** a register is absent, has any other value, or is outside the interval limits
- **THEN** the check fails and shows, for each of the four registers, the values seen, their counts and the intervals

#### Scenario: Window too short
- **WHEN** the recording does not contain 5 seconds of idle traffic
- **THEN** the check reports that it cannot be performed and does not pass

### Requirement: Expected values can be changed
The expected values SHALL default to the four values above and be changeable without editing code, because they depend on the sampler's settings. The check's output MUST state the expected values it used.

#### Scenario: Different sampler settings
- **WHEN** the user supplies other expected values
- **THEN** the check uses and displays those values

### Requirement: Incomplete recordings cannot pass
The check SHALL report the recording's completeness and MUST NOT give an overall pass for an incomplete recording, even if its idle traffic matches.

#### Scenario: Matching but incomplete
- **WHEN** the idle traffic matches in a recording marked incomplete
- **THEN** the overall result is a failure that names the incompleteness

### Requirement: Boot summary
The check SHALL report, relative to the bus-alive time, when the first access occurred and the read and write counts of each burst of boot traffic containing reads. It SHALL also count A1 = 1 reads and multi-strobe pulses: write then read, two writes, and any other combination. These figures are for comparison with earlier observations and MUST NOT affect the pass result.

#### Scenario: Whole-boot recording
- **WHEN** the check runs on a recording of a boot
- **THEN** it shows when traffic began, when reads occurred and how many pulses of each multi-strobe combination there were
