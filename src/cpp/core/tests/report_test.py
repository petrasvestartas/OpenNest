"""Tests of the nest report of the OpenNest core (part of the nfp_nest library), checked with Shapely.

    python report_test.py path/to/nfp_nest.so [--quick]

Areas, lengths, counts and sheets are compared with Shapely's. The empty rectangle may not reach into a part or over the
sheet edge, no other rectangle found by trial may be much larger, and with rectangular parts it must be the largest.
Then odd input, the texts, and time.
"""

import csv
import ctypes as C
import io
import math
import random
import sys

from fair_time import Clock
from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import unary_union

ARGS = [a for a in sys.argv[1:] if not a.startswith("--")]
QUICK = "--quick" in sys.argv
bad = 0


class Sheet(C.Structure):
    _fields_ = [
        (n, C.c_double)
        for n in (
            "width",
            "height",
            "area",
            "part_area",
            "free_x",
            "free_y",
            "free_width",
            "free_height",
            "cut_length",
        )
    ] + [
        ("parts", C.c_int),
        ("starts", C.c_int),
    ]


lib = C.CDLL(ARGS[0])


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def dbls(v):
    return (C.c_double * max(1, len(v)))(*v)


def check(ok, name):
    global bad
    bad += not ok
    print(("ok    " if ok else "FAIL  ") + name)


def arrays(polygons):
    counts, sizes, xy = [], [], []

    for p in polygons:
        rings = [p.exterior, *p.interiors]
        counts.append(len(rings))

        for r in rings:
            sizes.append(len(r.coords) - 1)
            xy += [v for q in r.coords[:-1] for v in q]

    return ints(counts), ints(sizes), dbls(xy)


def report(parts, sheets, cuts=None, on=None):
    out, where, total = (Sheet * max(1, len(sheets)))(), ints([0] * len(parts)), Sheet()
    lines = cuts or []
    n = lib.on_nest_report(
        len(parts),
        *arrays(parts),
        None if on is None else ints(on),
        len(sheets),
        *arrays(sheets),
        -1 if cuts is None else len(cuts),
        ints([len(c) for c in lines]),
        dbls([v for c in lines for p in c for v in p]),
        out,
        where,
        C.byref(total),
    )

    return n, out[: len(sheets)], where[: len(parts)], total


def text(kind, sheets, groups, where, names, first=0):
    raw = b"".join(n.encode() + b"\0" for n in names)
    args = (
        kind,
        len(sheets),
        (Sheet * max(1, len(sheets)))(*sheets),
        len(groups),
        ints(groups),
        ints(where),
        len(names),
        raw,
        first,
    )
    size = -lib.on_report_text(*args, 0, None)
    buffer = C.create_string_buffer(size)
    assert lib.on_report_text(*args, size, buffer) == size

    return buffer.raw.decode()


def star(n, r0, r1, x=0.0, y=0.0):
    return Polygon(
        [
            (
                x + (r0 if k % 2 else r1) * math.cos(math.pi * k / n),
                y + (r0 if k % 2 else r1) * math.sin(math.pi * k / n),
            )
            for k in range(2 * n)
        ]
    )


def ring(r, hole, n=48):
    circle = [(math.cos(2 * math.pi * k / n), math.sin(2 * math.pi * k / n)) for k in range(n)]
    return Polygon([(r * x, r * y) for x, y in circle], [[(hole * x, hole * y) for x, y in circle]])


def scatter(rnd, sheet, shapes, count):
    """Parts in the sheet that do not overlap, found by trial."""
    x0, y0, x1, y1 = sheet.bounds
    placed = []

    for _ in range(count):
        p = affinity.rotate(rnd.choice(shapes), rnd.choice([0, 90, 180, rnd.uniform(0, 360)]))

        for _ in range(30):
            a, b, c, d = p.bounds
            q = affinity.translate(
                p, rnd.uniform(x0, x1) - (a + c) / 2, rnd.uniform(y0, y1) - (b + d) / 2
            )

            if sheet.contains(q) and not any(q.intersects(o) for o in placed):
                placed.append(q)
                break

    return placed


def problem(parts, sheets, groups_on=None):
    n, out, where, total = report(parts, sheets, on=groups_on)

    if n != len(parts) - sum(w < 0 for w in where):
        return "count"

    for s, r in enumerate(out):
        mine = [p for p, w in zip(parts, where) if w == s]
        size = math.sqrt(sheets[s].area)

        def close(a, b, unit):
            return abs(a - b) <= 1e-9 * unit * max(1, len(mine))

        x0, y0, x1, y1 = sheets[s].bounds

        if not (close(r.width, x1 - x0, size) and close(r.height, y1 - y0, size)):
            return "sheet size"

        if not (
            close(r.area, sheets[s].area, size * size)
            and close(r.part_area, sum(p.area for p in mine), size * size)
        ):
            return "area"

        if not close(r.cut_length, sum(p.length for p in mine), size * 100) or r.starts != sum(
            1 + len(p.interiors) for p in mine
        ):
            return "cut"

        if any(
            not sheets[s].contains(p.centroid.buffer(0)) and sheets[s].distance(p) > 0 for p in mine
        ):
            return "a part on the wrong sheet"

        free = sheets[s].difference(unary_union(mine)) if mine else sheets[s]

        if r.free_width > 0:
            slack = 1e-6 * size
            inner = box(
                r.free_x + slack,
                r.free_y + slack,
                r.free_x + r.free_width - slack,
                r.free_y + r.free_height - slack,
            )

            if inner.difference(free).area > 0:
                return "the empty rectangle is not empty"

        larger = by_trial(free, r.free_width * r.free_height)

        if larger > 0:
            return "an empty rectangle %.1f %% larger" % (100 * larger)

    if abs(total.part_area - sum(p.area for p, w in zip(parts, where) if w >= 0)) > 1e-6 * sum(
        s.area for s in sheets
    ):
        return "total"

    return ""


def by_trial(free, found, tries=60 if QUICK else 250):
    """Grows rectangles from random points. By how much the best one beats the found area, when that is over 2 %."""
    rnd, best = random.Random(1), 0.0
    x0, y0, x1, y1 = free.bounds

    for _ in range(tries):
        x, y = rnd.uniform(x0, x1), rnd.uniform(y0, y1)

        if not free.contains(Point(x, y)):
            continue

        r = [x, y, x, y]

        for side in rnd.sample(range(4), 4):
            lo, hi = 0.0, max(x1 - x0, y1 - y0)

            for _ in range(24):
                mid = (lo + hi) / 2
                q = list(r)
                q[side] += mid if side > 1 else -mid

                if free.contains(
                    LineString([q[:2], q[2:]]) if q[0] == q[2] or q[1] == q[3] else box(*q)
                ):
                    lo = mid
                else:
                    hi = mid

            r[side] += lo if side > 1 else -lo

        best = max(best, (r[2] - r[0]) * (r[3] - r[1]))

    return best / found - 1 if found > 0 and best > 1.02 * found else 0


def largest_exact(sheet, parts):
    """The largest empty rectangle among rectangles, by looking at all pairs of lines."""
    xs = sorted({v for p in [sheet, *parts] for v in p.bounds[0::2]})
    ys = sorted({v for p in [sheet, *parts] for v in p.bounds[1::2]})
    boxes, best = [p.bounds for p in parts], 0.0

    for i, a in enumerate(xs):
        for c in xs[i + 1 :]:
            beside = sorted((b[1], b[3]) for b in boxes if b[0] < c and b[2] > a)
            y = ys[0]

            for lo, hi in beside + [(ys[-1], ys[-1])]:
                best = max(best, (c - a) * (lo - y))
                y = max(y, hi)

    return best


shapes = [
    box(0, 0, 90, 40),
    Polygon([(0, 0), (100, 0), (0, 60)]),
    star(6, 20, 50),
    ring(45, 30),
    Polygon([(0, 0), (80, 0), (80, 15), (15, 15), (15, 70), (0, 70)]),
]
rnd = random.Random(7)
sheets = [
    box(0, 0, 1000, 600),
    Polygon([(1100, 0), (2000, 0), (1800, 700), (1100, 500)]),
    Polygon(box(2100, 0, 2800, 600).exterior.coords, [box(2300, 200, 2450, 350).exterior.coords]),
]

for k in range(3 if QUICK else 30):
    parts = [p for s in sheets for p in scatter(rnd, s, shapes, rnd.choice([2, 10, 25]))]
    parts.append(affinity.translate(shapes[2], -500, 0))
    why = problem(parts, sheets)
    check(not why, "layout %d with %d parts %s" % (k, len(parts), why))

for scale, name in ((0.001, "in metres"), (1000, "large numbers")):
    why = problem(
        [affinity.scale(p, scale, scale, origin=(0, 0)) for p in parts],
        [affinity.scale(s, scale, scale, origin=(0, 0)) for s in sheets],
    )
    check(not why, name + " " + why)

far = [affinity.translate(p, 1e6, -1e6) for p in parts]
why = problem(far, [affinity.translate(s, 1e6, -1e6) for s in sheets])
check(not why, "far from the origin " + why)

worst = 0.0

for k in range(8 if QUICK else 40):
    parts = scatter(
        rnd,
        sheets[0],
        [box(0, 0, rnd.uniform(20, 300), rnd.uniform(20, 200)) for _ in range(4)],
        rnd.randint(1, 14),
    )
    parts = [p.envelope for p in parts]
    parts = [
        p
        for i, p in enumerate(parts)
        if not any(p.intersects(q) for q in parts[:i]) and sheets[0].contains(p)
    ]
    r = report(parts, sheets[:1])[1][0]
    worst = max(worst, abs(r.free_width * r.free_height / largest_exact(sheets[0], parts) - 1))

check(worst < 1e-5, "rectangles: the empty rectangle is the largest one (%.1e)" % worst)

row = [box(100 * i, 0, 100 * i + 100, 600) for i in range(9)]
r = report(row, sheets[:1])[1][0]
check(
    (round(r.free_x, 6), round(r.free_width, 6), round(r.free_height, 6)) == (900, 100, 600),
    "touching parts: the strip that is left",
)
row = [affinity.translate(affinity.rotate(b, 1e-9, origin=(0, 0)), 1e-9, -1e-9) for b in row]
r = report(row, sheets[:1])[1][0]
check(
    abs(r.free_width - 100) < 1e-3 and abs(r.free_height - 600) < 1e-3,
    "the same with rounding errors",
)
full = report([sheets[0]], sheets[:1])[1][0]
check(
    full.free_width == 0 and abs(full.part_area / full.area - 1) < 1e-12,
    "a full sheet has no empty rectangle",
)
empty = report([], sheets[:1])
check(
    empty[0] == 0 and empty[1][0].free_width == 1000 and empty[3].area == 0,
    "an empty sheet is empty",
)

# A part in the hole of another one counts for itself; the material of the ring is without the hole.
nested = [affinity.translate(ring(100, 80), 300, 300), box(280, 280, 320, 320)]
r = report(nested, sheets[:1])[1][0]
check(abs(r.part_area - nested[0].area - 1600) < 1e-6 and r.starts == 3, "a part in a hole")

# Given lines and given sheets.
lines = [
    [(10, 10), (110, 10)],
    [(200, 10), (300, 10), (300, 60)],
    [(1200, 10), (1200, 110)],
    [(-50, 0), (-10, 0)],
]
n, out, _, total = report(parts, sheets, cuts=lines)
check(
    (out[0].cut_length, out[0].starts, out[1].cut_length, out[1].starts) == (250, 2, 100, 1),
    "cutting lines count on their sheet",
)
check((total.cut_length, total.starts) == (350, 3), "a line on no sheet does not count")
n, out, _, total = report(parts, sheets, cuts=[])
check(total.cut_length == 0 and total.starts == 0, "no lines are no cut")
n, out, where, _ = report(nested, sheets, on=[0, -1])
check(n == 1 and where == [0, -1] and out[0].parts == 1, "a copy that is left out by its number")
check(report(nested, sheets, on=[0, 3])[0] < 0, "a sheet that does not exist is an error")
check(
    report([Polygon([(0, 0), (math.nan, 1), (1, 1)])], sheets)[0] < 0,
    "a point that is no number is an error",
)


def sheets_of(rings):
    out = ints([0] * len(rings))
    n = lib.on_sheets_of_rings(
        len(rings),
        ints([len(r) for r in rings]),
        dbls([v for r in rings for p in r for v in p]),
        out,
    )

    return n, out[: len(rings)]


def square(x, a):
    return [(x, x), (x + a, x), (x + a, x + a), (x, x + a)]


check(
    sheets_of([square(20, 10), square(0, 100), square(200, 50), square(60, 10), square(210, 5)])
    == (2, [0, 0, 1, 0, 1]),
    "holes go to their sheet",
)
check(
    sheets_of([square(0, 100), square(10, 50), square(20, 10)]) == (2, [0, 0, 1]),
    "a sheet in the hole of a sheet",
)
check(
    sheets_of([square(0, 100), [(100, 0), (200, 0), (200, 100), (100, 100)]]) == (2, [0, 1])
    and sheets_of([]) == (0, []),
    "sheets side by side",
)
check(
    sheets_of(
        [
            square(0, 100),
            [(60, 20), (70, 20), (150, 20), (150, 90), (60, 90)],
            [(110, 40), (130, 40), (130, 60), (110, 60)],
        ]
    )
    == (2, [0, 0, 1]),
    "every ring gets a sheet where outlines overlap",
)

# Texts.
names = ["Side, left", 'A "b"', "Küche", "3"]
layout = [
    box(0, 0, 100, 100),
    box(100, 0, 200, 100),
    box(1200, 0, 1300, 100),
    box(-200, 0, -100, 100),
]
n, out, where, _ = report(layout, sheets)
table = text(2, out, [0, 0, 1, 2], where, names)
rows = list(csv.reader(io.StringIO(table)))
check(
    rows[0][:2] == ["Sheet", "Width"]
    and rows[1][0] == "0"
    and rows[2][0] == "1"
    and rows[3][0] == "Total"
    and all(len(r) == 9 for r in rows[:4]),
    "CSV: the sheets",
)
check(
    rows[4] == []
    and rows[5:]
    == [
        ["Part", "Sheet", "Copies"],
        ["Side, left", "0", "2"],
        ['A "b"', "1", "1"],
        ["Küche", "left out", "1"],
    ],
    "CSV: the parts",
)
check(
    float(rows[1][4]) == round(100 * 20000 / 600000, 1) and float(rows[1][7]) == 800,
    "CSV: the numbers",
)
lines = text(0, out, [0, 0, 1, 2], where, names, 1).split("\n")
check(
    lines[0].startswith("Sheets: 2 of 3 used")
    and lines[1] == "Parts: 3 placed, 1 left out: Küche"
    and lines[3].startswith("Sheet 1: 3.3 % full, 2 parts")
    and "Part Side, left: 2 copies, sheet 1" in lines
    and "Part Küche: 1 copy, 1 left out" in lines,
    "text to read",
)
check(
    text(1, out, [0, 0, 1, 2], where, names, 1).split("\n")
    == [t for t in lines if not t.startswith("Part ")],
    "text without the list of parts",
)
check(text(0, [], [], [], []).startswith("Sheets: 0 used, 0.0 % full"), "text of nothing")

many = [
    affinity.translate(star(60, 9, 10), 25 * (i % 80), 25 * (i // 80))
    for i in range(1000 if QUICK else 4000)
]
clock = Clock()
report(many, [box(-20, -20, 2100, 1300)])
took = clock.work()
check(took < 5, "%d parts with %d points in %.2f s" % (len(many), 120 * len(many), took))
check(
    [bytes(r) for r in report(parts, sheets)[1]] == [bytes(r) for r in report(parts, sheets)[1]],
    "the same input gives the same output",
)

print("report_test:", "all ok" if not bad else "%d FAILED" % bad)
sys.exit(1 if bad else 0)
