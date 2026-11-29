#!/usr/bin/env python3
"""Checks a saved recording against the sampler's known idle traffic.

Idle, the sampler writes registers 0x238 to 0x23B about every 10 ms each. The
values, measured by an independent capture, depend on the sampler's settings:
give others with --expect. The recording is only read. Standard library only.

Exit status: 0 pass; 1 fail; 2 the check could not be performed.
"""
import argparse
import sys
from dataclasses import dataclass, field
from statistics import median

import recording

DEFAULT_EXPECTED = {0x238: 0x03A5, 0x239: 0x0417, 0x23A: 0x1246,
                    0x23B: 0x2D9F}
MIN_WINDOW_S = 5.0
IDLE_AFTER_ALIVE_S = 15.0       # past the boot reads at about 8 s
MEDIAN_MS = (8.0, 12.0)
MAX_GAP_MS = 50.0
RUN_GAP_S = 0.002               # accesses closer than this make one run
BURST_GAP_S = 0.5               # runs with reads this close make one burst


@dataclass
class Access:
    ticks: int
    read: bool
    register: int
    data: int


@dataclass
class Paired:
    accesses: list = field(default_factory=list)  # A1 = 0, with an address
    unpaired: list = field(default_factory=list)  # A1 = 0, before any address
    readbacks: int = 0                  # reads with A1 = 1
    readbacks_matching: int = 0
    readbacks_differing: int = 0
    readbacks_no_address: int = 0


def pair(entries):
    """Pairs A1 = 0 entries with the address last written with A1 = 1.

    Entries are taken in order, whether or not they share a pulse.
    """
    result, address = Paired(), None
    for e in entries:
        if e.a1 and not e.read:
            address = e.data & 0x3FF
        elif e.a1:
            # Reads the address back: never changes it.
            result.readbacks += 1
            if address is None:
                result.readbacks_no_address += 1
            elif e.data & 0x3FF == address:
                result.readbacks_matching += 1
            else:
                result.readbacks_differing += 1
        elif address is None:
            result.unpaired.append(e)
        else:
            result.accesses.append(Access(e.ticks, e.read, address, e.data))
    return result


def idle_check(rec, paired, expected, start_s, end_s):
    """Returns (None if it cannot be performed, else passed), and a report."""
    hz = rec.tick_hz
    lines = ["expected: " + ", ".join(
        f"0x{r:03X} = 0x{v:04X}" for r, v in sorted(expected.items()))]
    if not rec.entries or not hz:
        return None, lines + ["there are no entries"]

    # The window ends at the last access, not when recording stopped: a
    # sampler that is silent, or switched off, is not idle traffic.
    start = int(start_s * hz)
    last = max(e.ticks for e in rec.entries)
    end = last if end_s is None else min(last, int(end_s * hz))
    length = (end - start) / hz
    lines.append(f"idle window: {start / hz:.3f} s to {end / hz:.3f} s after "
                 f"arming ({max(length, 0):.3f} s)")
    if length < MIN_WINDOW_S:
        return None, lines + [
            f"the recording does not contain {MIN_WINDOW_S:g} s of idle "
            "traffic"]

    inside = [a for a in paired.accesses if start <= a.ticks <= end]
    passed = True
    for register, value in sorted(expected.items()):
        writes = [a for a in inside if a.register == register and not a.read]
        seen = {}
        for a in writes:
            seen[a.data] = seen.get(a.data, 0) + 1
        problems = []
        if not writes:
            problems.append("never written")
        if any(v != value for v in seen):
            problems.append("wrong value")
        text = ", ".join(f"0x{v:04X} x {n}" for v, n in sorted(seen.items()))
        times = [a.ticks for a in writes]
        steps = [(b - a) * 1000 / hz for a, b in zip(times, times[1:])]
        # A register that stops or starts late leaves a gap at an edge.
        edges = ([(times[0] - start) * 1000 / hz,
                  (end - times[-1]) * 1000 / hz] if times else [])
        if steps:
            middle = median(steps)
            largest = max(steps + edges)
            intervals = (f"intervals min {min(steps):.2f}, median "
                         f"{middle:.2f}, max {max(steps):.2f} ms; longest gap "
                         f"including the window's ends {largest:.2f} ms")
            if not MEDIAN_MS[0] <= middle <= MEDIAN_MS[1]:
                problems.append(f"median interval outside {MEDIAN_MS[0]:g} to "
                                f"{MEDIAN_MS[1]:g} ms")
            if largest > MAX_GAP_MS:
                problems.append(f"a gap over {MAX_GAP_MS:g} ms")
        else:
            intervals = "intervals: none to measure"
            if writes:
                problems.append("written only once")
        passed = passed and not problems
        lines.append(f"  0x{register:03X}: {len(writes)} writes"
                     + (f" ({text})" if text else "") + f"; {intervals}"
                     + ("  <-- " + ", ".join(problems) if problems else ""))

    others = {}
    for a in inside:
        if a.read or a.register not in expected:
            key = ("R" if a.read else "W", a.register, a.data)
            others[key] = others.get(key, 0) + 1
    if others:
        lines.append(f"other idle accesses (not part of the result): "
                     f"{sum(others.values())}")
        for (kind, register, data), n in sorted(others.items())[:40]:
            lines.append(f"  {kind} [0x{register:03X}] = 0x{data:04X} x {n}")
        if len(others) > 40:
            lines.append(f"  ... and {len(others) - 40} more kinds")
    else:
        lines.append("other idle accesses: none")
    return passed, lines


def pulses(entries):
    """The entries grouped by the /FXCS pulse they shared."""
    group = []
    previous = None
    for e in entries:
        # A marker only joins an entry to the one numbered just before it.
        if group and e.same_pulse and e.seq == previous + 1:
            group.append(e)
        else:
            if group:
                yield group
            group = [e]
        previous = e.seq
    if group:
        yield group


def boot_summary(rec, paired):
    """What happened after the bus came alive. Never affects the result."""
    hz = rec.tick_hz
    lines = []
    multi = {"write then read": 0, "two writes": 0, "other": 0}
    for group in pulses(rec.entries):
        if len(group) < 2:
            continue
        kinds = "".join("R" if e.read else "W" for e in group)
        name = {"WR": "write then read", "WW": "two writes"}.get(kinds, "other")
        multi[name] += 1

    if rec.alive_ticks is None:
        lines.append("the bus-alive time is not known: times are from arming")
        zero = 0
    else:
        zero = rec.alive_ticks
        lines.append(f"bus alive {zero / hz:.3f} s after arming"
                     + (" (the sampler was already on: not a power-on time)"
                        if rec.already_on else ""))
    if not rec.entries or not hz:
        return lines + ["no accesses"]
    lines.append(f"first access {(rec.entries[0].ticks - zero) / hz:.3f} s "
                 "after that")

    # Runs of closely spaced accesses; bursts are the runs with reads, those
    # near each other taken together.
    runs, run = [], [rec.entries[0]]
    for e in rec.entries[1:]:
        if e.ticks - run[-1].ticks > RUN_GAP_S * hz:
            runs.append(run)
            run = []
        run.append(e)
    runs.append(run)
    bursts = []
    for run in (r for r in runs if any(e.read for e in r)):
        reads = sum(e.read for e in run)
        item = [run[0].ticks, run[-1].ticks, reads, len(run) - reads]
        if bursts and item[0] - bursts[-1][1] <= BURST_GAP_S * hz:
            bursts[-1][1] = item[1]
            bursts[-1][2] += item[2]
            bursts[-1][3] += item[3]
        else:
            bursts.append(item)
    lines.append(f"bursts with reads (runs with no gap over "
                 f"{RUN_GAP_S * 1000:g} ms, those within {BURST_GAP_S:g} s "
                 f"counted together): {len(bursts)}")
    for first, final, reads, writes in bursts[:40]:
        lines.append(f"  {(first - zero) / hz:8.3f} to "
                     f"{(final - zero) / hz:8.3f} s: {reads} reads, "
                     f"{writes} writes")
    if len(bursts) > 40:
        lines.append(f"  ... and {len(bursts) - 40} more")
    total_reads = sum(e.read for e in rec.entries)
    lines.append(f"in all: {len(rec.entries) - total_reads} writes, "
                 f"{total_reads} reads")
    lines.append("pulses with more than one entry: " + ", ".join(
        f"{name} {n}" for name, n in multi.items()))
    lines.append(f"reads with A1 = 1 (address read back): {paired.readbacks}: "
                 f"{paired.readbacks_matching} match the current address, "
                 f"{paired.readbacks_differing} differ, "
                 f"{paired.readbacks_no_address} came before any address")
    return lines


def verify(path, expected, idle_from=None, idle_to=None, say=print):
    """Checks the recording in `path`. Returns the exit status."""
    rec = recording.load(path)
    paired = pair(rec.entries)

    reasons = rec.incomplete_reasons()
    say("Completeness: " + ("INCOMPLETE" if reasons else "complete"))
    for reason in reasons:
        say("  " + reason)
    for warning in rec.count_warnings():
        say("  warning: " + warning)
    say(f"  {len(rec.entries)} entries")
    if paired.unpaired:
        say(f"Unpaired: {len(paired.unpaired)} entries with A1 = 0 before any "
            "address, not assigned to a register")
    else:
        say("Unpaired: none")

    say("")
    say("Boot summary (does not affect the result)")
    for line in boot_summary(rec, paired):
        say("  " + line)

    # Idle times count from bus-alive; without it a start must be given.
    zero = (rec.alive_ticks or 0) / rec.tick_hz if rec.tick_hz else 0
    say("")
    say("Idle check")
    if rec.alive_ticks is None and idle_from is None:
        passed, lines = None, [
            "the bus-alive time is not known: give --idle-from"]
    else:
        start = zero + (IDLE_AFTER_ALIVE_S if idle_from is None else idle_from)
        end = None if idle_to is None else zero + idle_to
        passed, lines = idle_check(rec, paired, expected, start, end)
    for line in lines:
        say("  " + line)
    say("  idle traffic: " + {True: "matches", False: "DOES NOT MATCH",
                             None: "CANNOT BE CHECKED"}[passed])

    say("")
    if reasons:
        say("RESULT: FAIL, because the recording is incomplete: "
            + "; ".join(reasons))
        return 1
    if passed is None:
        say("RESULT: not passed; the idle check could not be performed")
        return 2
    say("RESULT: PASS" if passed else
        "RESULT: FAIL, the idle traffic does not match")
    return 0 if passed else 1


def parse_expect(text):
    try:
        register, value = (int(part, 0) for part in text.split("="))
    except ValueError:
        raise argparse.ArgumentTypeError(
            f"'{text}' is not REGISTER=VALUE, such as 0x238=0x03A5") from None
    if register not in DEFAULT_EXPECTED or not 0 <= value <= 0xFFFF:
        raise argparse.ArgumentTypeError(
            f"'{text}': the register must be 0x238 to 0x23B and the value 16 "
            "bits")
    return register, value


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("recording", help="a file saved by record.py")
    parser.add_argument("--expect", action="append", default=[],
                        type=parse_expect, metavar="REGISTER=VALUE",
                        help="an expected idle value, in place of the default")
    parser.add_argument("--idle-from", type=float, metavar="SECONDS",
                        help="start of the idle window, after bus-alive "
                             f"(default {IDLE_AFTER_ALIVE_S:g})")
    parser.add_argument("--idle-to", type=float, metavar="SECONDS",
                        help="end of the idle window, after bus-alive "
                             "(default: the last access)")
    args = parser.parse_args(argv)
    try:
        return verify(args.recording,
                      {**DEFAULT_EXPECTED, **dict(args.expect)},
                      args.idle_from, args.idle_to)
    except OSError as error:
        print(f"cannot read the recording: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
