"""verify.py on made-up recordings: every idle-verification scenario."""
import contextlib
import io
import os
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "host"))
import recording  # noqa: E402
import verify  # noqa: E402

HZ = 150_000_000
MS = HZ // 1000
ALIVE = 100 * MS
IDLE = {0x238: 0x03A5, 0x239: 0x0417, 0x23A: 0x1246, 0x23B: 0x2D9F}


class Make:
    """Builds a recording's text from timed entries."""

    def __init__(self):
        self.items = []  # (ticks, order, "R"/"W", a1, data, same pulse)

    def entry(self, ticks, kind, a1, data, same=False):
        self.items.append((int(ticks), len(self.items), kind, a1, data, same))

    def access(self, ticks, register, data, kind="W", together=False):
        """An address write then the data, in two pulses or in one."""
        self.entry(ticks, "W", 1, register)
        self.entry(ticks + 135, kind, 0, data, together)

    def idle(self, start_s, end_s, values=IDLE, period_ms=10.0, skip=(),
             together=False):
        """Each register once a period, after ALIVE."""
        n = 0
        while True:
            for k, register in enumerate(sorted(values)):
                t = start_s * 1000 + n * period_ms + k * period_ms / 4
                if t >= end_s * 1000:
                    return
                if not any(r == register and a <= t / 1000 < b
                           for r, a, b in skip):
                    self.access(ALIVE + t * MS, register, values[register],
                                together=together)
            n += 1

    def text(self, complete=True, alive=True, **changed):
        lines = ["# eb16 recording version=0.1.0 tick_hz=150000000 "
                 "entry_capacity=32768", "# pins safe", "# armed"]
        if alive:
            lines.append(f"# event alive ticks={ALIVE} already_on=0")
        for seq, (t, _, kind, a1, data, same) in enumerate(sorted(self.items)):
            lines.append(f"{seq} {t} {kind} {a1} {data:04x}"
                         + (" +" if same else ""))
        n = len(self.items)
        c = dict(settled=1, ticks=10**10, pulses=n, writes=n, reads=0,
                 entries=n, nostrobe=0, long=0, overlap=0, brief=0, dropped=0,
                 lost=0, most_waiting=1, pio_pulses=n, pio_writes=n,
                 pio_reads=0)
        c.update(changed)
        if complete:
            lines.append("# end " + " ".join(f"{k}={v}" for k, v in c.items()))
        return "\n".join(lines) + "\n"


def good():
    m = Make()
    m.idle(1.14, 25.0)
    return m


class VerifyTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.tmp.name, "r.eb16rec")

    def tearDown(self):
        self.tmp.cleanup()

    def check(self, text, *arguments):
        with open(self.path, "w") as f:
            f.write(text)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = verify.main([self.path, *arguments])
        with open(self.path) as f:
            self.assertEqual(f.read(), text)  # left unchanged
        return status, out.getvalue()

    def paired(self, make):
        r = recording.Recording()
        for line in make.text().splitlines():
            r.add(line)
        return verify.pair(r.entries)

    def register_line(self, out, register):
        return next(l for l in out.splitlines()
                    if l.strip().startswith(f"0x{register:03X}:"))

    # Requirement: Entries are paired into register accesses

    def test_normal_pair(self):
        for together in (False, True):
            m = Make()
            m.access(1000, 0x238, 0x03A5, together=together)
            p = self.paired(m)
            self.assertEqual([(a.register, a.data, a.read) for a in p.accesses],
                             [(0x238, 0x03A5, False)])
            self.assertEqual(p.unpaired, [])

    def test_address_keeps_its_low_ten_bits_and_is_reused(self):
        m = Make()
        m.entry(10, "W", 1, 0xFE38)
        m.entry(20, "W", 0, 1)
        m.entry(30, "R", 0, 2)
        self.assertEqual([(a.register, a.data, a.read)
                          for a in self.paired(m).accesses],
                         [(0x238, 1, False), (0x238, 2, True)])

    def test_data_before_any_address(self):
        m = good()
        m.entry(5, "W", 0, 0x1234)
        m.entry(6, "R", 0, 0x5678)
        self.assertEqual(len(self.paired(m).unpaired), 2)
        status, out = self.check(m.text())
        self.assertIn("Unpaired: 2 entries", out)
        self.assertEqual(status, 0)

    # Requirement: A read with A1 = 1 is an address read-back

    def test_matching_readback(self):
        m = Make()
        m.entry(10, "W", 1, 0x0100)
        m.entry(20, "R", 1, 0x0100, same=True)
        m.entry(30, "R", 0, 0x0D05)
        p = self.paired(m)
        self.assertEqual((p.readbacks, p.readbacks_matching,
                          p.readbacks_differing, p.readbacks_no_address),
                         (1, 1, 0, 0))
        self.assertEqual([(a.register, a.read) for a in p.accesses],
                         [(0x100, True)])
        self.assertEqual(p.unpaired, [])

    def test_differing_readback_changes_nothing(self):
        m = Make()
        m.entry(10, "W", 1, 0x0100)
        m.entry(20, "R", 1, 0x03A5)
        m.entry(30, "W", 0, 7)
        p = self.paired(m)
        self.assertEqual(p.readbacks_differing, 1)
        self.assertEqual([(a.register, a.data) for a in p.accesses],
                         [(0x100, 7)])

    def test_readback_before_any_address(self):
        m = Make()
        m.entry(10, "R", 1, 0x0100)
        m.entry(20, "W", 0, 7)
        p = self.paired(m)
        self.assertEqual(p.readbacks_no_address, 1)
        self.assertEqual(len(p.unpaired), 1)  # it set no address

    def test_readbacks_do_not_affect_the_result(self):
        m = good()
        for i in range(5):
            m.entry(ALIVE + (20000 + i * 3) * MS + 60, "R", 1, 0x0001)
        status, out = self.check(m.text())
        self.assertEqual(status, 0)
        self.assertIn("reads with A1 = 1 (address read back): 5", out)
        self.assertIn("5 differ", out)

    # Requirement: Idle acceptance check

    def test_matching_recording(self):
        for together in (False, True):
            m = Make()
            m.idle(1.14, 25.0, together=together)
            status, out = self.check(m.text())
            self.assertEqual(status, 0, out)
            self.assertIn("RESULT: PASS", out)
            self.assertIn("other idle accesses: none", out)

    def test_order_does_not_matter(self):
        m = Make()
        for n in range(2400):
            order = sorted(IDLE, key=lambda r: (r * 7 + n * 5) % 11)
            for k, register in enumerate(order):
                m.access(ALIVE + (1140 + n * 10 + k * 0.1) * MS, register,
                         IDLE[register])
        self.assertEqual(self.check(m.text())[0], 0)

    def test_other_accesses_are_listed_not_failed(self):
        m = good()
        m.access(ALIVE + 20001 * MS, 0x180, 0x0001, kind="R")
        m.access(ALIVE + 20002 * MS, 0x100, 0x00AB)
        m.access(ALIVE + 20003 * MS, 0x238, 0xFFFF, kind="R")  # not a write
        status, out = self.check(m.text())
        self.assertEqual(status, 0, out)
        for text in ("R [0x180] = 0x0001", "W [0x100] = 0x00AB",
                     "R [0x238] = 0xFFFF"):
            self.assertIn(text, out)

    def assert_fails(self, make, register, why):
        status, out = self.check(make.text())
        self.assertEqual(status, 1, out)
        self.assertIn("RESULT: FAIL, the idle traffic does not match", out)
        self.assertIn(why, self.register_line(out, register))
        for r in IDLE:  # all four are shown, with counts and intervals
            self.assertIn("writes", self.register_line(out, r))
            self.assertIn("intervals", self.register_line(out, r))

    def test_register_absent(self):
        m = Make()
        m.idle(1.14, 25.0, skip=[(0x23A, 0, 99)])
        self.assert_fails(m, 0x23A, "never written")

    def test_one_wrong_value_among_many(self):
        m = good()
        m.access(ALIVE + 20001.1 * MS, 0x239, 0x0418)
        self.assert_fails(m, 0x239, "wrong value")
        self.assertIn("0x0418 x 1", self.check(m.text())[1])

    def test_wrong_period(self):
        for period in (7.5, 12.5, 20.0):
            m = Make()
            m.idle(1.14, 25.0, period_ms=period)
            self.assert_fails(m, 0x238, "median interval")

    def test_period_limits_are_inclusive(self):
        for period in (8.0, 12.0):
            m = Make()
            m.idle(1.14, 25.0, period_ms=period)
            self.assertEqual(self.check(m.text())[0], 0)

    def test_gap_in_the_middle(self):
        m = Make()
        m.idle(1.14, 25.0, skip=[(0x23B, 20.0, 20.06)])
        self.assert_fails(m, 0x23B, "gap over 50 ms")

    def test_short_gap_is_allowed(self):
        m = Make()
        m.idle(1.14, 25.0, skip=[(0x23B, 20.0, 20.03)])
        self.assertEqual(self.check(m.text())[0], 0)

    def test_register_stops_early_or_starts_late(self):
        for skip in ((0x238, 24.0, 99), (0x238, 0, 17.0)):
            m = Make()
            m.idle(1.14, 25.0, skip=[skip])
            self.assert_fails(m, 0x238, "gap over 50 ms")

    def test_switched_off_at_the_end_still_passes(self):
        # Recording runs on for 20 s after the last access.
        self.assertEqual(self.check(good().text(ticks=45 * HZ))[0], 0)

    def test_window_too_short(self):
        m = Make()
        m.idle(1.14, 19.9)  # under 5 s after the window's start at 15 s
        status, out = self.check(m.text())
        self.assertEqual(status, 2, out)
        self.assertIn("does not contain 5 s of idle traffic", out)
        self.assertNotIn("RESULT: PASS", out)

    def test_only_boot_no_entries(self):
        status, out = self.check(Make().text())
        self.assertEqual(status, 2, out)

    def test_window_can_be_moved(self):
        m = Make()
        m.idle(1.14, 12.0)
        self.assertEqual(self.check(m.text())[0], 2)
        self.assertEqual(self.check(m.text(), "--idle-from", "3")[0], 0)
        self.assertEqual(self.check(m.text(), "--idle-from", "3",
                                    "--idle-to", "7")[0], 2)

    def test_no_bus_alive_time_needs_a_start(self):
        m = good()
        status, out = self.check(m.text(alive=False))
        self.assertEqual(status, 2)
        self.assertIn("give --idle-from", out)
        self.assertEqual(
            self.check(m.text(alive=False), "--idle-from", "16")[0], 0)

    # Requirement: Expected values can be changed

    def test_default_values_are_stated(self):
        out = self.check(good().text())[1]
        self.assertIn("expected: 0x238 = 0x03A5, 0x239 = 0x0417, "
                      "0x23A = 0x1246, 0x23B = 0x2D9F", out)

    def test_other_values(self):
        values = dict(IDLE)
        values[0x239] = 0x1111
        values[0x23B] = 0x2222
        m = Make()
        m.idle(1.14, 25.0, values=values)
        self.assertEqual(self.check(m.text())[0], 1)
        status, out = self.check(m.text(), "--expect", "0x239=0x1111",
                                 "--expect", "0x23B=0x2222")
        self.assertEqual(status, 0, out)
        self.assertIn("0x239 = 0x1111", out)
        self.assertIn("0x23B = 0x2222", out)

    def test_bad_expect_is_refused(self):
        for bad in ("0x100=1", "0x238", "0x238=0x10000"):
            with contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit):
                    verify.main(["x", "--expect", bad])

    # Requirement: Incomplete recordings cannot pass

    def test_matching_but_incomplete(self):
        for text, why in (
                (good().text(complete=False), "final summary"),
                (good().text(lost=4), "readings ring was overrun"),
                (good().text(dropped=1), "discarded 1 entries"),
                (good().text().replace("\n7 ", "\n# 7 ", 1), "missing")):
            status, out = self.check(text)
            self.assertEqual(status, 1, out)
            self.assertIn("idle traffic: matches", out)
            self.assertIn("RESULT: FAIL, because the recording is incomplete",
                          out)
            self.assertIn(why, out.splitlines()[-1])

    def test_count_difference_is_a_warning_only(self):
        status, out = self.check(good().text(pio_writes=1))
        self.assertEqual(status, 0)
        self.assertIn("warning: write strobes", out)

    # Requirement: Boot summary

    def test_boot_summary(self):
        m = Make()
        # About 1.14 s: addresses written, then read back with their data.
        for i in range(32):
            t = ALIVE + (1140 + i * 0.01) * MS
            m.access(t, 0x100 + i, i * 0x0D05 & 0xFFFF)
        for i in range(32):
            t = ALIVE + (1141 + i * 0.01) * MS
            m.entry(t, "W", 1, 0x100 + i)
            m.entry(t + 135, "W", 0, 1)
            m.entry(t + 190, "R", 1, 0x100 + i, same=True)  # write then read
        m.entry(ALIVE + 1500 * MS, "W", 1, 0x180)
        m.entry(ALIVE + 1500 * MS + 60, "W", 0, 1, same=True)  # two writes
        for i in range(4):
            m.access(ALIVE + (8000 + i * 20) * MS, 0x180, 0, kind="R")
        m.idle(9.0, 25.0)
        out = self.check(m.text())[1]
        self.assertIn("first access 1.140 s after that", out)
        self.assertIn("counted together): 2", out)
        # The writes before the reads are in the same run: 64 and 64.
        self.assertRegex(out, r"1\.140 to +1\.141 s: 32 reads, 128 writes")
        self.assertRegex(out, r"8\.000 to +8\.060 s: 4 reads, 4 writes")
        self.assertIn("write then read 32, two writes 1, other 0", out)
        self.assertIn("reads with A1 = 1 (address read back): 32: 32 match",
                      out)

    def test_boot_figures_do_not_affect_the_result(self):
        # No reads and no boot traffic at all, but good idle traffic.
        status, out = self.check(good().text())
        self.assertEqual(status, 0)
        self.assertIn("counted together): 0", out)


if __name__ == "__main__":
    unittest.main()
