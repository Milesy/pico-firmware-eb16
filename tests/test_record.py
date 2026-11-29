"""record.py against a made-up recorder: every recording-transfer scenario."""
import io
import os
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "host"))
import record  # noqa: E402
import recording  # noqa: E402

HEAD = ["# eb16 recording version=0.1.0 tick_hz=150000000 entry_capacity=32768",
        "# pin gp2 pad=0x0d2 oe=0 ok", "# pins safe",
        "# clock configured_hz=150000000 measured_khz=150000 ok", "# armed"]


def counts(what="end", entries=3, **changed):
    c = dict(settled=1, ticks=900000, pulses=3, writes=2, reads=1,
             entries=entries, nostrobe=0, long=0, overlap=0, brief=0,
             dropped=0, lost=0, most_waiting=12, pio_pulses=3, pio_writes=2,
             pio_reads=1, alive_ticks=1500, already_on=0)
    c.update(changed)
    c["lost"] = f"0x{c['lost']:02x}"
    return f"# {what} " + " ".join(f"{k}={v}" for k, v in c.items())


ENTRIES = ["0 2000 W 1 0238", "1 2135 W 0 03a5", "2 2200 R 0 ffff +"]


class FakeRecorder:
    """A port. Answers "start" with `script`, and "stop" with `ending`.

    Each read gives the next chunk, so lines can be split anywhere. An
    exception in the script is raised when reached. Time passes by itself.
    """

    def __init__(self, script, ending=None, chunk=17):
        self.script, self.ending, self.chunk = script, ending, chunk
        self.queue = []
        self.written = b""
        self.now = 0.0

    def feed(self, items):
        data = b""

        def split():
            self.queue.extend(data[i:i + self.chunk]
                              for i in range(0, len(data), self.chunk))

        for item in items:
            if isinstance(item, BaseException) or callable(item):
                split()
                data = b""
                self.queue.append(item)
            else:
                data += (item + "\n").encode()
        split()

    def write(self, data):
        self.written += data
        for command in data.split(b"\n"):
            if command == b"start" and self.script is not None:
                self.feed(self.script)
                self.script = None
            elif command == b"stop" and self.ending is not None:
                self.feed(self.ending)

    def read(self, size):
        self.now += 0.01
        if not self.queue:
            return b""
        item = self.queue.pop(0)
        if isinstance(item, BaseException):
            raise item
        if callable(item):
            item()
            return b""
        return item

    def clock(self):
        return self.now


class RecordTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.tmp.name, "boot.eb16rec")
        self.said = []

    def tearDown(self):
        self.tmp.cleanup()

    def run_record(self, fake, **kwargs):
        kwargs.setdefault("duration", 1.0)
        return record.record(fake, self.path, say=self.said.append,
                             clock=fake.clock, **kwargs)

    def text(self):
        with open(self.path) as f:
            return f.read()

    def said_text(self):
        return "\n".join(self.said)

    # Requirement: Recording is controlled from the laptop

    def test_whole_boot_with_duration(self):
        fake = FakeRecorder(
            HEAD + ["# event alive ticks=1500 already_on=0"] + ENTRIES,
            [counts()])
        self.assertEqual(self.run_record(fake), 0)
        self.assertIn("Armed: switch the sampler on now", self.said_text())
        self.assertIn(b"start\n", fake.written)
        self.assertIn(b"stop\n", fake.written)
        self.assertIn("The recording is complete.", self.said_text())

    def test_stop_on_request(self):
        asked = []
        fake = FakeRecorder(HEAD + ENTRIES + [lambda: asked.append(True)],
                            [counts()])
        self.assertEqual(self.run_record(fake, duration=None,
                                         stop_requested=lambda: bool(asked)), 0)

    def test_length_is_not_limited(self):
        many = [f"{i} {1000 + i * 150} W 0 {i & 0xffff:04x}"
                for i in range(100000)]
        fake = FakeRecorder(HEAD + many, [counts(entries=100000)], chunk=4096)
        self.assertEqual(self.run_record(fake, duration=7.0), 0)
        self.assertEqual(len(recording.load(self.path).entries), 100000)

    def test_no_recorder_attached(self):
        fake = FakeRecorder(None)
        with self.assertRaises(record.CannotRecord):
            self.run_record(fake)
        self.assertFalse(os.path.exists(self.path))
        self.assertNotIn("Saved", self.said_text())

    def test_other_firmware_talking(self):
        fake = FakeRecorder(["hello", "# something else"])
        with self.assertRaises(record.CannotRecord):
            self.run_record(fake)
        self.assertFalse(os.path.exists(self.path))

    def test_port_failing_at_once(self):
        class Broken:
            now = 0.0

            def write(self, data):
                raise OSError("unplugged")

            def read(self, size):
                return b""

            def clock(self):
                return 0.0

        with self.assertRaises(record.CannotRecord):
            self.run_record(Broken())

    def test_recorder_left_running_is_stopped_first(self):
        class Left(FakeRecorder):
            starts = 0

            def write(self, data):
                self.written += data
                if b"start" in data:
                    self.starts += 1
                    self.feed(["# refused: already recording"]
                              if self.starts == 1 else HEAD + ENTRIES)
                elif b"stop" in data:
                    self.feed([counts()])

        fake = Left(None)
        self.assertEqual(self.run_record(fake), 0)
        self.assertEqual(fake.starts, 2)
        self.assertEqual(len(recording.load(self.path).entries), 3)

    def test_unsafe_pin_refusal(self):
        fake = FakeRecorder([HEAD[0], "# pin gp7 pad=0x04e oe=0 UNSAFE pull-up",
                             "# refused: unsafe pins or wrong clock"])
        self.assertEqual(self.run_record(fake), 2)
        self.assertIn("refused", self.said_text())
        self.assertIn("gp7", self.said_text())
        self.assertNotIn("The recording is complete", self.said_text())

    # Requirement: Recording file

    def test_file_contents(self):
        stream = HEAD + ENTRIES
        fake = FakeRecorder(stream, [counts()])
        self.run_record(fake)
        self.assertEqual(self.text().split("\n"),
                         stream + [counts(), "# host complete=1", ""])
        r = recording.load(self.path)
        self.assertEqual(r.version, "0.1.0")
        self.assertEqual(r.pin_lines[0], HEAD[1])
        self.assertEqual(r.alive_ticks, 1500)
        self.assertEqual(r.summary["pulses"], 3)
        e = r.entries[2]
        self.assertEqual((e.seq, e.ticks, e.read, e.a1, e.data, e.same_pulse),
                         (2, 2200, True, 0, 0xffff, True))
        self.assertEqual(r.incomplete_reasons(), [])

    def test_data_is_written_as_it_arrives(self):
        seen = []
        fake = FakeRecorder(
            HEAD + ENTRIES + [lambda: seen.append(self.text())], [counts()])
        self.run_record(fake)
        self.assertIn(ENTRIES[2], seen[0])

    def test_interrupted_by_the_connection(self):
        fake = FakeRecorder(HEAD + ENTRIES[:2] + [OSError("device gone")])
        self.assertEqual(self.run_record(fake), 1)
        self.assertIn(ENTRIES[1], self.text())
        self.assertIn("# host complete=0", self.text())
        self.assertIn("connection failed", self.said_text())

    def test_interrupted_by_the_user_twice(self):
        fake = FakeRecorder(HEAD + ENTRIES + [KeyboardInterrupt()])
        self.assertEqual(self.run_record(fake), 1)
        self.assertIn(ENTRIES[2], self.text())

    def test_tool_killed_leaves_what_was_received(self):
        fake = FakeRecorder(HEAD + ENTRIES + [SystemExit("killed")])
        with self.assertRaises(SystemExit):
            self.run_record(fake)
        self.assertIn(ENTRIES[2], self.text())
        self.assertTrue(recording.load(self.path).incomplete_reasons())

    def test_existing_file(self):
        with open(self.path, "w") as f:
            f.write("keep me\n")
        fake = FakeRecorder(HEAD, [counts()])
        with self.assertRaises(record.CannotRecord):
            self.run_record(fake)
        self.assertEqual(self.text(), "keep me\n")
        self.assertEqual(fake.written, b"")  # the recorder was not started

    def test_existing_file_from_the_command_line(self):
        with open(self.path, "w") as f:
            f.write("keep me\n")
        old, sys.stderr = sys.stderr, io.StringIO()
        try:
            self.assertEqual(record.main([self.path]), 2)
        finally:
            sys.stderr = old
        self.assertEqual(self.text(), "keep me\n")

    # Requirement: Completeness is stated

    def assert_incomplete(self, entries, end, why):
        fake = FakeRecorder(HEAD + entries, None if end is None else [end])
        self.assertEqual(self.run_record(fake), 1)
        self.assertIn("INCOMPLETE", self.said_text())
        self.assertIn(why, self.said_text())
        self.assertIn("# host complete=0", self.text())

    def test_entries_discarded(self):
        self.assert_incomplete(ENTRIES, counts(entries=5, dropped=2),
                               "discarded 2 entries")

    def test_captured_data_lost(self):
        self.assert_incomplete(ENTRIES, counts(lost=0x04),
                               "readings ring was overrun")

    def test_loss_reported_only_in_an_event(self):
        self.assert_incomplete(ENTRIES + ["# event lost=0x01"], counts(),
                               "reading queue stalled")

    def test_sequence_gap(self):
        self.assert_incomplete([ENTRIES[0], ENTRIES[2]], counts(),
                               "1 entry numbers are missing")

    def test_missing_at_the_end(self):
        self.assert_incomplete(ENTRIES[:2], counts(), "missing")

    def test_missing_at_the_start(self):
        self.assert_incomplete(ENTRIES[1:], counts(), "missing")

    def test_no_final_summary(self):
        self.assert_incomplete(ENTRIES, None, "final summary")

    def test_recorder_goes_quiet(self):
        fake = FakeRecorder(HEAD + ENTRIES)
        self.assertEqual(self.run_record(fake, duration=None), 1)
        self.assertIn("stopped sending", self.said_text())

    def test_damaged_line(self):
        self.assert_incomplete(ENTRIES + ["3 22x0 W 0 0000"], counts(),
                               "could not be read")

    def test_cut_off_summary(self):
        self.assert_incomplete(ENTRIES, "# end settled=1 ticks=5",
                               "final summary")

    def test_clean_recording_shows_counts(self):
        fake = FakeRecorder(HEAD + ENTRIES, [counts(most_waiting=77)])
        self.assertEqual(self.run_record(fake), 0)
        for text in ("3 received", "pulses with no strobe", "independent: 3",
                     "recorder: 3", "backlog: 77"):
            self.assertIn(text, self.said_text())
        self.assertNotIn("WARNING", self.said_text())

    def test_each_count_difference_warns_but_stays_complete(self):
        for key, name in (("pio_pulses", "pulses"),
                          ("pio_writes", "write strobes"),
                          ("pio_reads", "read strobes")):
            with self.subTest(key=key):
                if os.path.exists(self.path):
                    os.remove(self.path)
                self.said.clear()
                fake = FakeRecorder(HEAD + ENTRIES, [counts(**{key: 9})])
                self.assertEqual(self.run_record(fake), 0)
                warnings = [s for s in self.said if s.startswith("WARNING")]
                self.assertEqual(len(warnings), 1)
                self.assertIn(f"{name}: the independent count is 9",
                              warnings[0])
                self.assertIn("The recording is complete.", self.said_text())
                self.assertIn("# host warning", self.text())


if __name__ == "__main__":
    unittest.main()
