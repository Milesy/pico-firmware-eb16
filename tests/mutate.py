"""Breaks each pulse decoder rule in turn and checks that the tests notice.

Run with `make -C tests mutate`. The copies are made in a temporary directory.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

# rule broken: (text in pulse.h, its replacement)
MUTATIONS = {
    "carried-over strobes are ignored": (
        "ignored = low & s->carried;", "ignored = 0;"),
    "ignored only until it has been high": (
        "ignored &= level;", "ignored &= level | PULSE_STROBES;"),
    "a strobe still low at the end is carried": (
        "s->carried = i ? level & ~prev", "s->carried = i ? 0 & ~prev"),
    "carried only if the pulse read it": (
        "level & ~prev & ~handed_on", "level & ~handed_on"),
    "a bounce keeps what was carried": (
        ": level & s->carried;", ": 0;"),
    "a bounce carries nothing new": (
        ": level & s->carried;", ": level;"),
    "a strobe only just begun is handed on": (
        "if (closing && (level & cand)) {", "if (0) {"),
    "a handed-on strobe is not carried": (
        "~handed_on & PULSE_STROBES", "~(handed_on & 0u) & PULSE_STROBES"),
    "both strobes low is an overlap": (
        "low == PULSE_STROBES && belonging", "0"),
    "an overlap lasts until both are high": (
        "            if (low == 0)\n                overlap = false;",
        "            if (low != PULSE_STROBES)\n                overlap = false;"),
    "one reading is too brief": (
        "#define PULSE_MIN_READINGS 2u", "#define PULSE_MIN_READINGS 1u"),
    "two readings are enough": (
        "#define PULSE_MIN_READINGS 2u", "#define PULSE_MIN_READINGS 3u"),
    "data from the last reading with the strobe low": (
        "out[n].data = (uint16_t)(prev >> PULSE_D0_SHIFT);",
        "out[n].data = (uint16_t)(r >> PULSE_D0_SHIFT);"),
    "A1 from the last reading with the strobe low": (
        "((prev >> PULSE_A1_SHIFT) & 1u", "((r >> PULSE_A1_SHIFT) & 1u"),
    "timed from the first reading with the strobe low": (
        "out[n].index = cand_at;", "out[n].index = i;"),
    "the late 33rd reading is allowed for": (
        "+ (i >= 32u);", "+ (i >= 32u) * 100u;"),
    "same-pulse marker": ("(n ? ENTRY_SAME_PULSE : 0)", "0"),
    "read or write": (
        "(cand == PULSE_IORD ? ENTRY_READ : 0)", "0"),
    "a long pulse gives no entries": (
        "            s->n.rej_long++;\n",
        "            s->n.rej_long++;\n            *n_out = n;\n"),
    "long pulses are counted": ("s->n.rej_long++;", ";"),
    "strobes are counted": (
        "writes += (fresh & PULSE_IOWR) != 0;", "writes += 0;"),
    "brief strobes are counted": ("                    briefs++;", ""),
    "overlaps are counted": ("            overlaps++;", ""),
    "pulses with no strobe are counted": (
        "s->n.rej_nostrobe++;", "(void)0;"),
    "the closing reading is not part of the pulse": (
        "uint32_t low = closing ? 0 : level;", "uint32_t low = level;"),
    "a partly arrived pulse changes nothing": (
        "        if (i >= available)\n            return 0;",
        "        if (i >= available) {\n            s->n.rej_brief += briefs;\n"
        "            s->n.rej_overlap += overlaps;\n            return 0;\n        }"),
}


def main():
    missed = 0
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        for name, (old, new) in MUTATIONS.items():
            copy = work / "copy"
            shutil.rmtree(copy, ignore_errors=True)
            shutil.copytree(ROOT / "firmware" / "src", copy / "firmware" / "src")
            shutil.copytree(ROOT / "tests", copy / "tests")
            header = copy / "firmware" / "src" / "pulse.h"
            text = header.read_text()
            if text.count(old) != 1:
                sys.exit(f"{name}: the text to replace is not there once")
            header.write_text(text.replace(old, new))
            build = subprocess.run(
                ["make", "-s", "-C", str(copy / "tests"),
                 f"{'../build/tests'}/test_pulse"],
                capture_output=True, text=True)
            if build.returncode:
                # A mutation must be caught by a test, not by the compiler.
                sys.exit(f"{name}: does not compile\n{build.stderr}")
            run = subprocess.run([str(copy / "build" / "tests" / "test_pulse")],
                                 capture_output=True)
            caught = run.returncode != 0
            missed += not caught
            print(f"{'caught    ' if caught else 'NOT CAUGHT'}  {name}")
    print(f"{len(MUTATIONS) - missed} of {len(MUTATIONS)} caught")
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
