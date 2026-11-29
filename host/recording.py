"""A recording: the lines the recorder sends, which are also the saved file.

Shared by record.py and verify.py. Standard library only. The line formats are
described in firmware/src/session.h.
"""
import re
from dataclasses import dataclass, field

ENTRY = re.compile(r"^(\d+) (\d+) ([RW]) ([01]) ([0-9a-f]{4})( \+)?$")
HEADER = "# eb16 recording "
KEY_VALUE = re.compile(r"(\w+)=(0x[0-9a-fA-F]+|\d+(?![\d.]))")
VERSION = re.compile(r"\bversion=(\S+)")

# What the recorder's final summary must hold.
SUMMARY_KEYS = (
    "ticks", "pulses", "writes", "reads", "entries", "nostrobe", "long",
    "overlap", "brief", "dropped", "lost", "most_waiting", "pio_pulses",
    "pio_writes", "pio_reads")

LOST_BITS = {
    0x01: "the reading queue stalled",
    0x02: "the pulse-time queue stalled",
    0x04: "the readings ring was overrun",
    0x08: "the pulse-time ring was overrun",
    0x10: "readings and pulse times did not match",
}


@dataclass
class Entry:
    seq: int
    ticks: int
    read: bool
    a1: int
    data: int
    same_pulse: bool


def values(line):
    """The key=value numbers in a line."""
    return {k: int(v, 0) for k, v in KEY_VALUE.findall(line)}


@dataclass
class Recording:
    entries: list = field(default_factory=list)
    tick_hz: int = 0
    version: str = ""
    pin_lines: list = field(default_factory=list)
    summary: dict = None       # the recorder's "# end" line
    alive_ticks: int = None
    already_on: bool = False
    lost: int = 0              # LOST_* bits reported at any time
    dropped: int = 0           # the highest count reported
    missing: int = 0           # entry numbers that never arrived
    bad_lines: list = field(default_factory=list)
    out_of_order: int = 0
    next_seq: int = 0

    def add(self, line):
        """Takes in one line, without its newline."""
        match = ENTRY.match(line)
        if match:
            self._add_entry(match)
            return
        if not line.startswith("#"):
            if line:
                self.bad_lines.append(line)
            return
        if line.startswith(HEADER):
            version = VERSION.search(line)
            self.version = version[1] if version else ""
            self.tick_hz = values(line).get("tick_hz", 0)
        elif line.startswith("# pin"):
            self.pin_lines.append(line)
        elif line.startswith(("# status ", "# end ", "# event ")):
            found = values(line)
            if "alive_ticks" in found or line.startswith("# event alive "):
                self.alive_ticks = found.get("alive_ticks", found.get("ticks"))
                self.already_on = bool(found.get("already_on"))
            self.lost |= found.get("lost", 0)
            self.dropped = max(self.dropped, found.get("dropped", 0))
            if line.startswith("# end "):
                if all(k in found for k in SUMMARY_KEYS):
                    self.summary = found
                else:
                    self.bad_lines.append(line)

    def _add_entry(self, match):
        seq = int(match[1])
        if seq < self.next_seq:
            self.out_of_order += 1
        else:
            self.missing += seq - self.next_seq
            self.next_seq = seq + 1
        self.entries.append(Entry(
            seq, int(match[2]), match[3] == "R", int(match[4]),
            int(match[5], 16), match[6] is not None))

    def missing_in_all(self):
        """Missing entry numbers, including any after the last received."""
        if self.summary is None:
            return self.missing
        return self.missing + max(0, self.summary["entries"] - self.next_seq)

    def incomplete_reasons(self):
        """Why the recording is incomplete; empty if it is complete."""
        reasons = []
        if self.lost:
            what = [t for bit, t in LOST_BITS.items() if self.lost & bit]
            reasons.append("captured bus data was lost: "
                           + (", ".join(what) or f"0x{self.lost:02x}"))
        if self.dropped:
            reasons.append(f"the recorder discarded {self.dropped} entries")
        if self.missing_in_all():
            reasons.append(f"{self.missing_in_all()} entry numbers are missing")
        if self.out_of_order:
            reasons.append(f"{self.out_of_order} entries are repeated or out "
                           "of order")
        if self.bad_lines:
            reasons.append(f"{len(self.bad_lines)} lines could not be read")
        if self.summary is None:
            reasons.append("the recorder's final summary was not received")
        if not self.tick_hz:
            reasons.append("the recording's header was not received")
        return reasons

    def count_warnings(self):
        """Where the independent counts differ from the recorder's."""
        if self.summary is None:
            return []
        s = self.summary
        return [
            f"{name}: the independent count is {s['pio_' + key]} but the "
            f"recorder's is {s[key]}"
            for key, name in (("pulses", "pulses"),
                              ("writes", "write strobes"),
                              ("reads", "read strobes"))
            if s["pio_" + key] != s[key]
        ]

    def counts_report(self):
        """The counts, as lines to show."""
        s = self.summary
        if s is None:
            return [f"entries received: {len(self.entries)}"]
        return [
            f"entries: {len(self.entries)} received, {s['entries']} recorded, "
            f"{s['dropped']} discarded",
            f"recorder: {s['pulses']} pulses, {s['writes']} write strobes, "
            f"{s['reads']} read strobes",
            f"independent: {s['pio_pulses']} pulses, {s['pio_writes']} write "
            f"strobes, {s['pio_reads']} read strobes",
            f"rejected: {s['nostrobe']} pulses with no strobe, {s['long']} "
            f"overlong pulses, {s['overlap']} overlaps, {s['brief']} brief "
            "strobes",
            f"largest capture backlog: {s['most_waiting']} of 8192 readings",
        ]


def load(path):
    """Reads a saved recording. A last line cut short counts as unreadable."""
    recording = Recording()
    with open(path, "r", encoding="ascii", errors="replace") as f:
        text = f.read()
    lines = text.split("\n")
    if lines[-1]:  # no newline at the end: the line was not finished
        recording.bad_lines.append(lines[-1])
    for line in lines[:-1]:
        recording.add(line)
    return recording
