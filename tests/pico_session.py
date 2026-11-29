"""Tests the recorder's USB protocol on a real Pico, from the laptop's side.

Sampler off. Standard library only; Linux.

  pico_session.py runs     with the recorder firmware: two start/stop runs
  pico_session.py flood    with the bench firmware: the reader stops reading
  pico_session.py burst    with the bench firmware: 700 pulses within 2 ms
  pico_session.py heavy    with the bench firmware: 3 million changes a second

The port is the first /dev/ttyACM*, or the second argument.
"""
import glob
import os
import re
import select
import sys
import termios
import time
import tty

ENTRY = re.compile(r"^(\d+) (\d+) ([RW]) ([01]) ([0-9a-f]{4})( \+)?$")
LIMIT_CYCLES = 30  # 200 ns at 150 MHz
BACKLOG_LIMIT = 6144  # three quarters of the 8192-slot readings ring


class Port:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)
        termios.tcflush(self.fd, termios.TCIOFLUSH)
        self.buffer = b""
        self.lines = []  # everything received

    def send(self, text):
        os.write(self.fd, (text + "\n").encode())

    def read_for(self, seconds, until=None):
        """Reads until a line starts with `until`, or for `seconds`."""
        end = time.time() + seconds
        while time.time() < end:
            while b"\n" in self.buffer:
                raw, self.buffer = self.buffer.split(b"\n", 1)
                line = raw.decode(errors="replace").rstrip("\r")
                self.lines.append(line)
                if until and line.startswith(until):
                    return line
            if select.select([self.fd], [], [], 0.05)[0]:
                self.buffer += os.read(self.fd, 65536)
        if until:
            sys.exit(f"FAIL: no line starting '{until}' within {seconds} s")


def fields(line):
    return {k: int(v, 0) for k, v in re.findall(r"(\w+)=(0x[0-9a-f]+|\d+)\b", line)}


failures = []


def check(ok, what):
    print(("  ok     " if ok else "  FAILED ") + what)
    if not ok:
        failures.append(what)


def runs(port):
    summaries = []
    for number, seconds in ((1, 3.5), (2, 2.5)):
        port.lines.clear()
        port.send("start")
        port.read_for(5, "# armed")
        if number == 1:
            port.send("start")
            port.read_for(3, "# refused: already recording")
        port.read_for(seconds)
        port.send("stop")
        end = port.read_for(5, "# end ")
        text = port.lines
        print(f"run {number}:")
        for line in text:
            if not line.startswith("# pin gp"):
                print("   ", line)
        check(any(l.startswith("# eb16 recording version=") for l in text),
              "header with version")
        pins = [l for l in text if l.startswith("# pin gp")]
        check(len(pins) == 20 and all(l.endswith(" ok") for l in pins)
              and "# pins safe" in text, "pin report: 20 pins safe")
        check(sum(l.startswith("# status ") for l in text) >= int(seconds) - 1,
              "status about once a second")
        check(not any(ENTRY.match(l) for l in text),
              "no entries with the sampler off")
        f = fields(end)
        zero = ("pulses", "writes", "reads", "entries", "dropped", "lost",
                "pio_pulses", "pio_writes", "pio_reads")
        check(all(f[k] == 0 for k in zero) and "alive_ticks" not in f,
              "final summary: all counts zero, nothing lost, bus not alive")
        summaries.append(f)
    a, b = (s["ticks"] / 150e6 for s in summaries)
    check(3.4 < a < 4.5 and 2.4 < b < 3.4,
          f"time restarts with each recording ({a:.2f} s, then {b:.2f} s)")
    port.lines.clear()
    port.send("stop")
    port.read_for(3, "# refused: not recording")
    port.send("nonsense")
    port.read_for(3, "# refused: unknown command")
    check(True, "stop when idle and an unknown command are refused")


def generated(port, name, pause):
    """Records while the bench generates `name`, and checks every line."""
    port.send("")
    os.write(port.fd, b"S")
    port.read_for(5, "# bench session")
    port.lines.clear()
    port.send("start")
    port.read_for(5, "# armed")
    port.send(f"gen {name}")
    header = port.read_for(5, "# bench " + name)
    info = fields(header)
    n = info["pattern_entries"]
    expected = []
    while len(expected) < n:
        line = port.read_for(5, "# expect ")
        expected.append(tuple(map(int, line.split()[2:])))
    if name == "burst":
        info.update(fields(port.read_for(5, "# bench burst_blocks")))
    if pause:
        print(f"  not reading for {pause} s")
        time.sleep(pause)
    port.read_for(60, "# bench generated")
    port.read_for(3)  # let it send what is queued
    port.send("stop")
    end = port.read_for(60, "# end ")
    port.send("exit")
    port.read_for(5, "# END")

    f = fields(end)
    print("   ", header)
    print("   ", end)
    repeats = info["repeats"]
    total = repeats * n
    got = [m for m in map(ENTRY.match, port.lines) if m]
    bad = timing = 0
    spread = 0
    first = {}
    low, high = {}, {}
    previous = -1
    gaps = 0
    for m in got:
        seq, ticks = int(m[1]), int(m[2])
        if seq <= previous:
            bad += 1
        gaps += seq - previous - 1
        previous = seq
        repeat, k = divmod(seq, n)
        flags, d, cycle = expected[k]
        want = ("R" if flags & 1 else "W", "0", d << 2, bool(flags & 4))
        if (m[3], m[4], int(m[5], 16), m[6] is not None) != want:
            bad += 1
        if repeat not in first:
            first[repeat] = (ticks, cycle)
            low[repeat] = high[repeat] = 0
        error = (ticks - first[repeat][0]) - (cycle - first[repeat][1])
        low[repeat] = min(low[repeat], error)
        high[repeat] = max(high[repeat], error)
        spread = max(spread, high[repeat] - low[repeat])
    gaps += total - 1 - previous  # missing at the end

    check(bad == 0, f"all {len(got)} entries received are as generated, in order")
    check(spread <= LIMIT_CYCLES,
          f"times within {spread * 1000 // 150} ns of those generated (limit 200)")
    check(f["lost"] == 0 and not any(l.startswith("# event lost") for l in port.lines),
          "no captured data lost")
    check(f["entries"] == total and f["pulses"] == repeats * info["pattern_pulses"],
          f"decoder: {f['pulses']} pulses and {f['entries']} entries, as sent")
    check(len(got) + f["dropped"] == total and gaps == f["dropped"],
          f"every entry is received or counted as dropped: {len(got)} + "
          f"{f['dropped']} = {total}; missing entry numbers {gaps}")
    check(f["pio_pulses"] == f["pulses"] and f["pio_reads"] >= f["reads"]
          and f["pio_writes"] >= f["writes"], "independent counts agree on pulses")
    print(f"    highest backlog: {f['most_waiting']} readings of 8192")
    check(f["most_waiting"] <= BACKLOG_LIMIT,
          f"never more than {BACKLOG_LIMIT} readings waiting")
    return f, info, got


def main():
    mode = sys.argv[1]
    port = Port(sys.argv[2] if len(sys.argv) > 2
                else sorted(glob.glob("/dev/ttyACM*"))[0])
    if mode == "runs":
        runs(port)
    elif mode == "flood":
        f, _, _ = generated(port, "flood", pause=5)
        check(f["dropped"] > 0, "the stopped reader caused drops, and they are counted")
    else:
        f, info, _ = generated(port, mode, pause=0)
        check(f["dropped"] == 0, "no entry dropped")
        # These patterns have nothing the counts should differ over.
        check((f["pio_writes"], f["pio_reads"]) == (f["writes"], f["reads"])
              and f["brief"] == f["overlap"] == f["long"] == 0,
              "write and read counts equal the independent ones; nothing rejected")
        if mode == "burst":
            blocks = info["burst_blocks"]
            # pattern_us is rounded down: allow for that in every block.
            longest = blocks * (info["pattern_us"] + 1)
            check(blocks * info["pattern_pulses"] == 700 and longest <= 2000,
                  f"each burst: 700 pulses in under {longest} us "
                  f"({info['repeats'] // blocks} bursts)")
        else:
            check(info["pattern_us"] * info["repeats"] >= 100000,
                  "3 million changes a second for "
                  f"{info['pattern_us'] * info['repeats'] // 1000} ms")
    print(f"VERDICT {mode}: " + ("FAIL" if failures else "pass"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
