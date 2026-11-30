#!/usr/bin/env python3
"""Draws the SVG figures used by docs/how-it-works.md.

    python3 docs/images/make_figures.py

The waveforms come from raw readings in tests/real_readings.h, taken on the
sampler. sampling.svg is a schematic. Standard library only.
"""
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
READINGS = os.path.join(HERE, "..", "..", "tests", "real_readings.h")

INK, MUTED, GRID = "#1b1f24", "#59636e", "#d8dee4"
WRITE, READ, FXCS, ADDRESS = "#0969da", "#8250df", "#1b1f24", "#59636e"
WARN, GOOD = "#bc4c00", "#1a7f37"


def real(name):
    """The readings in one array of real_readings.h."""
    with open(READINGS, encoding="ascii") as source:
        found = re.search(r"\b%s\[\]\s*=\s*\{([^}]*)\}" % name, source.read())
    return [int(value, 16) for value in found.group(1).split(",")
            if value.strip()]


class Svg:
    def __init__(self, width, height, title):
        self.width, self.height = width, height
        self.parts = [
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" '
            f'height="{height}" viewBox="0 0 {width} {height}" role="img" '
            'font-family="system-ui, -apple-system, Segoe UI, sans-serif">',
            f"<title>{title}</title>",
            # A background of its own, so that dark themes can show it.
            f'<rect width="{width}" height="{height}" rx="8" fill="#ffffff" '
            f'stroke="{GRID}"/>',
        ]

    def text(self, x, y, words, size=13, fill=INK, anchor="start",
             weight="normal"):
        words = words.replace("&", "&amp;").replace("<", "&lt;")
        self.parts.append(
            f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{fill}" '
            f'text-anchor="{anchor}" font-weight="{weight}">{words}</text>')

    def line(self, x1, y1, x2, y2, stroke=INK, width=1.0, dash=None):
        dashed = f' stroke-dasharray="{dash}"' if dash else ""
        self.parts.append(
            f'<line x1="{x1:.1f}" y1="{y1:.1f}" x2="{x2:.1f}" y2="{y2:.1f}" '
            f'stroke="{stroke}" stroke-width="{width}"{dashed}/>')

    def path(self, points, stroke=INK, width=2.0, dash=None):
        d = "M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in points)
        dashed = f' stroke-dasharray="{dash}"' if dash else ""
        self.parts.append(
            f'<path d="{d}" fill="none" stroke="{stroke}" '
            f'stroke-width="{width}" stroke-linejoin="round"{dashed}/>')

    def box(self, x, y, w, h, fill, stroke="none", opacity=1.0):
        self.parts.append(
            f'<rect x="{x:.1f}" y="{y:.1f}" width="{w:.1f}" height="{h:.1f}" '
            f'fill="{fill}" stroke="{stroke}" fill-opacity="{opacity}"/>')

    def dot(self, x, y, fill, r=2.6):
        self.parts.append(
            f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="{fill}"/>')

    def bracket(self, x1, x2, y, colour):
        self.path([(x1, y - 5), (x1, y), (x2, y), (x2, y - 5)], colour, 1.5)

    def save(self, name):
        with open(os.path.join(HERE, name), "w", encoding="utf-8") as out:
            out.write("\n".join(self.parts + ["</svg>\n"]))


HIGH, LOW = 0, 24  # offsets from the top of a trace


def level(reading, bit):
    return HIGH if reading >> bit & 1 else LOW


def trace(svg, xs, readings, bit, top, colour, lead=None, tail=None):
    """A step trace through the readings, with a dot at each one.

    Where two readings differ the edge is drawn half way between them.
    """
    points = []
    if lead is not None:  # (x, level offset)
        points.append((lead[0], top + lead[1]))
        if lead[1] != level(readings[0], bit):
            middle = (lead[0] + xs[0]) / 2
            points += [(middle, top + lead[1]),
                       (middle, top + level(readings[0], bit))]
    points.append((xs[0], top + level(readings[0], bit)))
    for i in range(1, len(readings)):
        before = top + level(readings[i - 1], bit)
        after = top + level(readings[i], bit)
        if before != after:
            middle = (xs[i - 1] + xs[i]) / 2
            points += [(middle, before), (middle, after)]
        points.append((xs[i], after))
    if tail is not None:
        points.append((tail, points[-1][1]))
    svg.path(points, colour)
    for x, reading in zip(xs, readings):
        svg.dot(x, top + level(reading, bit), colour)


def pulse_figure():
    """One real two-strobe pulse and the entries decoded from it."""
    readings = real("real_after_2216")
    svg = Svg(920, 440, "One real /FXCS pulse holding a write and a read")
    left, step = 130, 36
    xs = [left + i * step for i in range(len(readings))]

    svg.text(24, 32, "One real pulse from the sampler: a write, then a read",
             16, weight="bold")
    svg.text(24, 52, "Each dot is a reading of every pin, 40 ns apart. Edges "
             "between dots are drawn half way: their exact time is unknown.",
             12, MUTED)

    rows = [("/FXCS", 0, FXCS, 100), ("/IOWR", 1, WRITE, 146),
            ("/IORD", 2, READ, 192), ("A1", 3, ADDRESS, 238)]
    for i, x in enumerate(xs):
        svg.line(x, 90, x, 270, GRID, 1, "2 3")
        svg.text(x, 286, str(i), 11, MUTED, "middle")
    svg.text(24, 286, "reading", 11, MUTED)

    for name, bit, colour, top in rows:
        svg.text(24, top + 17, name, 13, colour, weight="bold")
        first = level(readings[0], bit)
        # Capture starts once /FXCS has fallen: before that nothing is read.
        lead = (left - 28, HIGH if bit == 0 else first)
        trace(svg, xs, readings, bit, top, colour, lead=lead,
              tail=xs[-1] + 20)

    def low_run(bit):
        low = [i for i, r in enumerate(readings[:-1]) if not r >> bit & 1]
        return low[0], low[-1]

    for bit, colour, label in ((1, WRITE, "write strobe"),
                               (2, READ, "read strobe")):
        a, b = low_run(bit)
        svg.box(xs[a] - 10, 94, xs[b] - xs[a] + 20, 180, colour,
                opacity=0.07)
        svg.bracket(xs[a], xs[b], 308, colour)
        svg.text((xs[a] + xs[b]) / 2, 326,
                 f"{label}: low in readings {a} to {b}", 12, colour, "middle")
        # The data and A1 come from the last reading that had the strobe low.
        svg.line(xs[b], 330, xs[b], 352, colour, 1.2)
        svg.path([(xs[b] - 4, 346), (xs[b], 353), (xs[b] + 4, 346)], colour,
                 1.2)
        entry = "W" if bit == 1 else "R"
        r = readings[b]
        boxx = xs[b] - 160
        svg.box(boxx, 356, 244, 46, "#ffffff", colour)
        svg.text(boxx + 122, 374,
                 f"entry:  {entry}  A1={r >> 3 & 1}  data={r >> 4 & 0xffff:04x}"
                 + ("  +" if bit == 2 else ""), 13, colour, "middle", "bold")
        svg.text(boxx + 122, 392,
                 f"time = reading {a}; levels from reading {b}", 11, MUTED,
                 "middle")

    svg.text(xs[-1], 82, "closing", 11, MUTED, "middle")
    svg.text(24, 426, "\"+\" marks an entry from the same pulse as the one "
             "before. Source: real_after_2216 in tests/real_readings.h.", 11,
             MUTED)
    svg.save("pulse.svg")


def bounce_figure():
    """The /FXCS bounce that broke the first rule for carried strobes."""
    glitch = real("real_glitch_2216")
    after = real("real_after_2216")[:8]
    svg = Svg(920, 420, "/FXCS bouncing as it falls")
    svg.text(24, 32, "The bounce that lost data writes", 16, weight="bold")
    svg.text(24, 52, "/FXCS falls, comes straight back up, then falls again. "
             "The write strobe is already low throughout.", 12, MUTED)

    gx, step = 250, 42
    xs = [430 + i * step for i in range(len(after))]
    # /FXCS: the first fall and the bounce are too quick to have been read.
    top = 96
    svg.text(24, top + 17, "/FXCS", 13, FXCS, weight="bold")
    svg.path([(130, top), (190, top), (190, top + LOW), (218, top + LOW),
              (218, top)], FXCS, 2, "5 4")
    mid = (gx + xs[0]) / 2 + 20
    svg.path([(218, top), (gx, top), (mid, top), (mid, top + LOW),
              (xs[-1] + 24, top + LOW)], FXCS)
    svg.dot(gx, top, FXCS, 4)

    top = 150
    svg.text(24, top + 17, "/IOWR", 13, WRITE, weight="bold")
    points = [(130, top), (170, top), (170, top + LOW)]
    x6 = (xs[4] + xs[5]) / 2
    svg.path(points + [(x6, top + LOW), (x6, top), (xs[-1] + 24, top)], WRITE)
    svg.dot(gx, top + LOW, WRITE, 4)
    for x, r in zip(xs, after):
        svg.dot(x, 96 + level(r, 0), FXCS)
        svg.dot(x, 150 + level(r, 1), WRITE)

    svg.box(gx - 14, 88, 28, 94, WARN, opacity=0.10)
    svg.text(gx, 200, "\"pulse\" A", 12, WARN, "middle", "bold")
    svg.text(gx, 216, "one reading, 0x%03x:" % glitch[0], 11, MUTED, "middle")
    svg.text(gx, 231, "/FXCS high, /IOWR low", 11, MUTED, "middle")
    svg.box(xs[0] - 14, 88, xs[-1] - xs[0] + 28, 94, WRITE, opacity=0.07)
    svg.text((xs[0] + xs[-1]) / 2, 200, "pulse B, the real one (first 8 "
             "readings)", 12, WRITE, "middle", "bold")
    svg.text((xs[0] + xs[-1]) / 2, 216, "same strobe, still low in readings "
             "0 to 4", 11, MUTED, "middle")

    svg.bracket(190, xs[0], 262, MUTED)
    svg.text((190 + xs[0]) / 2, 278, "second fall about 80 ns after the first",
             11, MUTED, "middle")

    svg.box(40, 300, 410, 70, "#ffffff", WARN)
    svg.text(56, 322, "First rule", 13, WARN, weight="bold")
    svg.text(56, 342, "A strobe low as A closes belongs to A, so ignore it "
             "in B.", 12)
    svg.text(56, 360, "Result: no entry at all. The data write was lost.", 12,
             WARN, weight="bold")
    svg.box(470, 300, 410, 70, "#ffffff", GOOD)
    svg.text(486, 322, "Rule now", 13, GOOD, weight="bold")
    svg.text(486, 342, "Only a strobe read while /FXCS was low is carried. "
             "A had none.", 12)
    svg.text(486, 360, "Result: B records the write. A counts as \"no "
             "strobe\".", 12, GOOD, weight="bold")

    svg.text(24, 396, "Dots are real readings (real_glitch_2216 and "
             "real_after_2216 in tests/real_readings.h).", 11, MUTED)
    svg.text(24, 410, "Everything before and between the dots, including the "
             "dashed first fall and the spacing, is drawn from the "
             "description.", 11, MUTED)
    svg.save("bounce.svg")


def sampling_figure():
    """Schematic: which stretches of the bus each firmware reads."""
    svg = Svg(920, 360, "Continuous sampling against sampling gated by /FXCS")
    svg.text(24, 32, "Where each firmware looks", 16, weight="bold")
    svg.text(24, 52, "Schematic, not to scale. Real /FXCS pulses are far "
             "further apart than this.", 12, MUTED)

    left, right = 170, 890
    pulses = [(300, 360), (640, 760)]
    others = [(200, 214), (240, 254), (330, 345), (430, 444), (468, 482),
              (505, 519), (560, 574), (668, 683), (722, 737), (820, 834),
              (856, 870)]

    def waveform(top, lows, colour):
        points = [(left, top)]
        for a, b in lows:
            points += [(a, top), (a, top + LOW), (b, top + LOW), (b, top)]
        svg.path(points + [(right, top)], colour)

    for a, b in pulses:
        svg.box(a, 78, b - a, 106, GOOD, opacity=0.10)
        svg.text((a + b) / 2, 74, "for the EB16", 11, GOOD, "middle")
    svg.text(24, 107, "/FXCS", 13, FXCS, weight="bold")
    waveform(90, pulses, FXCS)
    svg.text(24, 157, "/IOWR (shared)", 13, WRITE, weight="bold")
    waveform(140, others, WRITE)

    svg.text(24, 224, "sigrok-pico", 13, weight="bold")
    svg.text(24, 240, "every tick, always", 11, MUTED)
    for x in range(left, right + 1, 9):
        svg.line(x, 214, x, 234, MUTED, 1.4)

    svg.text(24, 288, "EB16 recorder", 13, weight="bold")
    svg.text(24, 304, "only while /FXCS is low", 11, MUTED)
    svg.line(left, 298, right, 298, GRID, 1)
    for a, b in pulses:
        for x in range(a + 3, b + 1, 9):
            svg.line(x, 278, x, 298, GOOD, 1.8)
        # The closing reading, then the time stamp.
        svg.line(b + 4, 278, b + 4, 298, GOOD, 1.8)
        svg.dot(a, 306, WARN, 4)
        svg.text(a, 324, "one time stamp", 11, WARN, "middle")

    svg.text(24, 346, "Strobes outside the green bands belong to other "
             "devices. The recorder never reads them.", 12)
    svg.save("sampling.svg")


if __name__ == "__main__":
    pulse_figure()
    bounce_figure()
    sampling_figure()
