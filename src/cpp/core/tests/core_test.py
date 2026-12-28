"""Tests of the C++ core (part of the nfp_nest library).

    python core_test.py path/to/nfp_nest.so [--update]

Box packing and inscribed circle are checked by rules, everything else against core_expected.json. The stored
values come from the version that matched the former C# code. --update rewrites them: only after a change
that is meant to change results.
"""

import ctypes as C
import json
import math
import pathlib
import random
import sys
import threading
import time

lib = C.CDLL(sys.argv[1])
EXPECTED = pathlib.Path(__file__).with_name("core_expected.json")

for name in (
    "on_ring_area",
    "on_offset_grid_step",
    "on_round_sagitta",
    "on_ring_distance",
    "on_sagitta_budget",
    "on_worst_sagitta",
    "on_max_escape",
    "on_nest_fitness",
    "on_nest_batch_shift",
):
    getattr(lib, name).restype = C.c_double

lib.on_nest_create.restype = C.c_void_p
lib.on_nest_error.restype = C.c_char_p
D, P = C.c_double, C.c_void_p
CURVE_POINT = C.CFUNCTYPE(C.c_int, P, D, C.POINTER(D), C.POINTER(D))
bad = 0


def check(ok, name):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", name)


def dbl(v):
    return (C.c_double * max(1, len(v)))(*v)


def pack(bin_, boxes, tilt=0, max_bins=1000):
    n = len(boxes)
    where, out = (C.c_int * n)(), dbl([0.0] * 6 * n)
    used = lib.on_pack_boxes(
        dbl(bin_), n, dbl([v for b in boxes for v in b]), tilt, 5, max_bins, where, out
    )

    return used, list(where), [tuple(out[6 * i : 6 * i + 6]) for i in range(n)]


def layout_error(bin_, boxes, where, out, tilt):
    """Independent check: sizes kept, upright, inside the bin, no overlap."""
    eps = 1e-6 * max(bin_)

    for i, (x, y, z, w, h, d) in enumerate(out):
        if where[i] < 0:
            continue

        if any(abs(a - b) > 1e-9 for a, b in zip(sorted((w, h, d)), sorted(boxes[i]))):
            return f"box {i} changed size"

        if not tilt and abs(h - boxes[i][1]) > 1e-9:
            return f"box {i} was tilted"

        if (
            min(x, y, z) < -eps
            or x + w > bin_[0] + eps
            or y + h > bin_[1] + eps
            or z + d > bin_[2] + eps
        ):
            return f"box {i} is outside"

        for j in range(i):
            if where[j] == where[i]:
                X, Y, Z, W, H, D = out[j]

                if (
                    min(x + w, X + W) - max(x, X) > eps
                    and min(y + h, Y + H) - max(y, Y) > eps
                    and min(z + d, Z + D) - max(z, Z) > eps
                ):
                    return f"boxes {j} and {i} overlap"

    return ""


def circle(rings, scale=10.0):
    out = dbl([0.0] * 3)
    pts = [r + [r[0]] for r in rings]
    rc = lib.on_inscribed_circle(
        len(pts),
        (C.c_int * len(pts))(*[len(r) for r in pts]),
        dbl([c for r in pts for x, y in r for c in (x, y, 0.0)]),
        C.c_double(scale),
        out,
    )

    return (rc, *out)


# ---- stored values ----


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def flat(points):
    return dbl([c for p in points for c in p])


def blob(rnd, size, n):
    """A closed-form star-shaped outline, counter-clockwise."""
    out = []

    for i in range(n):
        a, r = 2 * math.pi * (i + 0.6 * rnd.random()) / n, size * (0.5 + 0.5 * rnd.random())
        out.append((r * math.cos(a), r * math.sin(a)))

    return out


def rings_and_curves():
    rnd, got = random.Random(5), {}

    for k in range(6):
        ring = blob(rnd, [3, 40, 1000][k % 3], 5 + 9 * k)
        n, xy, size = len(ring), flat(ring), [3, 40, 1000][k % 3]
        got[f"ring {k} area"] = lib.on_ring_area(n, xy)
        order = ints([0] * (n + 1))
        got[f"ring {k} hull"] = order[
            : lib.on_convex_hull(n, flat([(x, y, 0) for x, y in ring]), n + 1, order)
        ]
        keep = ints([0] * n)
        got[f"ring {k} rdp"] = keep[: lib.on_rdp_ring(n, xy, D(size * 0.1), None, n, keep)]
        edge = D()
        got[f"ring {k} distance"] = [
            lib.on_ring_distance(n, xy, D(size), D(0.3 * size), C.byref(edge)),
            edge.value,
        ]
        got[f"ring {k} grid step"] = lib.on_offset_grid_step(n, xy, D(size * 0.05))
        out = dbl([0.0] * 20000)

        for shrink in (0, 1):
            for sagitta in (0.0, 0.002 * size):
                m = lib.on_offset_ring(n, xy, D(size * 0.05), shrink, D(sagitta), 10000, out)
                got[f"ring {k} offset {shrink} {sagitta > 0}"] = summary(out, m)

        amount = D()
        m = lib.on_simplify_outline(n, xy, D(size * 0.02), 10000, out, C.byref(amount))
        got[f"ring {k} simplified"] = summary(out, m) + [amount.value]
        counts, pieces = ints([0] * 400), dbl([0.0] * 3200)
        m = lib.on_frame_keepouts(n, xy, 400, counts, pieces)
        got[f"ring {k} frame"] = counts[:m] + [
            v for i in range(m) for v in pieces[8 * i : 8 * i + 2 * counts[i]]
        ]

    got["round sagitta"] = [
        lib.on_round_sagitta(D(d), D(u)) for d in (0.5, 5, 80) for u in (1, 0.001)
    ]
    got["divisions for turn"] = [
        lib.on_divisions_for_turn(D(a), D(0.1), 60) for a in (0, 0.05, 1, 20)
    ]
    got["sagitta budget"] = [
        lib.on_sagitta_budget(D(s), D(300), D(0.002), D(0.001), D(0.01)) for s in (1, 40, 300)
    ]

    # an ellipse with a flat side, so that divisions, deviation and escape all matter
    div_type = C.CFUNCTYPE(C.c_int, P, C.c_int, C.POINTER(D))

    def point(_, t, x, y):
        x[0], y[0] = 50 * math.cos(t), max(-15, 30 * math.sin(t))
        return 0

    def divide(_, n, ts):
        for i in range(n):
            ts[i] = 2 * math.pi * i / n

        return n

    at, div = CURVE_POINT(point), div_type(divide)
    n = lib.on_divisions_for_sagitta(at, div, None, 4, 200, D(0.3), D(2 * math.pi), 8)
    ts = [2 * math.pi * i / 12 for i in range(12)]
    ring = [(50 * math.cos(t), max(-15, 30 * math.sin(t))) for t in ts]
    probes = C.c_int()
    got["curve"] = [n, lib.on_worst_sagitta(at, None, 12, dbl(ts), D(2 * math.pi), 8)] + [
        v
        for side in (0, 1)
        for v in (
            lib.on_max_escape(
                12, flat(ring), at, None, 12, dbl(ts), side, 4, 5000, C.byref(probes)
            ),
            probes.value,
        )
    ]

    return got


def plain_escape(ring, curve, seeds, outside, per_chord, budget):
    """on_max_escape written with on_ring_distance and a plain crossing test, which look at every segment."""
    n, xy, edge, count = len(ring), dbl([c for p in ring for c in p]), D(), 0
    span = max(max(p[k] for p in ring) - min(p[k] for p in ring) for k in (0, 1))
    ax, ay = [p[0] for p in ring], [p[1] for p in ring]

    def probe(t):
        nonlocal count
        count += 1
        x, y = curve(t)
        d = lib.on_ring_distance(n, xy, D(x), D(y), C.byref(edge))
        inside = (
            sum(
                (ay[i] > y) != (ay[i - 1] > y)
                and x < (ax[i - 1] - ax[i]) * (y - ay[i]) / (ay[i - 1] - ay[i]) + ax[i]
                for i in range(n)
            )
            % 2
            == 1
        )

        return x, y, 0.0 if inside == bool(outside) else d, max(edge.value, span * 1e-7)

    def scan(a, b, pa, pb, depth):
        worst, m = max(pa[2], pb[2]), 0.5 * (a + b)

        if depth >= 28 or count >= limit or not a < m < b:
            return worst

        pm = probe(m)
        need = min(pm[3], pa[3], pb[3]) / per_chord
        dx, dy = pb[0] - pa[0], pb[1] - pa[1]
        l2 = dx * dx + dy * dy
        t = (
            min(1.0, max(0.0, ((pm[0] - pa[0]) * dx + (pm[1] - pa[1]) * dy) / l2))
            if l2 > 0
            else 0.0
        )
        qx, qy = pa[0] + dx * t - pm[0], pa[1] + dy * t - pm[1]
        worst = max(worst, pm[2])

        if math.sqrt(l2) <= need and math.sqrt(qx * qx + qy * qy) <= 0.25 * need:
            return worst

        return max(worst, scan(a, m, pa, pm, depth + 1), scan(m, b, pm, pb, depth + 1))

    worst, before = 0.0, probe(seeds[0])

    for a, b in zip(seeds, seeds[1:]):
        after = probe(b)
        limit = count + max(64, budget // (len(seeds) - 1))
        worst, before = max(worst, scan(a, b, before, after, 0)), after

    return worst, count


def escape_matches_plain():
    rnd = random.Random(12)

    for case in range(24):
        n, far = rnd.choice((3, 7, 8, 9, 40, 131)), rnd.choice((0, 1e6))
        radii = [rnd.uniform(20, 60) for _ in range(n)]
        ring = [
            (far + r * math.cos(2 * math.pi * i / n), r * math.sin(2 * math.pi * i / n))
            for i, r in enumerate(radii)
        ]

        if case % 4 == 0:  # points in rows: ties and level edges
            ring = [(round(x / 5) * 5.0, round(y / 5) * 5.0) for x, y in ring]

        def curve(t):
            return (far + 45 * math.cos(t), 35 * math.sin(t))

        seeds = [2 * math.pi * i / 6 for i in range(7)]
        probes = C.c_int()
        point = CURVE_POINT(
            lambda _, t, x, y: (x.__setitem__(0, curve(t)[0]), y.__setitem__(0, curve(t)[1]), 0)[2]
        )
        got = lib.on_max_escape(
            n,
            dbl([c for p in ring for c in p]),
            point,
            None,
            7,
            dbl(seeds),
            case % 2,
            4,
            1200,
            C.byref(probes),
        )

        if (got, probes.value) != plain_escape(ring, curve, seeds, case % 2, 4, 1200):
            return False

    return True


def summary(out, n):
    """Vertex count, area and box: which vertex comes first is not defined."""

    if n <= 0:
        return [n]

    xs, ys = out[0 : 2 * n : 2], out[1 : 2 * n : 2]

    return [n, lib.on_ring_area(n, out), min(xs), min(ys), max(xs), max(ys)]


def clearance():
    """The outline that keeps a distance: never too close, at most 2 % too far, few points, notches stay open."""

    def arc(n, r):
        return [
            (r * math.cos(2 * math.pi * k / n), r * math.sin(2 * math.pi * k / n)) for k in range(n)
        ]

    comb = [
        (0, 0),
        (100, 0),
        (100, 60),
        (81, 60),
        (81, 20),
        (60, 20),
        (60, 60),
        (40, 60),
        (40, 20),
        (19, 20),
        (19, 60),
        (0, 60),
    ]
    shapes = {  # outline, most points when it grows, when it shrinks
        "rectangle": ([(0, 0), (190, 0), (190, 80), (0, 80)], 16, 4),
        "triangle": ([(0, 0), (100, 0), (30, 70)], 18, 3),
        "comb": (comb, 48, 0),
        "circle, 100 chords": (arc(100, 90), 100, 100),
        "circle, 400 chords": (arc(400, 90), 200, 200),
        "blob": (blob(random.Random(2), 200, 40), 260, 0),
    }
    out, edge = dbl([0.0] * 20000), D()

    for name, (ring, most, most_hole) in shapes.items():
        wrong = ""

        for unit in (1.0, 0.001, 1 / 25.4):
            for d in (1, 2, 5, 9):
                counts = set()

                for shrink in (0, 1) if most_hole else (0,):
                    for turned in (0, 1):
                        pts = [(unit * x + unit * 40, unit * y) for x, y in ring][
                            :: -1 if turned else 1
                        ]
                        n = lib.on_clearance_ring(
                            len(pts), flat(pts), D(unit * d), shrink, D(0), 10000, out
                        )
                        got = [(out[2 * i], out[2 * i + 1]) for i in range(n)]

                        if not 3 <= n <= (most_hole if shrink else most):
                            wrong += f" {n} points at {d}"
                            continue

                        def area(p):
                            return (
                                sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(p, p[1:] + p[:1])) / 2
                            )

                        if (area(got) > 0) != (area(pts) > 0) or (
                            abs(area(got)) < abs(area(pts))
                        ) != bool(shrink):
                            wrong += " winding or size"

                        far = [
                            lib.on_ring_distance(
                                len(pts),
                                flat(pts),
                                D(a[0] + t * (b[0] - a[0])),
                                D(a[1] + t * (b[1] - a[1])),
                                C.byref(edge),
                            )
                            / (unit * d)
                            for a, b in zip(got, got[1:] + got[:1])
                            for t in (0, 0.25, 0.5, 0.75)
                        ]

                        if min(far) < 1 - 2e-6 or max(far) > 1.0201:
                            wrong += f" {min(far):.6f} to {max(far):.4f} of {d}"

                        counts.add((shrink, n))

                if len(counts) > 1 + bool(most_hole):
                    wrong += " point count depends on the winding"

        check(not wrong, f"clearance outline of a {name}: exact to 2 %, few points" + wrong)

    square = flat([(0, 0), (10, 0), (10, 10), (0, 10)])
    check(
        lib.on_clearance_ring(4, square, D(6), 1, D(0), 100, out) == 0,
        "a hole smaller than the clearance is gone",
    )


def sheet_rings():
    """Rings of a sheet for a margin above and below half the spacing."""
    ell = [(0, 0), (80, 0), (80, 30), (30, 30), (30, 80), (0, 80)]
    square, neck = (
        [(0, 0), (50, 0), (50, 50), (0, 50)],
        [
            (0, 0),
            (40, 0),
            (40, 18),
            (90, 18),
            (90, 0),
            (130, 0),
            (130, 40),
            (90, 40),
            (90, 22),
            (40, 22),
            (40, 40),
            (0, 40),
        ],
    )
    one, two, edge = dbl([0.0] * 2000), dbl([0.0] * 2000), D()

    def ring(pts, d, hole):
        return [
            (one[2 * i], one[2 * i + 1])
            for i in range(lib.on_sheet_ring(len(pts), flat(pts), D(d), hole, 1000, one))
        ]

    same = all(
        lib.on_sheet_ring(len(p), flat(p), D(d), hole, 1000, one)
        == lib.on_offset_ring(len(p), flat(p), D(d), 1 - hole, D(0), 1000, two)
        and list(one) == list(two)
        for p in (ell, square, neck)
        for d in (1, 7.3)
        for hole in (0, 1)
    )
    check(
        same and ring(ell, 0, 0) == ell,
        "sheet ring: from half the spacing on it is the plain offset",
    )
    wrong = ""

    for name, pts, hole in (("ell", ell, 0), ("square", square, 1), ("neck", neck, 1)):
        for drawn in (pts, pts[::-1]):
            for d in (2.5, 10):
                got = flat(ring(drawn, -d, hole))
                along = [
                    (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]))
                    for a, b in zip(drawn, drawn[1:] + drawn[:1])
                    for t in (0, 0.1, 0.5, 0.9)
                ]
                far = (
                    max(
                        lib.on_ring_distance(len(got) // 2, got, D(x), D(y), C.byref(edge))
                        for x, y in along
                    )
                    if hole
                    else lib.on_ring_distance(len(got) // 2, got, D(30), D(30), C.byref(edge))
                )

                if far > d * (1 + 1e-4):
                    wrong += f" {name}: a corner {far / d:.3f} of the distance away"

    check(not wrong, "sheet ring: below half the spacing no corner is left open" + wrong)
    x = [p[0] for p in ring(square, -10, 1)]
    check(
        any(abs(p[0] - 10) < 1e-4 and 20 < p[1] < 40 for p in ring(square, -10, 1)) and min(x) > 7,
        "sheet ring: the straight edges move by the whole distance",
    )


class SheetSource(C.Structure):
    _fields_ = [(n, C.c_int) for n in ("offcuts", "sheets", "count", "as_drawn")] + [
        ("gap_x", D),
        ("gap_y", D),
        ("row_count_count", C.c_int),
        ("likely", C.c_int),
    ]


def sheet_supply():
    """The number of sheets was left empty: enough of them, and none on another one."""

    def supply(sheets, parts, copies, strict=0):
        about = C.c_int()
        n = lib.on_sheet_supply(
            len(sheets),
            dbl([v for s in sheets for v in s]),
            dbl([1.0] * len(sheets)),
            len(parts),
            dbl([v for p in parts for v in p]),
            ints(copies),
            strict,
            100,
            C.byref(about),
        )

        return n, about.value

    check(
        supply([(100, 100)], [(40, 40)], [20])[0] == 100,
        "sheet supply: 100 while the parts need clearly less",
    )
    check(
        supply([(100, 100)], [(60, 60)], [300])[0] >= 300,
        "sheet supply: a sheet for every part that needs one",
    )
    check(
        supply([(100, 100), (50, 50)], [(60, 60)], [300])[0] >= 600,
        "sheet supply: rounds of sheets of which only one is large enough",
    )

    def places(kept, sources):
        rings, info, rows = [box for box in kept], [], []

        for offcuts, sheets, count, drawn, gap, row in sources:
            rings += offcuts + sheets
            rows += row
            info.append(
                SheetSource(
                    len(offcuts), len(sheets), count, drawn, gap, gap, len(row), min(count, 4)
                )
            )

        xy = [c for x, y, w, h in rings for c in (x, y, x + w, y, x + w, y + h, x, y + h)]
        need = sum(s.offcuts + max(s.sheets, s.count) for s in info)
        out = dbl([0.0] * 2 * need)

        def call(room):
            return lib.on_sheet_places(
                len(kept),
                len(info),
                (SheetSource * len(info))(*info),
                ints(rows),
                ints([4] * len(rings)),
                dbl(xy),
                room,
                out,
            )

        assert call(need - 1) == -need and call(need) == need
        boxes, at = list(kept), 0

        for offcuts, sheets, count, *_ in sources:
            for i in range(len(offcuts) + max(len(sheets), count)):
                x, y, w, h = (
                    offcuts[i] if i < len(offcuts) else sheets[(i - len(offcuts)) % len(sheets)]
                )
                boxes.append((x + out[2 * at], y + out[2 * at + 1], w, h))
                at += 1

        return boxes

    def apart(boxes):
        return all(
            a[0] + a[2] <= b[0] + 1e-6
            or b[0] + b[2] <= a[0] + 1e-6
            or a[1] + a[3] <= b[1] + 1e-6
            or b[1] + b[3] <= a[1] + 1e-6
            for i, a in enumerate(boxes)
            for b in boxes[:i]
        )

    one = places([], [([], [(10, 20, 100, 50)], 4, 0, 5, [])])
    check(
        [b[:2] for b in one] == [(10, 20), (115, 20), (220, 20), (325, 20)],
        "sheet places: one sheet is repeated to the right",
    )
    drawn = places([], [([], [(500, 0, 100, 100), (0, 40, 80, 80)], 4, 1, 5, [])])
    check(
        [b[0] for b in drawn] == [500, 0, 605, 710],
        "sheet places: sheets stay as drawn, copies right of all of them",
    )

    def needed(sheets, open_, parts, copies):
        out, moves = ints([0] * 999), dbl([0.0] * 1998)
        xy = [c for x, y, w, h in sheets for c in (x, y, x + w, y, x + w, y + h, x, y + h)]
        n = lib.on_sheets_as_needed(
            len(sheets),
            ints([1] * len(sheets)),
            ints([4] * len(sheets)),
            dbl(xy),
            ints(open_),
            None,
            C.c_double(1),
            len(parts),
            dbl([v for p in parts for v in p]),
            ints(copies),
            0,
            999,
            out,
            moves,
        )

        return [
            (out[i], sheets[out[i]][0] + moves[2 * i], sheets[out[i]][1] + moves[2 * i + 1])
            for i in range(n)
        ]

    stock = [(0, 0, 100, 50), (0, 0, 100, 50), (300, 0, 50, 80)]
    got = needed(stock, [0, 1, 1], [(20, 20)], [30])
    check(
        len(got) == 3 + 2 * 29
        and got[0] == (0, 0, 0)
        and apart([(x, y, *stock[s][2:]) for s, x, y in got])
        and [g[0] for g in got[1:7]] == [1, 2] * 3,
        "sheets as needed: the given ones, then copies in turn, none on another one",
    )
    check(
        needed(stock[:1], [0], [(20, 20)], [30]) == [(0, 0, 0)]
        and len(needed(stock[:1], [1], [(20, 20)], [200])) == 100
        and len(needed(stock[:1], [1], [(60, 30)], [900])) == 900,
        "sheets as needed: a number is a limit, no number is enough for all parts",
    )

    two = places([], [([], [(0, 0, 100, 100)], 6, 0, 5, []), ([], [(150, 0, 50, 50)], 6, 0, 5, [])])
    check(
        [b[0] for b in two[:4]] == [0, 205, 310, 415]
        and [b[0] for b in two[7:10]] == [520, 575, 630],
        "sheet places: the likely copies of a source stand together",
    )
    rnd, wrong = random.Random(8), 0

    for _ in range(300):

        def box():
            return (
                rnd.choice((0, 0, 105, rnd.uniform(-900, 900))),
                rnd.choice((0, -200, rnd.uniform(-400, 400))),
                rnd.uniform(20, 200),
                rnd.uniform(20, 200),
            )

        def clear(n):
            return next(b for b in ([box() for _ in range(n)] for _ in iter(int, 1)) if apart(b))

        sources = []

        for _ in range(rnd.randint(1, 3)):
            sheets = clear(rnd.randint(1, 3))

            if len(sheets) == 1:
                sources.append(
                    (
                        [],
                        sheets,
                        rnd.randint(1, 12),
                        0,
                        rnd.choice((0, 5)),
                        rnd.choice(([], [1], [2, 3])),
                    )
                )
            else:
                sources.append(
                    (
                        sheets[:1],
                        sheets[1:],
                        rnd.randint(1, 12),
                        1,
                        rnd.choice((0, 5)),
                        rnd.choice(([], [2])),
                    )
                )

        wrong += not apart(places(clear(rnd.randint(0, 2)), sources))

    check(
        wrong == 0, f"sheet places: 300 random sets of sheets, none on another one ({wrong} wrong)"
    )


def small_rounds():
    """A round ring that is smaller than the distance has no inner offset: nothing may be left, at any number of points."""
    left, out = [], dbl([0.0] * 4000)

    for n in (8, 64, 100, 400):
        ring = flat(
            [
                (9 * math.cos(2 * math.pi * k / n), 9 * math.sin(2 * math.pi * k / n))
                for k in range(n)
            ]
        )
        left += [
            (n, d)
            for d in (9.05, 9.2, 10, 15, 30)
            for sagitta in (0.0, 0.01)
            if lib.on_offset_ring(n, ring, D(d), 1, D(sagitta), 2000, out) > 0
        ]

    check(not left, f"a round ring smaller than the distance vanishes {left[:3]}")
    out, left = dbl([0.0] * 64), []

    for line in ([0, 0, 10, 0, 20, 0], [0, 0, 7, 3, 14, 6, 21, 9], [0, 0, 5, 5, 0, 0]):
        for distance in (-30, -2, -0.5):
            if (
                n := lib.nfp_offset_polygon(
                    len(line) // 2, dbl(line), C.c_double(distance), C.c_double(2), 32, out
                )
            ) > 0:
                left.append((line, distance, n))

    check(not left, f"a line vanishes when it is offset inwards {left[:3]}")
    left = []

    for outline in (
        [0, 0, 30, 20, 30, 0, 0, 20],
        [0, 0, 9, 4, 27, 12, 45, 20, 27, 12, 9, 4],
    ):  # equal halves, there and back
        for distance in (0.5, 2, 30):
            for call in (
                lambda n, xy: lib.nfp_offset_polygon(
                    n, xy, C.c_double(-distance), C.c_double(2), 32, out
                ),
                lambda n, xy: lib.on_offset_ring(n, xy, D(distance), 1, D(0), 32, out),
            ):
                n = call(len(outline) // 2, dbl(outline))

                if any(not 0 <= v <= 45 for v in out[: 2 * max(0, n)]) or (n > 0) != (
                    len(outline) == 8 and distance < 4
                ):
                    left.append((outline, distance, n))

    check(
        not left,
        f"crossing outlines and lines drawn there and back never grow when they are offset inwards {left[:3]}",
    )


def layouts():
    rnd, got = random.Random(6), {}
    dx, dy = dbl([0.0] * 9), dbl([0.0] * 9)
    lib.on_sheet_grid(2, dbl([10, 25]), dbl([8, 5]), D(2), 2, ints([3, 2]), 9, dx, dy)
    got["sheet grid"] = list(dx) + list(dy)
    got["sheet copies"] = [
        lib.on_sheet_copies(D(a), D(b)) for a, b in ((10, 100), (1000, 100), (1e6, 100), (5, 0))
    ]
    boxes = [
        c
        for _ in range(6)
        for x, y in [(rnd.uniform(-50, 50), rnd.uniform(-50, 50))]
        for c in (x, y, x + 9, y + 4)
    ]
    moves = dbl([0.0] * 12)

    for name, sheets in (("with", dbl([0, 0, 0, 100, 60, 0])), ("without", None)):
        lib.on_overflow_row(sheets, 6, dbl(boxes), moves)
        got[f"overflow row {name} sheets"] = list(moves)

    cuts = []

    for p0, p1, q0, q1 in (
        (0, 10, 5, 15),
        (0, 10, 2, 4),
        (2, 4, 0, 10),
        (0, 1, 2, 3),
        (0, 10, 0, 10),
    ):
        p, q = C.c_int(), C.c_int()
        cuts += [
            lib.on_slit_cuts(D(p0), D(p1), D(q0), D(q1), C.byref(p), C.byref(q)),
            p.value,
            q.value,
        ]

    got["slits"] = cuts

    for flat_points in (0, 1):
        points = [
            (rnd.uniform(0, 30), rnd.uniform(0, 12), 0 if flat_points else rnd.uniform(0, 7))
            for _ in range(25)
        ]
        points = [(0.8 * x - 0.6 * y, 0.6 * x + 0.8 * y, z) for x, y, z in points]
        out = dbl([0.0] * 24)
        lib.on_oriented_box(25, flat(points), dbl([0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1]), 1, out)
        corners = [out[3 * i : 3 * i + 3] for i in range(8)]
        got[f"oriented box flat {flat_points}"] = sorted(
            math.dist(corners[0], corners[i]) for i in (1, 2, 4)
        ) + [sum(c[k] for c in corners) / 8 for k in range(3)]

    for counts in ((2, 0, 3), (4,), (0, 5, 0), ()):
        total = sum(counts)
        batch, local = ints([0] * total), ints([0] * total)
        m = lib.on_batch_ranges(len(counts), ints(counts), batch, local)
        got[f"batch ranges {counts}"] = [m] + (batch[:total] + local[:total] if m else [])

    return got


# ---- nesting jobs ----


class Placement(C.Structure):
    _fields_ = [(n, D) for n in ("m00", "m01", "m10", "m11", "tx", "ty", "tz")]


class Settings(C.Structure):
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
            "tidy",
        )
    ] + [(n, D) for n in ("spacing", "curve_tolerance", "rotation_limit")]


class Flat(C.Structure):
    _fields_ = [("part_count", C.c_int), ("sheet_count", C.c_int)] + [
        (n, C.POINTER(D if n.endswith("xy") else C.c_int))
        for n in (
            "part_sizes",
            "part_xy",
            "part_rotations",
            "sheet_sizes",
            "sheet_xy",
            "sheet_hole_counts",
            "sheet_hole_sizes",
            "sheet_hole_xy",
            "part_hole_counts",
            "part_hole_sizes",
            "part_hole_xy",
        )
    ]


class Constructive(C.Structure):
    _fields_ = (
        [
            (n, C.c_int)
            for n in (
                "point_count",
                "ring_count",
                "group_count",
                "angle_count",
                "sheet_limit",
                "reserved",
            )
        ]
        + [("width", D), ("height", D)]
        + [
            (n, C.POINTER(D if n in ("xy", "angles") else C.c_int))
            for n in (
                "xy",
                "ring_starts",
                "ring_sizes",
                "ring_groups",
                "ring_holes",
                "quantities",
                "mirrors",
                "angles",
                "angle_starts",
                "angle_counts",
            )
        ]
    )


def rect(x, y, w, h, z=0.0):
    return [(x, y, z), (x + w, y, z), (x + w, y + h, z), (x, y + h, z), (x, y, z)]


class Job:
    def __init__(self, sheet_sets, groups):
        """groups: (batch, rings, copies, rotations, rank)"""
        self.p, self.groups = P(lib.on_nest_create()), groups

        for s, sheets in enumerate(sheet_sets):
            for rings in sheets:
                assert lib.on_nest_add_sheet(self.p, s, *self.rings(rings)) >= 0

        for batch, rings, copies, rotations, rank in groups:
            assert (
                lib.on_nest_add_group(self.p, batch, *self.rings(rings), copies, rotations, rank)
                >= 0
            )

    @staticmethod
    def rings(rings):
        return len(rings), ints([len(r) for r in rings]), flat([p for r in rings for p in r])

    def __del__(self):
        lib.on_nest_destroy(self.p)

    def solve(self, **changes):
        s = Settings(C.sizeof(Settings), 4, 1, 3, 10, 6, 3, 1, 1, 1, 1, 0, 0, 0, 0.0, 0.3, 360.0)

        for k, v in changes.items():
            setattr(s, k, v)

        return lib.on_nest_solve_nfp(self.p, C.byref(s))

    def result(self):
        n = -lib.on_nest_result(self.p, 0, None, None, None)
        group, sheet, at = ints([0] * n), ints([0] * n), (Placement * max(1, n))()
        lib.on_nest_result(self.p, n, group, sheet, at)

        return (
            group[:n],
            sheet[:n],
            [[getattr(a, f) for f, _ in Placement._fields_] for a in at[:n]],
        )

    def sheets(self):
        out = ints([0] * 40)
        return out[: 2 * lib.on_nest_result_sheets(self.p, 20, out)]

    def error(self):
        return lib.on_nest_error(self.p).decode()

    def layout_error(self, sheets):
        """Placed rectangles stay on their sheet and do not overlap."""
        boxes = []

        for g, s, a in zip(*self.result()):
            if s < 0:
                continue

            ring = [
                (a[0] * x + a[1] * y + a[4], a[2] * x + a[3] * y + a[5])
                for x, y, _ in self.groups[g][1][0]
            ]
            b = [f(p[k] for p in ring) for f in (min, max) for k in (0, 1)]
            (X, Y, _), (U, V, _) = sheets[s][0][0], sheets[s][0][2]

            if min(b[0] - X, b[1] - Y, U - b[2], V - b[3]) < -1e-3:
                return f"group {g} leaves sheet {s}"

            for t, c in boxes:
                if (
                    t == s
                    and min(b[2], c[2]) - max(b[0], c[0]) > 1e-3
                    and min(b[3], c[3]) - max(b[1], c[1]) > 1e-3
                ):
                    return f"overlap on sheet {s}"

            boxes.append((s, b))

        return ""


def stock(x=200.0):
    return [[rect(x + 150 * i, 50, 100, 60), rect(x + 150 * i + 40, 70, 10, 10)] for i in range(2)]


def groups():
    ell = [(5, 5, 1), (35, 5, 1), (35, 15, 1), (15, 15, 1), (15, 40, 1), (5, 40, 1), (5, 5, 1)]
    return [
        (0, [ell], 2, 0, 1),
        (0, [rect(80, -20, 30, 20), rect(85, -15, 8, 6)[::-1]], 1, 2, 0),
        (1, [rect(0, 90, 12, 25)], 3, 0, 2),
    ]


def read(struct, names):
    out = []

    for name, n in names:
        out += getattr(struct, name)[:n]

    return out


def jobs():
    got = {}
    job = Job([stock(), stock(900.0)], groups())

    for b in (0, 1):
        f = Flat()
        assert lib.on_nest_flatten(job.p, b, C.byref(f)) >= 0
        n, m = f.part_count, f.sheet_count
        sheet_holes, part_holes = sum(f.sheet_hole_counts[:m]), sum(f.part_hole_counts[:n])
        got[f"collision input {b}"] = [n, m] + read(
            f,
            (
                ("part_sizes", n),
                ("part_xy", 2 * sum(f.part_sizes[:n])),
                ("part_rotations", n),
                ("sheet_sizes", m),
                ("sheet_xy", 2 * sum(f.sheet_sizes[:m])),
                ("sheet_hole_counts", m),
                ("sheet_hole_sizes", sheet_holes),
                ("sheet_hole_xy", 2 * sum(f.sheet_hole_sizes[:sheet_holes])),
                ("part_hole_counts", n),
                ("part_hole_sizes", part_holes),
                ("part_hole_xy", 2 * sum(f.part_hole_sizes[:part_holes])),
            ),
        )
        tx, ty, a = (
            dbl([210 + 30 * i for i in range(n)]),
            dbl([55 + 2 * i for i in range(n)]),
            dbl([0.0, math.pi / 2, 1][:n]),
        )
        sheet = ints([0, 1, -1][:n])
        lib.on_nest_set_result(job.p, b, tx, ty, a, sheet, 2)

    got["collision unplaced"] = lib.on_nest_assemble(job.p)
    g, s, at = job.result()
    got["collision result"] = g + s + [v for p in at for v in p] + job.sheets()

    job = Job([stock()], [(0, *g[1:]) for g in groups()])
    c = Constructive()

    for mirror, degrees in ((0, []), (1, [0, 90, 180])):
        assert (
            lib.on_nest_constructive(job.p, len(degrees), dbl(degrees), mirror, 5, C.byref(c)) >= 0
        ), job.error()
        n = c.group_count
        got[f"constructive input {mirror}"] = (
            [getattr(c, f) for f, _ in c._fields_[:5]]
            + [c.width, c.height]
            + read(
                c,
                (
                    ("xy", 2 * c.point_count),
                    ("ring_starts", c.ring_count),
                    ("ring_sizes", c.ring_count),
                    ("ring_groups", c.ring_count),
                    ("ring_holes", c.ring_count),
                    ("quantities", n),
                    ("mirrors", n),
                    ("angles", c.angle_count),
                    ("angle_starts", n),
                    ("angle_counts", n),
                ),
            )
        )
        at = Placement()
        lib.on_nest_place_constructive(
            job.p, 0, 1, D(12), D(7), D(math.pi / 2), mirror, C.byref(at)
        )
        got[f"constructive placement {mirror}"] = [getattr(at, f) for f, _ in at._fields_]

    bad_job = Job([[stock()[0], [rect(400, 50, 100, 61)]]], groups()[:1])
    got["constructive refuses"] = [
        lib.on_nest_constructive(bad_job.p, 0, dbl([]), 0, 5, C.byref(c)),
        bad_job.error(),
    ]

    return got


def rect_groups():
    return [
        (b, [rect(300 * b, -50 * i, 20 + 7 * i, 14 + 3 * b)], 2 + i, 0, 2 - i)
        for b in (0, 1)
        for i in range(3)
    ]


def nfp():
    """The engine is threaded and may choose among equal layouts, so this checks rules and not positions."""
    sheets = [[rect(500 + 120 * i, 0, 100, 60)] for i in range(4)]
    job = Job([sheets], [(0, *g[1:]) for g in rect_groups()])
    group, sheet = [], []

    for order in (0, 1):
        check(
            job.solve(input_order=order, attempts=2) == 1, f"NFP nest solved, input order {order}"
        )
        group, sheet, _ = job.result()
        check(
            group == sorted(group) and len(group) == 18 and min(sheet) >= 0,
            "every copy has a place",
        )
        check(not job.layout_error(sheets), "layout is valid " + job.layout_error(sheets))

    sets = [sheets[:2], [[rect(2000 + 120 * i, 0, 100, 60)] for i in range(3)]]
    job = Job(sets, rect_groups())
    check(job.solve() == 2, "two batches solved")
    group, sheet, _ = job.result()
    used = job.sheets()
    pairs = list(zip(used[::2], used[1::2]))
    check(
        all(pairs[s][0] == rect_groups()[g][0] for g, s in zip(group, sheet)),
        "every batch stays on its sheets",
    )
    where = [sets[a][b] for a, b in pairs]
    check(not job.layout_error(where), "batch layout is valid " + job.layout_error(where))
    lib.on_nest_stop(job.p)
    check(job.solve() == 0, "a stopped job solves no further batch")
    check(Job(sets, rect_groups()).solve() == 2, "but another job does")

    # The same job in metres gives the same layout: tolerances meant for millimetres once let parts
    # overlap there.
    disc = [
        (30 * math.cos(math.pi * k / 40), 30 * math.sin(math.pi * k / 40), 0) for k in range(80)
    ] + [(30, 0, 0)]
    found = []

    for unit in (1.0, 0.001):

        def small(ring):
            return [tuple(unit * c for c in p) for p in ring]

        job = Job(
            [[[small(rect(0, 0, 1000, 570))]]],
            [(0, [small(disc)], 9, 0, 0), (0, [small(rect(0, 0, 130, 45))], 5, 0, 1)],
        )
        job.solve(curve_tolerance=1.0)  # the interfaces pass 1 in any unit
        found.append(
            [
                [round(v, 3) for v in at[:4]] + [round(v / unit, 1) for v in at[4:6]]
                for at in job.result()[2]
            ]
        )

    check(found[0] == found[1] and len(found[0]) == 14, "a job in metres nests as in millimetres")

    # Batches that share a sheet set get copies of it; four batches here, two sets, the second one
    # further left.
    shared = [[[rect(500, 0, 100, 60)]], [[rect(100, 0, 100, 60)], [rect(220, 0, 100, 60)]]]
    parts = [(b, [rect(300 * b, -50, 40, 30)], 2, 0, 0) for b in range(4)]

    def boxes(job):
        out = []

        for g, s, a in zip(*job.result()):
            ring = [
                (a[0] * x + a[1] * y + a[4], a[2] * x + a[3] * y + a[5])
                for x, y, _ in parts[g][1][0]
            ]
            out.append((g, s, *[f(p[k] for p in ring) for f in (min, max) for k in (0, 1)]))

        return out

    def result_sheets(job):
        pairs, batches = job.sheets(), ints([0] * 40)
        n = lib.on_nest_result_batches(job.p, 40, batches)
        assert 2 * n == len(pairs)
        found = []

        for s, i, b in zip(pairs[::2], pairs[1::2], batches):
            ring, shift = shared[s][i][0], lib.on_nest_batch_shift(job.p, b)
            found.append((b, ring[0][0] + shift, ring[0][1], ring[2][0] + shift, ring[2][1]))

        return found

    layouts_of = {}

    for engine in ("NFP", "collision"):
        job = Job(shared, parts)

        if engine == "NFP":
            job.solve()
        else:
            for b in range(4):
                f = Flat()
                lib.on_nest_flatten(job.p, b, C.byref(f))
                on = b == 2  # batch 2 uses its second sheet, so its first copy stays empty
                lib.on_nest_set_result(
                    job.p, b, dbl([0, 40]), dbl([0, 0]), dbl([0, 0]), ints([on, on]), 1 + on
                )

            lib.on_nest_assemble(job.p)

        placed, sheets_out = boxes(job), result_sheets(job)
        layouts_of[engine] = job
        check(
            all(
                sheets_out[s][0] == parts[g][0]
                and x >= sheets_out[s][1] - 1e-3
                and X <= sheets_out[s][3] + 1e-3
                and y >= sheets_out[s][2] - 1e-3
                and Y <= sheets_out[s][4] + 1e-3
                for g, s, x, y, X, Y in placed
            )
            and len(placed) == 8,
            f"{engine}: every part is on the sheet its id names, and on its batch's",
        )
        check(
            all(
                min(a[3], b[3]) <= max(a[1], b[1])
                for i, a in enumerate(sheets_out)
                for b in sheets_out[:i]
            ),
            f"{engine}: batches that share a sheet set never overlap",
        )

    shifts = [[lib.on_nest_batch_shift(j.p, b) for b in range(4)] for j in layouts_of.values()]
    check(
        shifts[0] == shifts[1] and shifts[0][:2] == [0, 0] and 0 < shifts[0][2] < shifts[0][3],
        "both engines move the copies equally, sheets of their own stay",
    )
    check(
        result_sheets(layouts_of["collision"])[:3]
        == [(0, 500, 0, 600, 60), (1, 100, 0, 200, 60), (1, 220, 0, 320, 60)]
        and [s[0] for s in result_sheets(layouts_of["collision"])] == [0, 1, 1, 2, 3],
        "empty copies are not listed",
    )

    # One row per batch: the copies go below all sheets, and only sheets with parts are listed.
    for engine in ("NFP", "collision"):
        job = Job(shared, parts)
        lib.on_nest_batch_rows(job.p, 1)

        if engine == "NFP":
            job.solve()
        else:
            for b in range(4):
                f = Flat()
                lib.on_nest_flatten(job.p, b, C.byref(f))
                lib.on_nest_set_result(
                    job.p,
                    b,
                    dbl([0, 40]),
                    dbl([0, 0]),
                    dbl([0, 0]),
                    ints([b == 2] * 2),
                    1 + (b == 2),
                )

            lib.on_nest_assemble(job.p)

        rows, pairs, batches = [], job.sheets(), ints([0] * 40)
        lib.on_nest_result_batches(job.p, 40, batches)

        for s, i, b in zip(pairs[::2], pairs[1::2], batches):
            ring, move = shared[s][i][0], dbl([0, 0])
            lib.on_nest_batch_move(job.p, b, move)
            rows.append(
                (
                    b,
                    ring[0][0] + move[0],
                    ring[0][1] + move[1],
                    ring[2][0] + move[0],
                    ring[2][1] + move[1],
                )
            )

        check(
            all(
                rows[s][0] == parts[g][0]
                and x >= rows[s][1] - 1e-3
                and X <= rows[s][3] + 1e-3
                and y >= rows[s][2] - 1e-3
                and Y <= rows[s][4] + 1e-3
                for g, s, x, y, X, Y in boxes(job)
            ),
            f"{engine}, rows: every part is on its sheet",
        )
        tops = [max(r[4] for r in rows if r[0] == b) for b in range(4)]
        check(
            tops[3] < min(r[2] for r in rows if r[0] == 2)
            and tops[2] < min(r[2] for r in rows if r[0] < 2)
            and lib.on_nest_batch_shift(job.p, 3) == 0,
            f"{engine}, rows: one batch below the other",
        )
        check(
            {s for s in range(len(rows))} == {s for _, s, *_ in boxes(job)},
            f"{engine}, rows: only sheets with parts",
        )

    # No part fits on the first and third sheet: only the others are listed, and the ids follow.
    job = Job(
        [[[rect(0, 0, 5, 5)], [rect(10, 0, 45, 35)], [rect(60, 0, 5, 5)], [rect(70, 0, 45, 35)]]],
        [(0, [rect(0, -50, 40, 30)], 2, 0, 0)],
    )
    job.solve()
    check(
        job.sheets() == [0, 1, 0, 3]
        and sorted(job.result()[1]) == [0, 1]
        and all(abs(a[4] - (10, 70)[s]) < 6 for s, a in zip(job.result()[1], job.result()[2])),
        "NFP lists the sheets that hold parts, and ids point into that list",
    )

    # Element Holes: small parts go into the hole of the frame, or stay out of it.
    frames = (
        [[[rect(0, 0, 420, 220)]]],
        [
            (0, [rect(0, 0, 100, 100), rect(10, 10, 80, 80)[::-1]], 2, 0, 0),
            (0, [rect(0, 0, 30, 20)], 12, 0, 1),
        ],
    )

    for order in (0, 1):
        for holes in (1, 0):
            job = Job(*frames)
            job.solve(use_holes=holes, input_order=order)
            group, sheet, at = job.result()
            boxes_ = [
                [f(a[0] * x + a[1] * y + a[4] for x, y, _ in ring) for f in (min, max)]
                + [f(a[2] * x + a[3] * y + a[5] for x, y, _ in ring) for f in (min, max)]
                for g, a in zip(group, at)
                for ring in [frames[1][g][1][0]]
            ]
            big_, small = boxes_[:2], boxes_[2:]
            inside = sum(
                any(b[0] < s[0] and s[1] < b[1] and b[2] < s[2] and s[3] < b[3] for b in big_)
                for s in small
            )
            check(
                min(sheet) == 0 and (inside > 0 if holes else inside == 0),
                f"element holes {'fill' if holes else 'off'}, input order {order}: {inside} of 12 small parts in a hole",
            )

    # GitHub issue 11: a 1250 x 100 rectangle fits on 1200 x 800 only at 22 to 35 degrees.
    big = [[[rect(0, 0, 1200, 800)]]]

    for spacing in (0, 5):
        job = Job(
            big, [(0, [rect(0, 0, 1250, 100)], 1, 0, 0), (0, [rect(0, 0, 200, 150)], 2, 0, 1)]
        )
        job.solve(rotations=8, spacing=spacing)
        _, sheet, at = job.result()
        corners = [
            (a[0] * x + a[1] * y + a[4], a[2] * x + a[3] * y + a[5])
            for a in at[:1]
            for x, y, _ in rect(0, 0, 1250, 100)
        ]
        check(
            sheet == [0] * 3
            and all(-1e-3 <= x <= 1200.001 and -1e-3 <= y <= 800.001 for x, y in corners),
            f"a rectangle that fits only diagonally is placed, spacing {spacing}",
        )

    for limit, length in ((1, 1250), (4, 1250), (0, 1500)):
        job = Job(big, [(0, [rect(0, 0, length, 100)], 1, limit, 0)])
        job.solve(rotations=8)
        check(job.result()[1] == [-1], f"length {length}, rotation limit {limit}: stays unplaced")

    # Rotations 1: no part is turned, also not one drawn tilted, a pair of triangles or a part that
    # fits in no other way.
    def turned(points, angle):
        c, s = math.cos(angle), math.sin(angle)
        return [(c * x - s * y, s * x + c * y, 0) for x, y in points]

    shapes = [
        turned(((0, 0), (95, 0), (95, 40), (0, 40), (0, 0)), 0.5),
        turned(((0, 0), (80, 0), (0, 60), (0, 0)), 0.2),
        turned(((0, 0), (70, 0), (70, 20), (20, 20), (20, 60), (0, 60), (0, 0)), 1.1),
    ]

    for rotations in (1, 4):
        job = Job(
            [[[rect(0, 0, 300, 200)]] * 4],
            [(0, [s], 5, 0, i) for i, s in enumerate(shapes)]
            + [(0, [turned(((0, 0), (290, 0), (290, 95), (0, 95), (0, 0)), 0.5)], 1, 0, 3)],
        )
        job.solve(rotations=rotations, tidy=3)
        _, sheet, at = job.result()
        kept = all(abs(a[0] - 1) < 1e-9 and abs(a[2]) < 1e-9 for a in at)
        check(
            kept is (rotations == 1)
            and (sheet[-1] < 0) is (rotations == 1)
            and min(sheet[:-1]) >= 0,
            f"rotations {rotations}: parts drawn tilted are {'not ' if kept else ''}turned",
        )

    # Packing 3 is Bottom Left, no longer the same as 2 (Squeeze).
    layouts = {}

    for placement in (2, 3):
        layouts[placement] = []

        for seed in range(3):
            pick, parts = random.Random(seed), []

            for i in range(7):
                w, h = pick.randint(12, 45), pick.randint(10, 35)
                parts.append(
                    (
                        0,
                        [
                            [
                                (0, 0, 0),
                                (w, 0, 0),
                                (w - pick.randint(2, 9), h, 0),
                                (0, h, 0),
                                (0, 0, 0),
                            ]
                        ],
                        1,
                        1,
                        0,
                    )
                )

            job = Job([[[rect(0, 0, 150, 80)]]], parts)
            job.solve(
                placement=placement,
                rotations=1,
                all_rotations=0,
                population=1,
                generations=1,
                curve_tolerance=0,
            )
            group, sheet, at = job.result()
            layouts[placement].append(
                sorted((g, round(a[4], 1), round(a[5], 1)) for g, a in zip(group, at))
            )
            check(sheet == [0] * 7, f"packing {placement}: all parts on the sheet")

    check(
        all(a != b for a, b in zip(*layouts.values())),
        "Bottom Left gives another layout than Squeeze",
    )

    # Three Ls nest into each other on 82 x 82. Their hulls (3 x 2350) are larger than the sheet
    # (6724).
    ell = [(x, y, 0) for x, y in ((0, 0), (60, 0), (60, 10), (10, 10), (10, 60), (0, 60), (0, 0))]

    for exact in (1, 0):
        for hull in (0, 1):
            job = Job([[[rect(0, 0, 82, 82)]]], [(0, [ell], 3, 0, 0)])
            job.solve(curve_tolerance=0, exact_nfp=exact, simplify=hull, generations=10)
            _, sheet, at = job.result()
            arms = []

            for k, a in enumerate(at):
                if sheet[k] >= 0:
                    for x, y, X, Y in ((0, 0, 60, 10), (0, 10, 10, 60)):
                        p = [
                            (a[0] * u + a[1] * v + a[4], a[2] * u + a[3] * v + a[5])
                            for u, v in ((x, y), (X, Y))
                        ]
                        arms.append((k, *map(min, *p), *map(max, *p)))

            apart = all(
                min(a[3], b[3]) - max(a[1], b[1]) < 1e-3 or min(a[4], b[4]) - max(a[2], b[2]) < 1e-3
                for a in arms
                for b in arms
                if a[0] < b[0]
            )
            fits = sum(s >= 0 for s in sheet)
            check(
                apart and fits == 3,
                f"tolerance 0, exact {exact}: {fits} of 3 Ls fit as drawn, old hull setting {hull}",
            )

    # An L that fits nowhere keeps the engine busy until it is stopped.
    huge = [
        (0, 0, 0),
        (900, 0, 0),
        (900, 270, 0),
        (270, 270, 0),
        (270, 900, 0),
        (0, 900, 0),
        (0, 0, 0),
    ]
    ells = [
        (
            b,
            [
                [
                    (x * k, y * k, 0)
                    for x, y in ((0, 0), (20, 0), (20, 6), (6, 6), (6, 20), (0, 20), (0, 0))
                ]
            ],
            6,
            0,
            1,
        )
        for b, k in ((0, 1), (0, 0.8), (1, 1))
    ]
    job = Job([sheets, sheets], [(0, [huge], 1, 0, 0)] + ells)
    done = []
    thread = threading.Thread(
        target=lambda: done.append(job.solve(generations=10**6, attempts=50, population=10))
    )
    thread.start()
    generation, at, group, seen, end = (
        C.c_longlong(),
        (Placement * 30)(),
        ints([0] * 30),
        0,
        time.time() + 60,
    )

    while time.time() < end and not (seen and generation.value > 1):
        lib.on_nest_progress(job.p, None, None, C.byref(generation), None)
        seen = lib.on_nest_live(job.p, 30, group, at)
        time.sleep(0.02)

    check(
        seen > 0 and generation.value > 1 and not done, "progress and live layout during the solve"
    )
    start = time.time()
    lib.on_nest_stop(job.p)

    while thread.is_alive() and time.time() < start + 20:
        lib.on_nest_progress(job.p, None, None, None, None)
        time.sleep(0.02)

    check(done == [1], f"a stop ends attempts and batches ({time.time() - start:.2f} s)")
    group, sheet, _ = job.result()
    check(
        [s >= 0 for s in sheet] == [False] + [True] * 12 + [False] * 6,
        "a stop keeps the layout it had",
    )


def live_layout_is_of_this_job():
    """The preview of a job never shows the layout of the job before it."""
    sheet = [(0, 0, 0), (100, 0, 0), (100, 100, 0), (0, 100, 0), (0, 0, 0)]
    small = [(0, 0, 0), (20, 0, 0), (20, 10, 0), (0, 20, 0), (0, 0, 0)]
    large = [(5 * x, 10 * y, 0) for x, y, _ in sheet]
    group, at = ints([0] * 8), (Placement * 8)()
    looks = wrong = 0

    for _ in range(150):
        Job([[[sheet]]], [(0, [small], 8, 0, 0)]).solve(generations=1, population=3)
        job = Job([[[sheet]]], [(0, [large], 8, 0, 0)])  # fits nowhere
        thread = threading.Thread(target=lambda: job.solve(generations=1, population=3))
        thread.start()

        while thread.is_alive():
            looks += 1
            wrong += lib.on_nest_live(job.p, 8, group, at) > 0

        thread.join()

    check(looks > 150 and wrong == 0, f"live layout of this job only ({wrong} of {looks} looks)")


def same(a, b):
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(map(same, a, b))

    if isinstance(a, float) or isinstance(b, float):
        return abs(a - b) <= 1e-7 * max(1.0, abs(a), abs(b))

    return a == b


def stored_values():
    sheet_supply()
    got = {**rings_and_curves(), **layouts(), **jobs()}

    if "--update" in sys.argv:
        EXPECTED.write_text(
            "{\n"
            + ",\n".join(f"{json.dumps(k)}: {json.dumps(v)}" for k, v in got.items())
            + "\n}\n"
        )
        print("wrote", len(got), "values to", EXPECTED)

    want = json.loads(EXPECTED.read_text())
    wrong = [
        k for k in {**want, **got} if k not in want or k not in got or not same(want[k], got[k])
    ]
    check(not wrong, f"{len(want)} stored results " + ", ".join(wrong[:5]))


def main():
    rnd = random.Random(3)
    errors = []

    for case in range(120):
        tilt = case % 2
        bin_ = [rnd.uniform(50, 120) for _ in range(3)]
        boxes = [[rnd.uniform(5, 60) for _ in range(3)] for _ in range(rnd.randint(1, 45))]
        used, where, out = pack(bin_, boxes, tilt)
        errors.append(layout_error(bin_, boxes, where, out, tilt))

        for b, k in zip(boxes, where):
            room = (
                all(p <= q for p, q in zip(sorted(b), sorted(bin_)))
                if tilt
                else b[1] <= bin_[1]
                and sorted((b[0], b[2])) <= sorted((bin_[0], bin_[2]))
                and max(b[0], b[2]) <= max(bin_[0], bin_[2])
                and min(b[0], b[2]) <= min(bin_[0], bin_[2])
            )

            if (k >= 0) != room:
                errors.append("a box was left out that fits, or the other way round")

    check(
        not any(errors),
        "120 random packings are valid and complete " + next((e for e in errors if e), ""),
    )
    used, where, _ = pack([100, 100, 100], [[50, 50, 50]] * 8)
    check(used == 1 and where == [0] * 8, "8 half cubes fill one bin exactly")
    used, where, _ = pack([2400, 2000, 2400], [[600, 500, 600]] * 64)
    check(used == 1, "a full container of 11.5 m3 in mm")
    used, where, _ = pack([100, 100, 100], [[50, 50, 50], [10, 101, 10], [200, 5, 5], [20, 20, 20]])
    check(where == [0, -1, -1, 0], "boxes that do not fit are left out, the rest is packed")
    used, where, _ = pack([100, 100, 100], [[90, 90, 90]] * 3, max_bins=1)
    check(used == 1 and sorted(where) == [-1, -1, 0], "one bin only")
    check(pack([0.3, 0.2, 0.1], [[0.1, 0.1, 0.1]] * 6)[1] == [0] * 6, "sizes in metres")
    a, b = (
        pack([90, 80, 70], [[13 + k, 20, 31 - k] for k in range(20)]),
        pack([90, 80, 70], [[13 + k, 20, 31 - k] for k in range(20)]),
    )
    check(a == b, "same input, same packing")
    check(pack([100, 100, 100], [[10, 0, 10], [50, 50, 50]])[1] == [0, 0], "a flat item is packed")
    check(pack([100, 0, 100], [[10, 10, 10]])[0] < 0, "a flat container is refused")

    worst = 0

    for size in (0.002, 0.5, 3.7, 100.3, 25000):
        for dx, dy in ((0, 0), (-7.3, 1234.56)):

            def move(pts):
                return [(size * x + dx, size * y + dy) for x, y in pts]

            square = move([(0, 0), (1, 0), (1, 1), (0, 1)])
            triangle = move([(0, 0), (1, 0), (0, 1)])

            for pts, want in ((square, 0.5), (triangle, 1 - math.sqrt(0.5))):
                rc, x, y, r = circle([pts])
                worst = max(worst, abs(r / size - want) if rc == 0 else 9)

    check(
        worst < 0.0011,
        f"squares and triangles from 0.002 to 25000 units: worst radius error {worst:.5f} of the size",
    )
    rc, x, y, r = circle(
        [[(0, 0), (3, 0), (3, 1), (0, 1)], [(0.2, 0.2), (1.4, 0.2), (1.4, 0.8), (0.2, 0.8)]], 0
    )
    check(rc == 0 and abs(r - 0.5) < 0.002 and x > 1.8, "a hole is avoided, and tolerance 0 works")
    check(escape_matches_plain(), "the escape of a curve equals a plain search over every segment")
    clearance()
    sheet_rings()
    small_rounds()
    stored_values()
    nfp()
    live_layout_is_of_this_job()

    return bad > 0


sys.exit(main())
