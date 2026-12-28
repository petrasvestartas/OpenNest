"""Kerf: the lines to cut give every part its drawn size. Checked with Shapely.

    python src/cpp/core/tests/kerf_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE [--before NFP_NEST_WITHOUT_KERF]

--only-before runs nothing but the comparison: without a kerf and a grain the same layouts, bit for bit.

The tool is a disc as wide as the kerf. What it takes away along the lines, taken off the sheet, has to leave the parts.
"""

import ctypes as C
import importlib.util
import math
import random
import shutil
import sys
import tempfile
from pathlib import Path

from shapely.affinity import rotate
from shapely.geometry import LinearRing
from shapely.geometry import LineString
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import unary_union

HERE = Path(__file__).parent
QUICK = "--quick" in sys.argv  # every kind of case once, not every number


def module(name):
    spec = importlib.util.spec_from_file_location(name, HERE / (name + ".py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)

    return m


solve = module("solve_test")
SOLVERS = solve.NAMES
failed = 0


class Options(C.Structure):
    _fields_ = [*solve.Options._fields_, ("kerf", C.c_double)]


class KerfReport(C.Structure):
    _fields_ = [
        ("struct_size", C.c_int),
        ("reserved", C.c_int),
        ("tolerance", C.c_double),
        ("lines", C.c_int),
        ("points", C.c_int),
        *((n, C.c_double) for n in ("smallest_gap", "gap_x", "gap_y")),
        *((n, C.c_int) for n in ("gap_a", "gap_b", "gaps", "cores")),
    ]


class CutRing(C.Structure):  # with one field more than the library knows, as in a later version
    _fields_ = [(n, C.c_int) for n in "struct_size part copy sheet hole points later".split()]


class CutReport(C.Structure):
    _fields_ = [
        (n, C.c_double) for n in "length_before length_after sheet_edge travel tolerance".split()
    ] + [(n, C.c_int) for n in "starts_before lines points shared".split()]


def check(name, ok, detail=""):
    global failed
    failed += not ok
    print("ok   " if ok else "FAIL ", name, "" if ok else detail, flush=True)


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def numbers(points):
    return (C.c_double * max(2, 2 * len(points)))(*(v for p in points for v in p))


def kerf_lines(lib, polylines, kerf, kinds=None, sheets=None, facts=False):
    """[(kind, source, points)], states, tolerance; with `facts` the whole report instead of the tolerance"""
    given = (
        len(polylines),
        ints([len(r) for r in polylines]),
        numbers([p for r in polylines for p in r]),
        ints(kinds) if kinds else None,
        ints(sheets) if sheets else None,
        C.c_double(kerf),
    )
    report, states = KerfReport(struct_size=C.sizeof(KerfReport)), ints([0] * len(polylines))
    code = lib.on_kerf_lines(*given, None, 0, None, None, None, 0, None, C.byref(report))
    assert code == -report.lines, code
    n, m = report.lines, report.points
    sizes, sources, out_kinds, xy = (
        ints([0] * n),
        ints([0] * n),
        ints([0] * n),
        (C.c_double * (2 * m + 2))(),
    )
    assert (
        lib.on_kerf_lines(*given, states, n, sizes, sources, out_kinds, m, xy, C.byref(report)) == n
    )
    points, out = iter(zip(xy[::2], xy[1::2])), []

    for k in range(n):
        out.append((out_kinds[k], sources[k], [next(points) for _ in range(sizes[k])]))

    return out, list(states[: len(polylines)]), report if facts else report.tolerance


def cut_lines(lib, polylines, kinds, sheets, tolerance, order=1):
    """[points], report of on_cut_lines"""
    flat = [p for r in polylines for p in r]
    given = (
        len(polylines),
        ints([len(r) for r in polylines]),
        numbers(flat),
        ints(kinds),
        ints(sheets) if sheets else None,
        C.c_double(tolerance),
        order,
    )
    report = CutReport()
    lib.on_cut_lines(*given, 0, None, None, None, 0, None, 0, None, C.byref(report))
    n, m, s = report.lines, report.points, report.shared
    sizes, at, sources = ints([0] * n), ints([0] * m), ints([0] * n)
    assert (
        lib.on_cut_lines(
            *given, n, sizes, ints([0] * n), sources, m, at, s, ints([0] * 2 * s), C.byref(report)
        )
        == n
    )
    at, report.sources = iter(at), list(sources[:n])

    return [[flat[next(at)] for _ in range(sizes[k])] for k in range(n)], report


def removed(lines, kerf):
    """What the tool takes away; the lines are closed point lists or open ones that say so by their ends."""
    return unary_union([LineString(p).buffer(kerf / 2, quad_segs=64) for p in lines])


def closed(points):
    return [*points, points[0]]


def arc(cx, cy, r, a, b, n):
    return [
        (
            cx + r * math.cos(math.radians(a + (b - a) * k / n)),
            cy + r * math.sin(math.radians(a + (b - a) * k / n)),
        )
        for k in range(n + 1)
    ]


def gear(teeth, r, depth):
    return [
        (rr * math.cos(t), rr * math.sin(t))
        for k in range(4 * teeth)
        for t in [math.pi * k / (2 * teeth)]
        for rr in [r if k % 4 < 2 else r - depth]
    ]


KERF = 2.0
# name: outline, holes, states of outline and holes, largest material left inside the notches of the
# part
SHAPES = {
    "rectangle": ([(0, 0), (60, 0), (60, 40), (0, 40)], [], [0]),
    "rectangle, clockwise, closing point": ([(0, 0), (0, 40), (60, 40), (60, 0), (0, 0)], [], [0]),
    "with a hole": (
        [(0, 0), (60, 0), (60, 40), (0, 40)],
        [[(10, 10), (30, 10), (30, 30), (10, 30)]],
        [0, 0],
    ),
    "sharp triangle": ([(0, 0), (90, 0), (90, 14)], [], [0]),
    "arcs as polylines": (
        arc(0, 0, 20, 90, 270, 40) + arc(50, 0, 20, -90, 90, 40),
        [arc(0, 0, 12, 0, 359, 71), arc(50, 0, 0.8, 0, 330, 11)],
        [0, 0, 1],
    ),
    "thin neck": (
        [
            (0, 0),
            (20, 0),
            (20, 9.8),
            (40, 9.8),
            (40, 0),
            (60, 0),
            (60, 20),
            (40, 20),
            (40, 10.2),
            (20, 10.2),
            (20, 20),
            (0, 20),
        ],
        [],
        [0],
    ),
    "notch, wide enough": (
        [(0, 0), (60, 0), (60, 40), (32.2, 40), (32.2, 20), (30, 20), (30, 40), (0, 40)],
        [],
        [0],
    ),
    "notch, too narrow": (
        [(0, 0), (60, 0), (60, 40), (31.9, 40), (31.9, 20), (30, 20), (30, 40), (0, 40)],
        [],
        [2],
    ),
    "slit without width": (
        [(0, 0), (60, 0), (60, 40), (30.001, 40), (30.001, 20), (30, 20), (30, 40), (0, 40)],
        [],
        [2],
    ),
    "acute inside corner": (
        [(0, 0), (60, 0), (60, 40), (35, 40), (30, 20), (25, 40), (0, 40)],
        [],
        [2],
    ),
    "pocket behind a neck": (
        [
            (0, 0),
            (60, 0),
            (60, 40),
            (31, 40),
            (31, 30),
            (40, 30),
            (40, 10),
            (20, 10),
            (20, 30),
            (30, 30),
            (30, 40),
            (0, 40),
        ],
        [],
        [2],
    ),
    "hole with a narrow end": (
        [(0, 0), (60, 0), (60, 40), (0, 40)],
        [[(10, 10), (30, 10), (30, 19), (50, 19), (50, 20), (30, 20), (30, 30), (10, 30)]],
        [0, 2],
    ),
    "holes of 1.9 and 2.1": (
        [(0, 0), (60, 0), (60, 40), (0, 40)],
        [
            [(10, 10), (30, 10), (30, 11.9), (10, 11.9)],
            [(10, 20), (30, 20), (30, 22.1), (10, 22.1)],
        ],
        [0, 1, 0],
    ),
    "shallow notch": (
        [(0, 0), (60, 0), (60, 40), (30.8, 40), (30.8, 39.8), (30, 39.8), (30, 40), (0, 40)],
        [],
        [2],
    ),
    "shallow notch, reached in the middle": (
        [(0, 0), (60, 0), (60, 40), (31.5, 40), (31.5, 39.8), (30, 39.8), (30, 40), (0, 40)],
        [],
        [0],
    ),
    "shallow notch, wide enough": (
        [(0, 0), (60, 0), (60, 40), (32.4, 40), (32.4, 39.8), (30, 39.8), (30, 40), (0, 40)],
        [],
        [0],
    ),
    "scratch": (
        [(0, 0), (60, 0), (60, 40), (31.5, 40), (31.5, 39.98), (30, 39.98), (30, 40), (0, 40)],
        [],
        [0],
    ),
    "rounded inside corners": (
        [
            (0, 0),
            (60, 0),
            (60, 20),
            *[(p[0], p[1]) for p in arc(30.7, 20.7, 0.7, 270, 180, 12)],
            (30, 40),
            (0, 40),
        ],
        [],
        [0],
    ),
    "round notch": ([(0, 0), (60, 0), (60, 40), *arc(30, 40, 0.7, 0, -180, 16), (0, 40)], [], [2]),
    "wavy edge": (
        [(0, 0), (60, 0), *[(60 - 0.1 * k, 40 + 0.15 * math.sin(0.5 * k)) for k in range(601)]],
        [],
        [0],
    ),
    "gear": (gear(16, 40, 9), [arc(0, 0, 10, 0, 350, 35)], [0, 0]),
}


def finished(outline, holes, kerf):
    """The part a disc can leave, from the definition: nothing of the drawing is lost, and what no disc reaches stays."""
    free = Polygon(outline).buffer(4 * kerf).difference(Polygon(outline))
    out = free.buffer(-kerf / 2, quad_segs=128).buffer(kerf / 2, quad_segs=128)
    part = Polygon(outline).buffer(3 * kerf).difference(out)

    for h in holes:
        part = part.difference(
            Polygon(h).buffer(-kerf / 2, quad_segs=128).buffer(kerf / 2, quad_segs=128)
        )

    return part


def overlapping(lib):
    big = [(0, 0), (100, 0), (100, 100), (0, 100)]
    across = [(60, 20), (70, 20), (150, 20), (150, 90), (60, 90)]
    inside = [(110, 40), (130, 40), (130, 60), (110, 60)]
    lines = kerf_lines(lib, [closed(ring) for ring in (big, across, inside)], 2)[0]
    check("outlines that overlap", len(lines) > 0)


def single(lib):
    for name, (outline, holes, states) in SHAPES.items():
        for angle in (0, 33):
            rings = [
                list(rotate(LinearRing(r), angle, origin=(0, 0)).coords)[:-1]
                for r in (outline, *holes)
            ]
            lines, found, tolerance = kerf_lines(lib, rings, KERF)
            part = Polygon(rings[0], rings[1:])
            away = removed([closed(p) for _, _, p in lines], KERF)
            case = f"{name}, turned by {angle}"
            check(f"{case}: states", found == states, found)
            check(
                f"{case}: nothing of the part is lost",
                part.intersection(away).area < 2e-3 * KERF**2
                and part.buffer(-2e-3 * KERF).intersection(away).is_empty,
                part.intersection(away).area,
            )
            # the part falls out: what is left of the plate around its middle, with the material no
            # tool can reach
            around = Polygon(rings[0]).buffer(0.5 * KERF)

            for _, source, p in lines:
                around = around.difference(Polygon(p)) if source else around

            left = around.difference(away)
            want = finished(rings[0], rings[1:], KERF)
            check(
                f"{case}: only what no tool reaches is left over",
                left.difference(want.buffer(4e-3 * KERF)).area < 1e-6,
                left.difference(want.buffer(4e-3 * KERF)).area,
            )

            def pocket(p, source):
                return any(
                    q is not p and s == source and Polygon(q).contains(Polygon(p))
                    for _, s, q in lines
                )

            left_side = all(
                LinearRing(p).is_ccw == (source == 0 and not pocket(p, source))
                for _, source, p in lines
            )
            check(f"{case}: the part is on the left", left_side)
            check(
                f"{case}: right angles stay two edges",
                name != "rectangle" or [len(p) for _, _, p in lines] == [4],
                [len(p) for _, _, p in lines],
            )


def together(lib):
    def square(x, y, w=30, h=20):
        return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]

    # three by three, one kerf apart: a grid of four and four lines
    rings = [square(x * 32, y * 22) for x in range(3) for y in range(3)]
    lines, states, tolerance = kerf_lines(lib, rings, KERF)
    cuts, report = cut_lines(
        lib, [p for _, _, p in lines], [k for k, _, _ in lines], None, tolerance
    )
    check(
        "a grid one kerf apart: every line once",
        abs(report.length_after - (4 * 3 * 32 + 4 * 3 * 22)) < 1e-6 and states == [0] * 9,
        (report.length_after, states),
    )
    away = removed(cuts, KERF)
    check(
        "a grid one kerf apart: all parts keep their size",
        all(Polygon(r).intersection(away).area < 1e-3 for r in rings),
    )
    rest = box(-1, -1, 95, 65).difference(away)
    check(
        "a grid one kerf apart: nothing is left between them",
        rest.difference(unary_union([Polygon(r) for r in rings]).buffer(1e-3)).area < 1e-3,
    )

    # a corner that points at an edge: a sharp line there would reach 1.21 kerfs from it
    diamond = [(0, 0), (20, 20), (0, 40), (-20, 20)]

    for gap, points in ((KERF, None), (1.2 * KERF, None), (1.22 * KERF, 4)):
        rings = [diamond, square(20 + gap, 0, 30, 40)]
        lines, states, _ = kerf_lines(lib, rings, KERF)
        away = removed([closed(p) for _, _, p in lines], KERF)
        check(
            f"a corner {gap:g} from an edge does not cut into it",
            all(Polygon(r).buffer(-0.011).intersection(away).is_empty for r in rings)
            and states == [0, 0],
            states,
        )
        check(
            f"a corner {gap:g} from an edge is {'sharp' if points else 'round'}, the others are sharp",
            len(lines[0][2]) == 4
            if points
            else len(lines[0][2]) > 10
            and sum(abs(Point(p).distance(Polygon(diamond)) - 1.41421) < 1e-4 for p in lines[0][2])
            == 3,
            len(lines[0][2]),
        )

    lines, states, _ = kerf_lines(lib, [square(0, 0), square(31.9, 0), square(100, 0)], KERF)
    check("closer than the kerf is said", states == [4, 4, 0], states)
    lines, states, _ = kerf_lines(lib, [square(0, 0), square(0, 0)], KERF, sheets=[0, 1])
    check("not between two sheets", states == [0, 0], states)

    # values of the report
    for gap, pairs in ((1.9, 1), (2.5, 0), (3.9, 0), (4.1, 0), (0, 1), (-1, 1)):
        rings = [square(100, 0), square(0, 0), square(30 + gap, 5)]
        lines, states, r = kerf_lines(lib, rings, KERF, facts=True)
        width = min(max(gap, 0), 2 * KERF)
        found = (
            abs(r.smallest_gap - width) < 1e-9
            and r.gaps == pairs
            and (r.gap_a, r.gap_b) == ((1, 2) if gap < 4 else (-1, -1))
        )
        place = (
            gap > 4
            or max(Point(r.gap_x, r.gap_y).distance(Polygon(rings[k])) for k in (1, 2))
            < width / 2 + 1e-9
        )
        check(
            f"a gap of {gap}: width, place, parts",
            found and place,
            (r.smallest_gap, r.gaps, r.gap_a, r.gap_b, r.gap_x, r.gap_y),
        )

    for w, h, cores in (
        (20, 1.9, 0),
        (20, 3.9, 0),
        (20, 4.2, 1),
        (5.9, 5.9, 1),
        (6.1, 6.1, 0),
        (20, 20, 0),
    ):
        for hole in (square(10, 10, w, h), square(10, 10, w, h)[::-1]):
            r = kerf_lines(lib, [square(0, 0, 40, 40), hole], KERF, facts=True)[2]
            check(
                f"a hole of {w} x {h}: {cores} loose piece",
                r.cores == cores and r.gaps == 0,
                (r.cores, r.gaps),
            )

    # The part stays on the left through Cut Lines, wherever a line belongs to one part only.
    rng, given = random.Random(3), []

    for i in range(30):
        x, y = 60 * (i % 6), 60 * (i // 6)
        given += [
            square(x, y, 40, 40)[:: rng.choice((1, -1))],
            square(x + 10, y + 10, 20, 20)[:: rng.choice((1, -1))],
        ]

    given += [square(400, 0), square(432, 0)]
    lines, _, tolerance = kerf_lines(lib, given, KERF)

    for order in (0, 1):
        cuts, report = cut_lines(
            lib, [p for _, _, p in lines], [k for k, _, _ in lines], None, tolerance, order
        )
        alone = [(c, lines[s][1]) for c, s in zip(cuts, report.sources) if s >= 0]
        check(
            f"order {order}: a line of its own keeps the part on the left",
            len(alone) == 60
            and all(
                c[0] == c[-1] and LinearRing(c).is_ccw == (source % 2 == 0) for c, source in alone
            ),
            len(alone),
        )

    # a part in the hole of another one, an engraving, the sheet
    rings = [
        square(12, 12, 6, 6),
        square(0, 0, 30, 30),
        square(10, 10, 10, 10),
        [(2, 2), (8, 2), (8, 4)],
        square(-1, -1, 100, 100),
    ]
    lines, states, tolerance = kerf_lines(lib, rings, KERF, kinds=[0, 0, 0, 1, 2])
    boxes = {source: tuple(round(v, 6) for v in LineString(p).bounds) for _, source, p in lines}
    check(
        "part in a hole, engraving, sheet",
        boxes
        == {
            0: (11, 11, 19, 19),
            1: (-1, -1, 31, 31),
            2: (11, 11, 19, 19),
            3: (2, 2, 8, 4),
            4: (-1, -1, 99, 99),
        }
        and [k for k, _, _ in lines] == [0, 0, 0, 1, 3]
        and states == [0] * 5,
        (boxes, states),
    )
    cuts, report = cut_lines(
        lib, [p for _, _, p in lines], [k for k, _, _ in lines], None, tolerance
    )
    check(
        "the edge of the sheet is cut, the ring in the hole once",
        abs(report.length_after - (4 * 32 + 4 * 8 + 8)) < 1e-6,
        report.length_after,
    )

    given = [square(0, 0), [(1, 1), (5, 5)]]
    lines, states, _ = kerf_lines(lib, given, 0, kinds=[0, 1])
    check("no kerf changes nothing", [p for _, _, p in lines] == given and states == [0, 0])
    report = KerfReport(struct_size=C.sizeof(KerfReport))

    for wrong in (-1.0, math.nan, math.inf):
        check(
            f"a kerf of {wrong} is refused",
            lib.on_kerf_lines(
                0,
                None,
                None,
                None,
                None,
                C.c_double(wrong),
                None,
                0,
                None,
                None,
                None,
                0,
                None,
                C.byref(report),
            )
            == solve.ERR_INPUT,
        )

    # far from the origin, in metres and in millimetres
    for size, at in ((1, 1e6), (1e-3, 0), (1e-3, 5e3)):
        ring = [(x * size + at, y * size + at) for x, y in square(0, 0)]
        ((_, _, p),) = kerf_lines(lib, [ring], KERF * size)[0]
        off = max(abs(Point(q).distance(Polygon(ring)) - math.sqrt(0.5) * KERF * size) for q in p)
        check(f"size {size}, at {at:g}: exact", off < 1e-6 * size + 1e-9 * at / 1e3, off)

    # any simple polygon: never into the part, never further than needed
    rng, worst, far = random.Random(5), 0.0, 0.0

    for _ in range(150):
        n = rng.randint(3, 40)
        ring = [
            (r * math.cos(a), r * math.sin(a))
            for a in sorted(rng.uniform(0, 2 * math.pi) for _ in range(n))
            for r in [rng.uniform(4, 30)]
        ]

        if not Polygon(ring).is_valid or Polygon(ring).area < 5:
            continue

        for hole in (False, True):
            rings = [square(-50, -50, 100, 100), ring] if hole else [ring]
            lines = [
                p for _, source, p in kerf_lines(lib, rings, KERF)[0] if source == len(rings) - 1
            ]
            edge = LinearRing(ring)

            for p in lines:
                worst = max(worst, 1 - LinearRing(p).distance(edge) / (KERF / 2))

            true = (
                Polygon(ring).buffer(-KERF / 2, quad_segs=128)
                if hole
                else Polygon(ring).buffer(KERF / 2, quad_segs=128)
            )
            mine = Polygon()

            for p in lines:
                mine = mine.symmetric_difference(Polygon(p))

            wrong = (
                mine.difference(true.buffer(5e-3)) if hole else true.difference(mine.buffer(5e-3))
            )  # sharp corners only on the other side
            far = max(far, wrong.area)

    check(
        "150 random outlines, as parts and as holes: half a kerf away everywhere",
        worst < 1.5e-3 and far < 1e-3,
        (worst, far),
    )


def options(lib, solver, **changed):
    o = Options(struct_size=C.sizeof(Options))
    assert lib.on_nest_options_default(solver, C.byref(o)) == 0

    for name, value in (
        {
            "rounds": 600,
            "generations": 3,
            "restarts": 3,
            "threads": 1,
            "exact_fit": 0,
            "fewer_sheets": 0,
        }
        | changed
    ).items():
        setattr(o, name, value)

    return o


def cuts_of(lib, job):
    """[(part, copy, sheet, hole, points)] of on_nest_cuts"""
    counts = (C.c_int * 2)()
    assert lib.on_nest_cuts(job.job, counts, None, None) == 0, job.error()
    n, m = counts
    rings, xyz = (CutRing * max(1, n))(), (C.c_double * (3 * m + 3))()
    rings[0].struct_size = C.sizeof(CutRing)
    assert lib.on_nest_cuts(job.job, counts, rings, xyz) == 0
    points, out = iter(zip(xyz[::3], xyz[1::3])), []

    for r in rings[:n]:
        out.append((r.part, r.copy, r.sheet, r.hole, [next(points) for _ in range(r.points)]))

    return out


def placed_rings(lib, job):
    """{(part, copy): (sheet, polygon)} from the placements"""
    n = job.copies
    part, copy, sheet, at = ints([0] * n), ints([0] * n), ints([0] * n), (solve.Placement * n)()
    assert lib.on_nest_result_drawn(job.job, n, part, copy, sheet, at) == n
    out = {}

    for i in range(n):

        def move(ring):
            return [
                (at[i].m00 * x + at[i].m01 * y + at[i].tx, at[i].m10 * x + at[i].m11 * y + at[i].ty)
                for x, y in ring
            ]

        rings = [move(r) for r in job.parts[part[i]]]

        if sheet[i] >= 0:
            out[part[i], copy[i]] = (sheet[i], Polygon(rings[0], rings[1:]))

    return out


def a_job(lib, kind):
    job = solve.Job(lib)

    if kind == "rectangles":
        job.drawn_sheet(solve.rectangle(400, 300), copies=0)
        job.drawn_part(solve.rectangle(120, 80), copies=8)
        job.drawn_part(solve.rectangle(60, 50), copies=8)
    else:
        job.drawn_sheet(solve.rectangle(500, 400), closed(arc(250, 200, 30, 0, 350, 35)), copies=0)

        for name in (
            "gear",
            "with a hole",
            "sharp triangle",
            "arcs as polylines",
            "thin neck",
            "notch, too narrow",
            "holes of 1.9 and 2.1",
        ):
            outline, holes, _ = SHAPES[name]
            job.drawn_part(
                closed(
                    [(1.7 * x, 1.7 * y) for x, y in outline]
                    if name != "holes of 1.9 and 2.1"
                    else outline
                ),
                *(closed(h) for h in holes if name in ("gear", "holes of 1.9 and 2.1")),
                copies=4,
            )

    return job


def nests(lib):
    for solver, name in enumerate(SOLVERS):
        for kind, kerf, spacing, margin in (
            ("rectangles", 0.2, 0, -1),
            ("rectangles", 3, 0, 0),
            ("rectangles", 2, 5, 1),
            ("mixed", 2, 0, -1),
            ("mixed", 1.5, 4, 10),
        )[1 if QUICK else 0 :: 2 if QUICK else 1]:
            job = a_job(lib, kind)
            left = job.solve(
                options(
                    lib,
                    solver,
                    rotations=4 if kind == "rectangles" else -1,
                    spacing=spacing,
                    margin=margin,
                    kerf=kerf,
                )
            )
            case = f"{name}, {kind}, kerf {kerf}, spacing {spacing}, margin {margin}"
            parts, cuts = placed_rings(lib, job), cuts_of(lib, job)
            _, sheets, messages = job.drawn_result()
            codes = {m[0] for m in messages if m[0] < 6}
            check(
                f"{case}: all placed, room is raised with a message",
                left == 0 and codes == ({5} if spacing < kerf or 0 <= margin < kerf / 2 else set()),
                (left, messages, job.error()),
            )
            narrow = {m[1]: (m[0], m[2]) for m in messages if m[0] in (6, 7, 8)}
            # part 5 is a notch of 3.2, wide enough for these kerfs; part 6 has holes of 1.9 and 2.1
            check(
                f"{case}: narrow holes are said",
                narrow == ({6: (6, 1)} if kind == "mixed" and kerf == 2 else {}),
                narrow,
            )
            away = {
                s: removed([closed(p) for _, _, t, _, p in cuts if t == s], kerf)
                for s in range(len(sheets))
            }
            deep = max(
                p.buffer(-0.006 * kerf).intersection(away[s]).area for s, p in parts.values()
            )
            check(f"{case}: no part loses material to any cut", deep == 0, deep)
            every = min(
                (
                    a.distance(b)
                    for i, (s, a) in enumerate(parts.values())
                    for t, b in list(parts.values())[:i]
                    if s == t
                ),
                default=9,
            )
            check(
                f"{case}: the distance is kept",
                every > max(spacing, kerf) - 1e-3 * max(1, kerf),
                every,
            )
            half, wrong = kerf / 2, 0.0

            for p, c, s, hole, points in cuts:
                line, (t, shape) = LinearRing(points), parts[p, c]
                wrong = max(wrong, abs(line.distance(shape.boundary) - half), s != t)

            check(f"{case}: every line is half a kerf beside its part", wrong < 2e-3 * kerf, wrong)
            missing = [k for k in parts if not any((c[0], c[1]) == k and not c[3] for c in cuts)]
            check(f"{case}: every placed copy has its outline cut", not missing, missing)

            sheet_rings = [r for rings, _ in sheets for r in rings]
            of = [s for s, (rings, _) in enumerate(sheets) for _ in rings]
            outlines = [
                list(r.coords) for _, p in parts.values() for r in (p.exterior, *p.interiors)
            ]
            which = [s for s, p in parts.values() for _ in (p.exterior, *p.interiors)]
            lines, states, tolerance = kerf_lines(
                lib,
                outlines + sheet_rings,
                kerf,
                [0] * len(outlines) + [2] * len(sheet_rings),
                which + of,
            )
            check(
                f"{case}: the same from the outlines alone",
                len(lines) == len(cuts) + len(sheet_rings)
                and max(
                    LinearRing(a[2]).hausdorff_distance(LinearRing(b[4]))
                    for a, b in zip(lines, cuts)
                )
                < 1e-5,
            )
            once, report = cut_lines(
                lib,
                [p for _, _, p in lines],
                [k for k, _, _ in lines],
                [(which + of)[i] for _, i, _ in lines],
                tolerance,
            )

            # the whole way, solver to shared lines: what is left of the sheet around a part is the
            # part as drawn
            if spacing == 0:
                tool = {s: [] for s in range(len(sheets))}

                for line in once:
                    tool[
                        next(
                            t
                            for t, (rings, _) in enumerate(sheets)
                            if Polygon(rings[0]).buffer(kerf).covers(LineString(line))
                        )
                    ].append(line)

                tool = {s: removed(v, kerf) for s, v in tool.items()}
                small = large = 0.0

                for s, p in parts.values():
                    small = max(small, p.buffer(-0.01 * kerf - 1e-3).intersection(tool[s]).area)
                    want = finished(
                        list(p.exterior.coords), [list(i.coords) for i in p.interiors], kerf
                    )
                    around = Polygon(p.exterior).buffer(0.5 * kerf).difference(tool[s])

                    for i in p.interiors:  # the piece in a hole falls out
                        around = around.difference(Polygon(i).buffer(-0.5 * kerf))

                    large = max(large, around.difference(want.buffer(0.1 * kerf + 1e-3)).area)

                check(f"{case}: after Cut Lines no part is smaller than drawn", small == 0, small)
                check(f"{case}: after Cut Lines no part is larger than drawn", large < 1e-6, large)
                saved = 1 - report.length_after / report.length_before
                print(
                    f"      {100 * saved:.1f} % of the length is saved, {report.shared} shared pieces"
                )
                check(
                    f"{case}: lines are shared",
                    kind != "rectangles" or saved > (0.07 if solver == 1 else 0.2),
                    saved,
                )

    # three parts fill the width of the sheet: a margin as wide as the kerf would need a second one
    for solver, name in enumerate(SOLVERS):
        for margin, spacing, edge in (
            (-1, 0, 0.1),
            (-1, 0.15, 0.15),
            (-1, 0.5, 0.5),
            (0.3, 0, 0.3),
        ):
            job = solve.Job(lib)
            job.drawn_sheet(
                solve.rectangle(300.01 + 2 * edge + 2 * max(spacing, 0.2), 100.01 + 2 * edge),
                copies=0,
            )
            job.drawn_part(solve.rectangle(100, 100), copies=3)
            left = job.solve(
                options(lib, solver, rotations=1, spacing=spacing, margin=margin, kerf=0.2)
            )
            _, sheets, messages = job.drawn_result()
            check(
                f"{name}: with spacing {spacing} and margin {margin} the edge keeps {edge}",
                left == 0
                and len(sheets) == 1
                and [m[2] for m in messages] == ([1] if spacing < 0.2 else []),
                (left, len(sheets), messages),
            )

    job = a_job(lib, "rectangles")
    job.solve(options(lib, 0, rotations=4))
    parts, cuts = placed_rings(lib, job), cuts_of(lib, job)
    check(
        "without a kerf the lines to cut are the outlines",
        len(cuts) == len(parts)
        and all(Polygon(c[4]).symmetric_difference(parts[c[0], c[1]][1]).area == 0 for c in cuts),
    )
    check(
        "a kerf below 0 is refused",
        job.solve(options(lib, 0, kerf=-1)) == solve.ERR_INPUT and "kerf" in job.error(),
        job.error(),
    )
    job = solve.small(lib)
    check(
        "a kerf needs drawn parts",
        job.solve(options(lib, 0, kerf=1)) == solve.ERR_INPUT and "drawn" in job.error(),
        job.error(),
    )


def room(lib):
    """For callers that grow the outlines themselves: spacing and margin as on_nest_solve takes them."""
    lib.on_kerf_room.argtypes = [C.c_double, C.c_void_p, C.c_void_p, C.c_int, C.c_char_p]

    for kerf, spacing, margin, want in (
        (0, 0, 0, (0, 0, 0)),
        (2, 5, 1, (5, 1, 0)),
        (2, 0, 3, (2, 3, 1)),
        (2, 3, 0, (3, 1, 1)),
        (2, 1, 0.5, (2, 1, 2)),
        (2, 5, -1, (5, 5, 0)),
        (2, 0, -1, (2, 1, 1)),
        (0, 4, -1, (4, 4, 0)),
    ):
        s, m, text = C.c_double(spacing), C.c_double(margin), C.create_string_buffer(500)
        size = lib.on_kerf_room(kerf, C.byref(s), C.byref(m), 500, text)
        said = [line for line in text.value.decode().split("\n") if line]
        check(
            f"room for a kerf of {kerf} in spacing {spacing}, margin {margin}",
            size == len(text.value) and (s.value, m.value, len(said)) == want,
            (s.value, m.value, said),
        )

        if size > 0:
            s.value, m.value = spacing, margin
            check(
                "  a buffer that is too small changes nothing",
                lib.on_kerf_room(kerf, C.byref(s), C.byref(m), size - 1, text) == -size
                and s.value == spacing,
            )

    check(
        "room for a kerf below 0 is refused",
        lib.on_kerf_room(-1, C.byref(s), C.byref(m), 500, text) == solve.ERR_INPUT,
    )


def few_job(lib):
    """Parts cut from sheets, about seven a sheet: the solvers need more sheets, the search over groups finds fewer."""
    job = solve.Job(lib)
    job.drawn_sheet(solve.rectangle(600, 400), copies=0)

    for ring, copies in (
        (solve.rectangle(330, 180), 6),
        (solve.rectangle(250, 200), 6),
        (closed([(0, 0), (260, 0), (260, 90), (100, 190), (0, 190)]), 6),
        (closed([(0, 0), (240, 0), (0, 150)]), 8),
        (solve.rectangle(190, 90), 8),
    ):
        job.drawn_part(ring, copies=copies)

    return job


def few_parts(lib):
    """The search over which parts share a sheet keeps the room for the cut."""

    for solver, name in enumerate(SOLVERS):
        used = []

        for search in (0, 1):
            job = few_job(lib)
            left = job.solve(
                options(lib, solver, kerf=3, spacing=0, fewer_sheets=search, rotations=0)
            )
            parts, cuts = placed_rings(lib, job), cuts_of(lib, job)
            away = {
                s: removed([closed(p) for _, _, t, _, p in cuts if t == s], 3)
                for s, _ in parts.values()
            }
            deep = max(p.buffer(-0.02).intersection(away[s]).area for s, p in parts.values())
            near = [m for m in job.drawn_result()[2] if m[0] == 8]
            check(
                f"{name}, few parts a sheet, search {search}: no part loses material",
                left == 0 and deep == 0 and not near,
                (left, deep, near),
            )
            used.append(len(away))

        check(
            f"{name}, few parts a sheet: the search does not use more sheets",
            used[1] <= used[0],
            used,
        )
        print(f"      {used[0]} sheets, {used[1]} with the search")


def as_before(lib, old):
    """kerf 0: the same layouts, bit for bit, as a library without a kerf."""

    for solver, name in enumerate(SOLVERS):
        for kind in ("rectangles", "mixed"):
            for seed, spacing, margin in ((1, 0, -1), (2, 0, -1), (3, 3, 1), (4, 3, 8), (5, 6, -1))[
                2 if QUICK else 0 : 4 if QUICK else 5
            ]:
                results = []

                for library, make in ((lib, options), (old, solve.options)):
                    job = a_job(library, kind)
                    left = job.solve(
                        make(
                            library,
                            solver,
                            seed=seed,
                            spacing=spacing,
                            margin=margin,
                            exact_fit=1,
                            fewer_sheets=int(seed == 1),
                        )
                    )
                    n = job.copies
                    group, copy, sheet, at = (
                        ints([0] * n),
                        ints([0] * n),
                        ints([0] * n),
                        (solve.Placement * n)(),
                    )
                    library.on_nest_result_drawn(job.job, n, group, copy, sheet, at)
                    results.append(
                        (
                            left,
                            bytes(group),
                            bytes(copy),
                            bytes(sheet),
                            bytes(at),
                            job.drawn_result()[2],
                        )
                    )

                check(
                    f"{name}, {kind}, seed {seed}, spacing {spacing}, margin {margin}: as without a kerf",
                    results[0] == results[1] and results[0][0] >= 0,
                )


def load(folder, files):
    lib = solve.load([shutil.copy(f, folder) for f in files][0])

    if hasattr(lib, "on_kerf_lines"):
        lib.on_kerf_lines.argtypes = [
            C.c_int,
            *[C.c_void_p] * 4,
            C.c_double,
            C.c_void_p,
            C.c_int,
            *[C.c_void_p] * 3,
            C.c_int,
            C.c_void_p,
            C.c_void_p,
        ]

    if hasattr(lib, "on_nest_cuts"):
        lib.on_nest_cuts.argtypes = [C.c_void_p] * 4

    return lib


def main():
    files = sys.argv[1:4]
    before = next(
        (
            sys.argv[i + 1]
            for i, a in enumerate(sys.argv)
            if a in ("--before", "--only-before")
            and i + 1 < len(sys.argv)
            and not sys.argv[i + 1].startswith("--")
        ),
        None,
    )

    with tempfile.TemporaryDirectory() as new, tempfile.TemporaryDirectory() as old:
        lib = load(new, files)

        if "--only-before" not in sys.argv:
            room(lib)
            single(lib)
            overlapping(lib)
            together(lib)
            nests(lib)
            few_parts(lib)

        if before:
            as_before(lib, load(old, [before, *files[1:]]))

    print("passed" if not failed else f"{failed} failed")

    return failed != 0


if __name__ == "__main__":
    sys.exit(main())
