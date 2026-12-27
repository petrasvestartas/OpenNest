"""Tests of on_cut_lines (part of the nfp_nest library), checked with Shapely and plain geometry.

    python cut_lines_test.py path/to/nfp_nest.so [path/to/nest_physics.so] [--quick]

Every result is checked in the same way: the output covers the input within the tolerance and the other way round, no
line comes twice, the number of lines is the least possible for the graph that the output itself forms, and the
report is right. Then exact lengths for grids, real nests with offset 0, odd input, and time.
"""

import collections
import ctypes as C
import math
import random
import sys
import time

import numpy as np
from shapely import STRtree
from shapely.geometry import LineString
from shapely.geometry import MultiLineString
from shapely.geometry import Point
from shapely.geometry import Polygon

ARGS = [a for a in sys.argv[1:] if not a.startswith("--")]
QUICK = "--quick" in sys.argv
RING, OPEN, SHEET, AREA = 0, 1, 2, 3
GROWTH = 6  # limit for the time of four times the input, at most 3.3 when measured
bad = 0


class Report(C.Structure):
    _fields_ = [
        (n, C.c_double)
        for n in ("length_before", "length_after", "sheet_edge", "travel", "tolerance")
    ] + [(n, C.c_int) for n in ("starts_before", "lines", "points", "shared")]


class Settings(C.Structure):  # on_nfp_settings
    _fields_ = [
        (n, C.c_int)
        for n in (
            "struct_size",
            "rotations",
            "placement",
            "seed",
            "mutation",
            "population",
            "generations",
            "attempts",
            "all_rotations",
            "exact_nfp",
            "use_holes",
            "simplify",
            "input_order",
            "reserved",
        )
    ] + [(n, C.c_double) for n in ("spacing", "curve_tolerance", "rotation_limit")]


class Placement(C.Structure):
    _fields_ = [(n, C.c_double) for n in ("m00", "m01", "m10", "m11", "tx", "ty", "tz")]


class NpParams(C.Structure):
    _fields_ = [
        ("num_rotations", C.c_int),
        ("spacing", C.c_double),
        ("simplify_tolerance", C.c_double),
        ("seed", C.c_int),
        ("time_budget_secs", C.c_double),
        ("iter_budget", C.c_longlong),
        ("iter_mode", C.c_int),
        ("max_sheets", C.c_int),
        ("n_starts", C.c_int),
        ("part_holes_mode", C.c_int),
        ("pole_max", C.c_int),
        ("final_compact", C.c_int),
        ("fit_mode", C.c_int),
        ("n_threads", C.c_int),
    ]


lib = C.CDLL(ARGS[0]) if ARGS else None
Line = collections.namedtuple("Line", "points index sheet source closed")


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def dbls(v):
    return (C.c_double * max(1, len(v)))(*v)


def check(ok, name):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", name, flush=True)


def cut(polylines, tolerance=0.0, kinds=None, sheets=None, order=1):
    """(lines, report) of on_cut_lines."""
    flat = np.array([p for r in polylines for p in r], dtype=float).reshape(-1, 2)
    xy, sizes, report = (
        flat.ctypes.data_as(C.POINTER(C.c_double)),
        ints([len(r) for r in polylines]),
        Report(),
    )
    kinds, sheets = (ints(v) if v is not None else None for v in (kinds, sheets))

    def call(n, m, s, *o):
        return lib.on_cut_lines(
            len(polylines),
            sizes,
            xy,
            kinds,
            sheets,
            C.c_double(tolerance),
            order,
            n,
            *o[:3],
            m,
            o[3],
            s,
            o[4],
            C.byref(report),
        )

    n = call(0, 0, 0, None, None, None, None, None)
    assert n <= 0 and n > -1000000000, n
    n, m = report.lines, report.points
    size, sheet, source, at, both = (
        ints([0] * n),
        ints([0] * n),
        ints([0] * n),
        ints([0] * m),
        ints([0] * 2 * report.shared),
    )
    assert call(n, m, report.shared, size, sheet, source, at, both) == n
    lines, i, flat = [], 0, flat.tolist()

    for k in range(n):
        index = at[i : i + size[k]]
        i += size[k]
        lines.append(
            Line(
                [tuple(flat[j]) for j in index],
                index,
                sheet[k],
                source[k],
                len(index) > 2 and index[0] == index[-1],
            )
        )

    report.common = (
        sum(math.dist(flat[a], flat[b]) for a, b in zip(both[::2], both[1::2]))
        if report.shared
        else 0.0
    )

    return lines, report


def length(points):
    return sum(math.dist(a, b) for a, b in zip(points, points[1:]))


def closed(ring):
    return [*ring, ring[0]]


def twice(lines, tol):
    """Length that is cut twice: parallel pieces closer than half the tolerance."""
    seg = [(a, b) for line in lines for a, b in zip(line.points, line.points[1:]) if a != b]
    shapes = [LineString(s) for s in seg]
    first, second = STRtree(shapes).query(shapes, predicate="dwithin", distance=0.5 * tol)
    total = 0.0

    for i, j in zip(first, second):
        if i >= j:
            continue

        (a, b), (c, d) = seg[i], seg[j]
        n = math.dist(a, b)
        u = ((b[0] - a[0]) / n, (b[1] - a[1]) / n)
        s = sorted((p[0] - a[0]) * u[0] + (p[1] - a[1]) * u[1] for p in (c, d))
        lo, hi = max(0, s[0]), min(n, s[1])

        if hi - lo < 4 * tol:
            continue

        w = [abs((p[0] - a[0]) * u[1] - (p[1] - a[1]) * u[0]) for p in (c, d)]

        if max(w) < 0.5 * tol:
            total += hi - lo

    return total


def least_lines(lines):
    """Least number of lines for the drawing these lines make: from the nodes with an odd number of ends."""
    degree, up = collections.Counter(), {}

    def root(p):
        while up.setdefault(p, p) != p:
            p = up[p]

        return p

    # a line can pass another one's end without a point there: put those points back
    every = sorted({p for line in lines for p in line.points})
    tree = STRtree([Point(p) for p in every])
    tiny = 1e-9 * max(1.0, max(abs(c) for p in every for c in p))

    for line in lines:
        for a, b in zip(line.points, line.points[1:]):
            near = tree.query(LineString([a, b]), predicate="dwithin", distance=tiny)
            on = sorted(
                {every[k] for k in near} | {a, b},
                key=lambda p: (p[0] - a[0]) * (b[0] - a[0]) + (p[1] - a[1]) * (b[1] - a[1]),
            )

            for p, q in zip(on, on[1:]):
                degree[p] += 1
                degree[q] += 1
                up[root(p)] = root(q)

    odd = collections.Counter(root(p) for p, d in degree.items() if d % 2)

    return sum(max(1, odd[r] // 2) for r in {root(p) for p in degree})


def problem(polylines, lines, report, kinds=None, exact=False, left_out=False):
    """What is wrong with a result, or an empty text."""
    kinds = kinds or [RING] * len(polylines)
    tol = report.tolerance
    size = max(1.0, max((abs(c) for r in polylines for p in r for c in p), default=1.0))
    eps = 1e-9 * size + 1e-6 * tol
    drawn = [
        closed(r) if k == RING else r for r, k in zip(polylines, kinds) if k != SHEET and len(r) > 1
    ]
    drawn = [r for r in drawn if length(r) > 0]
    before, after = sum(map(length, drawn)), sum(length(line.points) for line in lines)

    if (
        abs(before - report.length_before) > 1e-9 * before + eps
        or len(drawn) != report.starts_before
    ):
        return "length or starts before"

    if abs(after - report.length_after) > 1e-9 * after + eps:
        return "length after"

    if not drawn:
        return "" if not lines else "lines out of nothing"

    a, b = (
        MultiLineString(drawn),
        MultiLineString([line.points for line in lines]) if lines else MultiLineString(),
    )

    if not a.buffer(tol + eps, quad_segs=32).buffer(1e-3 * tol).covers(b):
        return "the output leaves the input"

    if not left_out and not b.buffer(tol + eps, quad_segs=32).buffer(1e-3 * tol).covers(a):
        return "something is not cut"

    double = twice(lines, tol)

    if double > 0:
        return f"{double:.6g} is cut twice"

    if exact and least_lines(lines) != len(lines):
        return f"{len(lines)} lines, {least_lines(lines)} are enough"

    for line in lines:
        if line.source < 0:
            continue

        want = [
            p
            for k, p in enumerate(polylines[line.source])
            if not k or p != polylines[line.source][k - 1]
        ]

        if kinds[line.source] == RING:
            while want[-1] == want[0]:
                want.pop()

            want = closed(want)

        if line.closed and line.points[0] in want:  # it may start at another of its points
            k = want.index(line.points[0])
            want = [*want[k:], *want[1 : k + 1]]

        if line.points != want and (kinds[line.source] == RING or line.points != want[::-1]):
            return "an untouched part was changed"

    return ""


def travel(lines):
    """The empty moves, from the lowest corner of the first sheet."""
    first = (
        [p for line in lines if line.sheet == lines[0].sheet for p in line.points] if lines else []
    )
    pen, total = (min(p[0] for p in first), min(p[1] for p in first)) if lines else None, 0.0

    for k, line in enumerate(lines):
        if k and line.sheet != lines[k - 1].sheet:
            on = [p for m in lines if m.sheet == line.sheet for p in m.points]
            pen = (min(p[0] for p in on), min(p[1] for p in on))

        total += math.dist(pen, line.points[0])
        pen = line.points[-1]

    return total


def bad_order(polylines, kinds=None, sheets=None, tolerance=0.0):
    """What the short way does wrong compared with the order of the parts, or an empty text."""
    kinds = kinds or [RING] * len(polylines)
    plain, before = cut(polylines, tolerance, kinds, sheets, 0)
    lines, after = cut(polylines, tolerance, kinds, sheets, 1)
    text = problem(polylines, lines, after, kinds)

    if text:
        return text

    if (
        len(plain) != len(lines)
        or abs(before.length_after - after.length_after)
        > 1e-9 * before.length_after + after.tolerance
    ):
        return f"{len(plain)} lines of {before.length_after:.9g}, with the short way {len(lines)} of {after.length_after:.9g}"

    if [line.sheet for line in lines] != sorted(line.sheet for line in lines):
        return "not sheet after sheet"

    if (
        abs(travel(lines) - after.travel) > 1e-6 * after.travel + 1e-9
        or after.travel > before.travel * (1 + 1e-9) + 1e-9
    ):
        return f"travel {after.travel:.9g}, measured {travel(lines):.9g}, order of the parts {before.travel:.9g}"

    up = list(range(len(lines)))  # lines that touch belong together
    shapes = [LineString(line.points) for line in lines]

    def root(i):
        while up[i] != i:
            i = up[i]

        return i

    for i, j in zip(*STRtree(shapes).query(shapes, predicate="dwithin", distance=after.tolerance)):
        if lines[i].sheet == lines[j].sheet:
            up[root(i)] = root(j)

    groups = collections.defaultdict(list)

    for i in range(len(lines)):
        groups[root(i)].append(i)

    for k, r in enumerate(polylines):
        if kinds[k] != RING or len(set(r)) < 3 or not Polygon(r).is_valid:
            continue

        part, edge = Polygon(r), LineString(closed(r))
        near = STRtree(shapes).query(edge, predicate="dwithin", distance=after.tolerance)
        border = [
            i
            for i in near
            if (not sheets or lines[i].sheet == sheets[k])
            and shapes[i].intersection(edge.buffer(after.tolerance)).length > 3 * after.tolerance
        ]

        if not border:
            continue

        own = root(border[0])

        for g, of in groups.items():
            inside = (
                g != own
                and lines[of[0]].sheet == lines[own].sheet
                and all(part.contains(shapes[i]) for i in of)
            )

            if inside and max(of) > min(groups[own]):
                return "a border is cut before something inside it"

    return ""


def shortest(lines):
    """Least travel for loose lines, by trying every order, direction and start; every line after those inside it."""
    n, shapes = len(lines), [LineString(line.points) for line in lines]
    first = [
        sum(
            1 << j
            for j in range(n)
            if j != i and lines[i].closed and Polygon(lines[i].points).contains(shapes[j])
        )
        for i in range(n)
    ]
    ways = [
        [(p, p) for p in line.points[1:]]
        if line.closed
        else [(line.points[0], line.points[-1]), (line.points[-1], line.points[0])]
        for line in lines
    ]
    every = [p for line in lines for p in line.points]
    best = {(0, (min(p[0] for p in every), min(p[1] for p in every))): 0.0}

    for _ in range(n):
        more = {}

        for (done, pen), d in best.items():
            for i in range(n):
                if done >> i & 1 or first[i] & ~done:
                    continue

                for a, b in ways[i]:
                    key, e = (done | 1 << i, b), d + math.dist(pen, a)

                    if e < more.get(key, math.inf):
                        more[key] = e

        best = more

    return min(best.values())


def shortest_connected(lines):
    """Least travel for a connected drawing: the moves pair up the odd nodes, one starts and one ends."""
    odd = [p for line in lines for p in (line.points[0], line.points[-1])]
    every = [p for line in lines for p in line.points]
    corner = (min(p[0] for p in every), min(p[1] for p in every))
    best = {0: 0.0}
    full = (1 << len(odd)) - 1

    for state in range(
        full
    ):  # the lowest open node goes with another one, or is the start or the end
        if (
            (state & full) not in best
            and (state | 1 << len(odd)) not in best
            and (state | 2 << len(odd)) not in best
            and (state | 3 << len(odd)) not in best
        ):
            continue

        for flags in range(4):
            d = best.get(state | flags << len(odd))

            if d is None:
                continue

            i = next(k for k in range(len(odd)) if not state >> k & 1)
            to = [
                (state | 1 << i | 1 << j | flags << len(odd), d + math.dist(odd[i], odd[j]))
                for j in range(i + 1, len(odd))
                if not state >> j & 1
            ]

            if not flags & 1:
                to.append((state | 1 << i | (flags | 1) << len(odd), d + math.dist(corner, odd[i])))

            if not flags & 2:
                to.append((state | 1 << i | (flags | 2) << len(odd), d))

            for key, e in to:
                if e < best.get(key, math.inf):
                    best[key] = e

    return best[full | 3 << len(odd)]


def rect(x, y, w, h):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def moved(polylines, f=1.0, dx=0.0, dy=0.0, turn=0.0):
    c, s = math.cos(turn), math.sin(turn)
    return [[(f * (c * x - s * y) + dx, f * (s * x + c * y) + dy) for x, y in r] for r in polylines]


# ---- nests ---------------------------------------------------------------------------------------


def nest_nfp(parts, w, h, sheets=6, **options):
    """[(sheet, rings)] in sheet coordinates. parts: (rings, copies)."""
    lib.on_nest_create.restype = C.c_void_p
    job = C.c_void_p(lib.on_nest_create())

    def flat(rings):
        return dbls([c for r in rings for x, y in closed(r) for c in (x, y, 0.0)])

    def sizes(rings):
        return ints([len(r) + 1 for r in rings])

    for k in range(sheets):
        assert (
            lib.on_nest_add_sheet(
                job, 0, 1, sizes([rect(0, 0, w, h)]), flat([rect(2 * w * k, 0, w, h)])
            )
            >= 0
        )

    for k, (rings, copies) in enumerate(parts):
        assert (
            lib.on_nest_add_group(job, 0, len(rings), sizes(rings), flat(rings), copies, 0, k) >= 0
        )

    s = Settings(C.sizeof(Settings), 4, 1, 30, 10, 10, 12, 1, 1, 1, 1, 0, 0, 0, 0.0, 0.0, 360.0)

    for k, v in options.items():
        setattr(s, k, v)

    assert lib.on_nest_solve_nfp(job, C.byref(s)) == 1
    n = -lib.on_nest_result(job, 0, None, None, None)
    group, sheet, at, used = ints([0] * n), ints([0] * n), (Placement * n)(), ints([0] * 2 * sheets)
    lib.on_nest_result(job, n, group, sheet, at)
    lib.on_nest_result_sheets(job, sheets, used)
    out = [
        (
            s,
            [
                [
                    (
                        a.m00 * x + a.m01 * y + a.tx - 2 * w * used[2 * s + 1],
                        a.m10 * x + a.m11 * y + a.ty,
                    )
                    for x, y in r
                ]
                for r in parts[g][0]
            ],
        )
        for g, s, a in zip(group, sheet, at)
        if s >= 0
    ]
    lib.on_nest_destroy(job)

    return out


def nest_physics(parts, w, h, sheets=6, **options):
    np_lib = C.CDLL(ARGS[1])
    items = [rings for rings, copies in parts for _ in range(copies)]
    n = len(items)
    p = NpParams(
        num_rotations=4,
        seed=100,
        iter_mode=1,
        iter_budget=1000,
        max_sheets=sheets,
        n_starts=1,
        part_holes_mode=1,
        pole_max=48,
        final_compact=1,
        n_threads=2,
    )

    for k, v in options.items():
        setattr(p, k, v)

    def flat(rings):
        return dbls([c for r in rings for q in r for c in q])

    holes = [r for rings in items for r in rings[1:]]
    tx, ty, an, sid, used = dbls([0] * n), dbls([0] * n), dbls([0] * n), ints([0] * n), C.c_int()
    assert (
        np_lib.np_nest(
            n,
            ints([len(r[0]) for r in items]),
            flat([r[0] for r in items]),
            None,
            sheets,
            ints([4] * sheets),
            flat([rect(0, 0, w, h)] * sheets),
            None,
            None,
            None,
            ints([len(r) - 1 for r in items]),
            ints([len(r) for r in holes]),
            flat(holes),
            C.byref(p),
            tx,
            ty,
            an,
            sid,
            C.byref(used),
        )
        == 0
    )

    return [(sid[i], moved(items[i], 1, tx[i], ty[i], an[i])) for i in range(n) if sid[i] >= 0]


def spread(nest, w):
    """All rings of a nest side by side, their sheet numbers, and the sheets."""
    rings = [[(x + 1.2 * w * s, y) for x, y in r] for s, part in nest for r in part]

    return rings, [s for s, part in nest for _ in part]


def job_parts(name, f=1.0):
    def circle(x, y, r, n):
        return [
            (x + r * math.cos(2 * math.pi * k / n), y + r * math.sin(2 * math.pi * k / n))
            for k in range(n)
        ]

    parts = {
        "rectangles": [
            ([rect(0, 0, 300, 200)], 12),
            ([rect(0, 0, 200, 100)], 16),
            ([rect(0, 0, 150, 100)], 12),
        ],
        "triangles": [([[(0, 0), (240, 0), (0, 160)]], 24), ([[(0, 0), (160, 0), (0, 160)]], 12)],
        "trapezoids": [
            ([[(0, 0), (300, 0), (240, 120), (60, 120)]], 14),
            ([[(0, 0), (200, 0), (140, 120), (0, 120)]], 12),
        ],
        "mixed": [
            ([[(0, 0), (300, 0), (300, 100), (100, 100), (100, 260), (0, 260)]], 6),
            ([rect(0, 0, 200, 160)], 8),
            ([[(0, 0), (200, 0), (100, 170)]], 8),
            ([rect(0, 0, 260, 220), rect(50, 50, 160, 120)[::-1]], 4),
            ([rect(0, 0, 80, 60)], 10),
        ],
        "curved": [
            ([circle(0, 0, 70, 48)], 10),
            (
                [
                    [
                        (0, 0),
                        (200, 0),
                        (200, 90),
                        *[
                            (
                                100 + 100 * math.cos(math.pi * k / 24),
                                90 + 60 * math.sin(math.pi * k / 24),
                            )
                            for k in range(1, 24)
                        ],
                        (0, 90),
                    ]
                ],
                10,
            ),
            ([rect(0, 0, 140, 90)], 10),
        ],
    }[name]

    return [(moved(rings, f), copies) for rings, copies in parts]


# ---- tests ---------------------------------------------------------------------------------------


def exact_grids():
    for f, dx, name in (
        (1.0, 0.0, "mm"),
        (0.001, 0.0, "m"),
        (1.0, 2.5e6, "mm, far from the origin"),
        (0.001, -4321.0, "m, far"),
    ):
        for tol in (0.0, 0.05 * f):
            n, m, w, h = 7, 5, 120 * f, 80 * f
            cells = [rect(dx + w * i, dx + h * j, w, h) for j in range(m) for i in range(n)]
            lines, r = cut(cells, tol)
            text = problem(cells, lines, r, exact=True)
            want = (m + 1) * n * w + (n + 1) * m * h
            odd = 2 * (n - 1) + 2 * (m - 1)
            check(
                not text
                and abs(r.length_after - want) < 1e-8 * want + 1e-9 * abs(dx)
                and len(lines) == odd // 2,
                f"{n} x {m} rectangles, {name}, tolerance {tol:g}: {r.length_before / f:.0f} -> {r.length_after / f:.0f}, {r.starts_before} -> {len(lines)} starts {text}",
            )
            pairs = [t for c in cells for t in ([c[0], c[1], c[2]], [c[2], c[3], c[0]])]
            lines, r = cut(pairs, tol)
            text, want = problem(pairs, lines, r, exact=True), want + n * m * math.hypot(w, h)
            check(
                not text and abs(r.length_after - want) < 1e-8 * want + 1e-9 * abs(dx),
                f"the same cut into triangles, {name} {text}",
            )

    cells = [rect(120 * i, 80 * j, 120, 80) for j in range(5) for i in range(7)]
    lines, r = cut([*cells, rect(0, 0, 840, 400)], 0, [RING] * 35 + [SHEET])
    want = 4 * 840 + 6 * 400
    check(
        not problem([*cells, rect(0, 0, 840, 400)], lines, r, [RING] * 35 + [SHEET], left_out=True)
        and abs(r.length_after - want) < 1e-6
        and abs(r.sheet_edge - 2480) < 1e-6
        and len(lines) == 10,
        "a full sheet needs only the straight cuts between the parts",
    )
    check(abs(r.common - want) < 1e-6, "the shared pieces are those cuts")
    parts = cut([*cells, rect(0, 0, 840, 400)], 0, [RING] * 35 + [SHEET], order=0)
    check(
        all(len(line.points) == 2 for line in parts[0]),
        "and every one of them is one straight line, in the order of the parts",
    )
    check(
        len(lines) == len(parts[0]) and r.travel < 0.5 * parts[1].travel,
        f"the short way: travel {r.travel:.0f} instead of {parts[1].travel:.0f}",
    )
    lines, r = cut([[(x, y) for x, y in c] for c in moved(cells, 1, 0, 0, 0.3)], 0)
    check(
        not problem(moved(cells, 1, 0, 0, 0.3), lines, r, exact=True)
        and abs(r.length_after - (6 * 840 + 8 * 400)) < 1e-6
        and len(lines) == 10,
        "a turned grid gives the same",
    )


def contacts():
    """Every way of touching, with the exact length and number of lines."""
    a = rect(0, 0, 10, 10)
    cases = (
        ("same edge", [a, rect(10, 0, 10, 10)], 70, 1),
        ("same edge, other direction", [a, rect(10, 0, 10, 10)[::-1]], 70, 1),
        ("part of an edge", [a, rect(10, 4, 10, 10)], 74, 1),
        ("short edge inside a long one", [a, rect(10, 3, 5, 4)], 40 + 14, 1),
        (
            "one long edge on several short ones",
            [rect(0, 0, 30, 10), rect(0, 10, 10, 5), rect(10, 10, 12, 5), rect(22, 10, 8, 5)],
            80 + 20 + 40 - 10,
            3,
        ),
        ("corner on an edge", [a, [(10, 5), (15, 2), (15, 8)]], 40 + 6 + 2 * math.hypot(5, 3), 1),
        ("corner on a corner", [a, rect(10, 10, 5, 5)], 60, 1),
        (
            "four corners on one point",
            [a, rect(10, 10, 10, 10), rect(-10, -10, 10, 10), rect(20, 0, 10, 10)],
            160,
            1,
        ),
        ("the same part three times", [a, a, a[::-1]], 40, 1),
        ("crossing parts stay as they are", [a, rect(5, 5, 10, 10)], 80, 2),
        ("nothing shared", [a, rect(11, 0, 10, 10)], 80, 2),
        (
            "a part in a hole that it fills",
            [rect(0, 0, 30, 30), rect(5, 5, 10, 10)[::-1], rect(5, 5, 10, 10)],
            160,
            2,
        ),
        (
            "points in a straight edge",
            [[(0, 0), (4, 0), (10, 0), (10, 10), (0, 10)], rect(10, 0, 10, 10)],
            70,
            1,
        ),
        (
            "a slit drawn there and back",
            [[(0, 0), (10, 0), (10, 5), (5, 5), (10, 5), (10, 10), (0, 10)]],
            45,
            1,
        ),
    )

    for name, rings, want, count in cases:
        for f in (1.0, 0.001):
            for order in (0, 1):
                scaled = moved(rings, f)
                lines, r = cut(scaled, 0, order=order)
                text = problem(scaled, lines, r, exact=name[:8] != "crossing")

                if (
                    f == 1
                    and order
                    or text
                    or abs(r.length_after - want * f) > 1e-9
                    or len(lines) != count
                ):
                    check(
                        not text and abs(r.length_after - want * f) < 1e-9 and len(lines) == count,
                        f"{name}: {r.length_after / f:g} in {len(lines)} lines, expected {want:g} in {count} {text}",
                    )

    lines, _ = cut([a, rect(11, 0, 10, 10), rect(3, 3, 2, 2), rect(3.5, 3.5, 1, 1)], 0, order=0)
    check(
        [line.source for line in lines] == [3, 2, 0, 1],
        "the inside of a part comes before its border",
    )
    lines, _ = cut([a, rect(11, 0, 10, 10), rect(3, 3, 2, 2), rect(3.5, 3.5, 1, 1)], 0)
    order = [line.source for line in lines]
    check(order.index(3) < order.index(2) < order.index(0), "also with the short way")
    lines, r = cut([a, [(10, 0), (20, 0), (20, 10)], [(2, 2), (3, 3)]], 0, [RING, OPEN, OPEN])
    check(
        len(lines) == 2 and r.starts_before == 3 and abs(r.length_after - 60 - math.sqrt(2)) < 1e-9,
        "open lines join closed parts",
    )
    lines, r = cut([a, rect(10, 0, 10, 10)], 0, sheets=[0, 1])
    check(
        len(lines) == 2 and r.length_after == 80 and [line.sheet for line in lines] == [0, 1],
        "parts on different sheets are not joined",
    )
    two = [a, rect(10, 0, 10, 10), rect(0, 0, 10, 20), rect(10, 0, 10, 20)]
    lines, r = cut(two, 0, [RING, RING, SHEET, SHEET])
    check(
        [line.sheet for line in lines] == [0, 1]
        and [length(line.points) for line in lines] == [10, 10],
        "the sheet of a part is found from its place",
    )
    lines, r = cut(two, 0, [RING, RING, AREA, AREA])
    check(
        [line.sheet for line in lines] == [0, 1]
        and [length(line.points) for line in lines] == [40, 40]
        and r.sheet_edge == 0,
        "a sheet that only sorts takes no line away",
    )
    lines, r = cut(
        [rect(2, 2, 10, 10), rect(0, 0, 40, 40), rect(12, 2, 10, 10)], 0, [RING, SHEET, SHEET]
    )
    check(
        len(lines) == 1 and r.length_after == 30,
        "the edge of a hole in the sheet needs no cut either",
    )


def gaps(count):
    """Parts moved by less than a third of the tolerance: the same lines as without the gaps."""
    rnd, worst, texts = random.Random(4), 0.0, []

    for k in range(count):
        n, m, f = rnd.randint(2, 6), rnd.randint(2, 6), (1.0, 0.001, 30.0)[k % 3]
        xs, ys = ([0.0], [0.0])

        for _ in range(n):
            xs.append(xs[-1] + f * rnd.uniform(20, 90))

        for _ in range(m):
            ys.append(ys[-1] + f * rnd.uniform(20, 90))

        tol = 0.02 * f
        cells = [
            rect(xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j])
            for i in range(n)
            for j in range(m)
        ]
        cells = moved(cells, 1, rnd.uniform(-500, 500) * f, 0, rnd.uniform(0, 6))
        shaken = [
            [(x + dx, y + dy) for x, y in c]
            for c in cells
            for dx, dy in [(rnd.uniform(-1, 1) * 0.15 * tol, rnd.uniform(-1, 1) * 0.15 * tol)]
        ]
        rnd.shuffle(shaken)
        lines, r = cut(shaken, tol)
        want = (m + 1) * xs[-1] + (n + 1) * ys[-1]
        worst = max(worst, abs(r.length_after - want) / f)
        texts.append(problem(shaken, lines, r))

        if len(lines) != n + m - 2:
            texts.append(f"{len(lines)} lines instead of {n + m - 2}")

    check(
        not any(texts) and worst < 0.2,
        f"{count} grids with small gaps, length within {worst:.3g} of the one without "
        + next((t for t in texts if t), ""),
    )


def random_jobs(count):
    """Cut a sheet into random pieces, and drop overlapping random shapes on a coarse raster."""
    rnd, texts = random.Random(9), []

    for k in range(count):
        if k % 2:
            pieces, f = [rect(0, 0, 1000, 600)], (1.0, 0.001)[k % 4 > 1]

            for _ in range(rnd.randint(1, 40)):  # straight cuts from edge to edge of one piece
                p = pieces.pop(rnd.randrange(len(pieces)))
                i, j = sorted(rnd.sample(range(len(p)), 2))
                u, v = (
                    [a + t * (b - a) for a, b in zip(p[q], p[(q + 1) % len(p)])]
                    for q in (i, j)
                    for t in [rnd.choice((0.5, 0.25, rnd.random()))]
                )
                pieces += [
                    [tuple(u), *p[i + 1 : j + 1], tuple(v)],
                    [*p[: i + 1], tuple(u), tuple(v), *p[j + 1 :]],
                ]

            rings = moved(pieces, f, rnd.uniform(-1e4, 1e4) * f, 0, rnd.uniform(0, 6))
            want = f * (sum(length(closed(r)) for r in pieces) + 3200) / 2
            lines, r = cut(rings, 1e-6 * f)
            texts.append(problem(rings, lines, r))

            if abs(r.length_after - want) > 1e-3 * f * len(pieces):
                texts.append(f"job {k}: {r.length_after} instead of {want}")
        else:  # overlaps, repeats, points on lines, all on whole numbers
            rings, kinds = [], []

            for _ in range(rnd.randint(1, 30)):
                x, y, n = rnd.randint(0, 12), rnd.randint(0, 12), rnd.randint(2, 7)
                rings.append(
                    [(float(x + rnd.randint(0, 4)), float(y + rnd.randint(0, 4))) for _ in range(n)]
                )
                kinds.append(rnd.choice((RING, RING, OPEN)))

            lines, r = cut(rings, 1e-6, kinds)
            texts.append(problem(rings, lines, r, kinds))

        if texts[-1]:
            texts[-1] = f"job {k}: " + texts[-1]

    check(not any(texts), f"{count} random jobs " + next((t for t in texts if t), ""))


def short_way(count):
    """Travel against the least possible one on small jobs, and the rules on larger ones."""
    rnd = random.Random(3)
    loose, joined, texts = [], [], []

    for k in range(count):
        rings, kinds = [], []

        for i in range(rnd.randint(2, 7)):  # far enough from each other
            x, y = 100 * rnd.randint(0, 3) + 25 * i / 7, 100 * i
            shape = moved([rect(0, 0, 50, 30)], 1, x, y)[0]
            rings.append(shape if rnd.random() < 0.6 else [shape[0], shape[2], shape[1]])
            kinds.append(RING if len(rings[-1]) == 4 else OPEN)

            if kinds[-1] == RING and rnd.random() < 0.4 and len(rings) < 8:
                rings.append(moved([rect(0, 0, 8, 8)], 1, x + 10, y + 10)[0])
                kinds.append(RING)

        texts.append(bad_order(rings, kinds))
        lines, r = cut(rings, 0, kinds)
        loose.append(r.travel / shortest(lines))

    while len(joined) < count:
        w = [rnd.randint(20, 90) for _ in range(4)]
        cells = [
            rect(sum(w[:i]), 40 * j + (17 if i % 2 else 0), w[i], 40)
            for i in range(rnd.randint(2, 4))
            for j in range(rnd.randint(1, 3))
        ]
        lines, r = cut(cells)

        if len(lines) > 6 or lines[0].closed or len(set(line.source for line in lines)) > 1:
            continue

        if (
            least_lines(lines) != len(lines)
            or MultiLineString([line.points for line in lines]).buffer(1e-6).geom_type != "Polygon"
        ):
            continue

        texts.append(bad_order(cells))
        joined.append(r.travel / shortest_connected(lines))

    for name, off in (("loose lines", loose), ("connected drawings", joined)):
        check(
            min(off) > 1 - 1e-9 and max(off) < 1.02 and sum(off) / count < 1.002,
            f"{count} small jobs, {name}: travel {100 * (sum(off) / count - 1):.3f} % above the least possible, {100 * (max(off) - 1):.2f} % at most",
        )

    for k in range(count):  # frames, parts in their holes, bricks, two sheets
        rings, sheets, x = [], [], 0.0

        for i in range(rnd.randint(3, 30)):
            y = 70 * rnd.randint(0, 5) + 1000 * (i % 2)
            x = 90 * (i // 2)
            add = [rect(x, y, 90, 70)]

            if i % 3 == 0:
                add += [
                    rect(x + 10, y + 10, 70, 50)[::-1],
                    rect(x + 15, y + 15, 20, 20),
                    rect(x + 35, y + 15, 20, 20),
                    rect(x + 20, y + 20, 5, 5),
                ]

            rings += add
            sheets += [i % 2] * len(add)

        texts.append(bad_order(rings, sheets=sheets))

    check(
        not any(texts),
        f"{3 * count} jobs keep the rules of the order " + next((t for t in texts if t), ""),
    )


def odd_input():
    nothing = [[], [[]], [[(1, 1)]], [[(1, 1)] * 5]]
    check(
        all(cut(r)[0] == [] and cut(r)[1].length_after == 0 for r in nothing),
        "nothing, and points, give no line",
    )
    a = [(0, 0), (0, 0), (10, 0), (10, 0), (10, 10), (0, 10), (0, 10), (0, 0)]
    lines, r = cut([a, rect(10, 0, 10, 10)])
    check(
        len(lines) == 1 and r.length_after == 70,
        "repeated points and a closing point do not matter",
    )
    lines, r = cut([rect(0, 0, 10, 10)] * 3000)
    check(len(lines) == 1 and r.length_after == 40, "3000 parts exactly on each other")
    lines, r = cut([rect(0, 0, 10, 10)], 50)
    check(len(lines) == 1 and lines[0].source == 0, "a tolerance larger than the part")
    lines, r = cut([rect(10 * i, 0, 10, 10) for i in range(20)], 50)
    check(r.length_after < r.length_before, "the same with touching parts")
    r = Report()

    def call(sizes, xy, kinds=None):
        return lib.on_cut_lines(
            1,
            ints(sizes),
            dbls(xy),
            kinds,
            None,
            C.c_double(0),
            0,
            0,
            None,
            None,
            None,
            0,
            None,
            0,
            None,
            C.byref(r),
        )

    check(
        all(
            call(*c) == -2000000000
            for c in (
                ([-1], [0]),
                ([3], [0, 0, math.nan, 1, 2, 2]),
                ([3], [0, 0, math.inf, 1, 2, 2]),
                ([3], [0, 0, 1, 1, 2, 0], ints([4])),
            )
        ),
        "unusable input is refused",
    )
    rnd = random.Random(1)
    rings = [
        [
            (rnd.gauss(0, 10 ** rnd.randint(-6, 6)), rnd.gauss(0, 10 ** rnd.randint(-6, 6)))
            for _ in range(rnd.randint(0, 9))
        ]
        for _ in range(400)
    ]

    for tol in (0.0, 1e-9, 1.0, 1e4):
        for order in (0, 1):
            lines, r = cut(rings, tol, order=order)

    check(True, "wild numbers and tolerances do not stop it")
    grid = [rect(12.0 * i, 8.0 * j, 12, 8) for j in range(20) for i in range(20)]
    check(cut(grid)[0] == cut(grid)[0], "same input, same output")


def nests():
    engines = [("OpenNest2", nest_nfp)] + (
        [("OpenNestCollision", nest_physics)] if len(ARGS) > 1 else []
    )

    for engine, solve in engines:
        for name in ("rectangles", "triangles", "trapezoids", "mixed", "curved"):
            for f, unit in ((1.0, "mm"), (0.001, "m")):
                nest = solve(job_parts(name, f), 1200 * f, 800 * f)
                rings, sheets = spread(nest, 1200 * f)
                lines, r = cut(rings, 0, sheets=sheets)
                text = problem(rings, lines, r) or bad_order(rings, sheets=sheets)
                # joined corners move by less than the tolerance, so without a shared line the
                # length may grow by that much
                check(
                    not text and r.length_after < r.length_before + r.tolerance,
                    f"{engine}, {name}, {unit}: {r.length_before / f:.0f} -> {r.length_after / f:.0f} "
                    f"({100 * (1 - r.length_after / r.length_before):.1f} % saved), {r.starts_before} -> {len(lines)} starts {text}",
                )


def processor_time(rings, runs=3):
    """Least of some runs, for one call: other programs on the computer slow it down, but never make it faster."""
    least = math.inf

    for _ in range(runs):
        start = time.process_time()
        lines, r = cut(rings)  # two calls: one for the sizes
        least = min(least, (time.process_time() - start) / 2)

    return least, lines, r


def speed():
    """Four times the edges may take about four times as long; a quadratic step takes sixteen times. Both are measured in the same
    run, so neither the computer nor what else runs on it decides."""
    circle = [(math.cos(k * math.pi / 18), math.sin(k * math.pi / 18)) for k in range(36)]
    jobs = {
        "rectangles, all touching": lambda k: [
            rect(12.0 * i, 8.0 * j, 12, 8) for i in range(30 * k) for j in range(30 * k)
        ],
        "rows with one long edge": lambda k: (
            [rect(0, 20.0 * j, 1250 * k * k, 10) for j in range(20)]
            + [rect(5.0 * i, 20.0 * j + 10, 5, 10) for i in range(250 * k * k) for j in range(20)]
        ),
        "plate with 3000 holes": lambda k: (
            [rect(0, 0, 200 * k, 200 * k)]
            + [
                [(4 + 6 * (i % (30 * k)) + x, 4 + 6 * (i // (30 * k)) + y) for x, y in circle]
                for i in range(750 * k * k)
            ]
        ),
        "a fan of 5000 triangles": lambda k: [
            [
                (0, 0),
                *[
                    (
                        100 * math.cos(a * math.pi / (625 * k * k)),
                        100 * math.sin(a * math.pi / (625 * k * k)),
                    )
                    for a in (i, i + 1)
                ],
            ]
            for i in range(1250 * k * k)
        ],
    }

    for name, make in jobs.items():
        quarter = processor_time(make(1))[0]
        rings = make(2)
        seconds, lines, r = processor_time(rings)
        print(
            f"      {name}: {sum(map(len, rings))} edges in {seconds:.3f} s, {r.starts_before} -> {len(lines)} starts, {r.length_before:.0f} -> {r.length_after:.0f}"
        )
        check(
            seconds < GROWTH * quarter and seconds < 4,
            f"{name}: four times the edges take {seconds / quarter:.1f} times as long, {seconds:.2f} s",
        )


def main():
    exact_grids()
    contacts()
    gaps(20 if QUICK else 120)
    random_jobs(60 if QUICK else 600)
    short_way(15 if QUICK else 100)
    odd_input()
    nests()
    speed()
    print("passed" if not bad else f"{bad} failed")

    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
