# recording-transfer Specification

## Purpose

Gets a recording from the recorder to a file on the laptop and makes clear whether that file holds everything that was captured.

## Requirements

### Requirement: Recording is controlled from the laptop
The laptop tool SHALL start a new recording, tell the user when the recorder is armed, and stop the recording on user request or after a chosen duration. Each recording SHALL start with an empty buffer and zeroed counters. Recording length MUST NOT be limited to a fixed number of entries while the laptop keeps reading.

#### Scenario: Whole boot
- **WHEN** the user starts the tool, switches the sampler on after it says it is armed, and stops it after the sampler is idle
- **THEN** the saved file covers the time from before power-on until the stop

#### Scenario: No recorder attached
- **WHEN** the tool cannot find or talk to the recorder
- **THEN** it exits with an error and does not report a recording

### Requirement: Recording file
The tool SHALL save each recording as a plain-text file containing every received entry in capture order with a sequence number, timestamp, direction, A1, 16-bit data and same-pulse marker, together with the recorder's firmware version, pin report, bus-alive time and counters. It SHALL write data as it arrives and MUST NOT overwrite an existing file.

#### Scenario: Interrupted recording
- **WHEN** the tool or the USB connection stops unexpectedly
- **THEN** what had been received remains in the file

#### Scenario: Existing file
- **WHEN** the requested output file already exists
- **THEN** the tool refuses to start and leaves it unchanged

### Requirement: Completeness is stated
When a recording ends, the tool SHALL report whether it is complete. A recording MUST be marked incomplete if the recorder lost captured bus data or discarded entries, a sequence number is missing, or the recorder's final summary was not received. The tool SHALL show the largest capture backlog and the entry, rejection, recorder and independent counts, and warn when an independent count of pulses, write strobes or read strobes differs from the recorder's.

#### Scenario: Clean recording
- **WHEN** no captured data was lost, nothing was discarded, sequence numbers are continuous and the final summary arrived
- **THEN** the tool reports the recording as complete and exits successfully

#### Scenario: Missing data
- **WHEN** any of the incompleteness conditions holds
- **THEN** the tool reports the recording as incomplete, says why, and exits with a failure status

#### Scenario: Counts differ in an otherwise clean recording
- **WHEN** an independent count differs from the recorder's but no incompleteness condition holds
- **THEN** the tool warns, showing both figures, and still reports the recording as complete
