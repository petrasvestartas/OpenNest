"""Tests of the repair of drawings (part of the nfp_nest library), checked with Shapely.

    python drawing_test.py path/to/nfp_nest.so [--quick]

200 random drawings of known parts with holes and engravings are broken on purpose: exploded, in any order and direction, with
gaps, doubled and overlapping lines. The parts have to come back within the tolerance, and every repair has to be marked.
Heights and planes are laid flat before, in C#.
"""

import collections
import ctypes as C
import math
import random
import sys

import numpy as np
from shapely.geometry import Point
from shapely.geometry import Polygon

P = C.c_void_p
lib = C.CDLL([a for a in sys.argv[1:] if not a.startswith("--")][0])
lib.on_drawing_create.restype = P
lib.on_drawing_create.argtypes = [C.c_int, P, P, P, P, C.c_double, C.c_double, C.c_int]
lib.on_drawing_dashes.restype, lib.on_drawing_dashes.argtypes = C.c_double, [P]
lib.on_drawing_destroy.argtypes, lib.on_drawing_counts.argtypes, lib.on_drawing_result.argtypes = (
    [P],
    [P, P],
    [P] * 9,
)
OUTLINE, HOLE, ENGRAVING, OPEN, CROSSING, FRAME, NOTE = range(7)
DOUBLE, MERGED, CLOSED, LOOSE_END, CROSS, BRANCH, PAPER, LEFT_OUT, DASHED = range(9)
bad = 0


def check(name, ok, note=""):
    global bad

    if not ok:
        bad += 1
        print(f"  FAIL {name} {note}")


def line(a, b):
    return [0, -1, np.array([a, b], float)]


def arc(c, r, a, b, tol):
    n = max(4, 2 * math.ceil(abs(b - a) / (4 * math.acos(1 - min(0.5, 0.25 * tol / r)))))
    t = np.linspace(a, b, n + 1)

    return [1, -1, np.column_stack([c[0] + r * np.cos(t), c[1] + r * np.sin(t)])]


def flat(kind, start, mid, end, tol):
    """The points of a piece of the result."""

    if kind % 4 != 1:
        return np.array([start, end])

    if np.allclose(start, end, atol=1e-9):
        c = (start + mid) / 2
        return arc(
            c,
            np.linalg.norm(start - c),
            math.atan2(*(start - c)[::-1]),
            math.atan2(*(start - c)[::-1]) + 2 * math.pi,
            tol,
        )[2]

    (ax, ay), (bx, by), (cx, cy) = start, mid, end
    d = 2 * ((bx - ax) * (cy - ay) - (by - ay) * (cx - ax))
    u, v = (bx - ax) ** 2 + (by - ay) ** 2, (cx - ax) ** 2 + (cy - ay) ** 2
    c = np.array(
        [ax + ((cy - ay) * u - (by - ay) * v) / d, ay + ((bx - ax) * v - (cx - ax) * u) / d]
    )
    a, m, e = (math.atan2(*(p - c)[::-1]) for p in (start, mid, end))
    turn = 1 if d > 0 else -1

    return arc(c, np.linalg.norm(start - c), a, a + turn * ((turn * (e - a)) % (2 * math.pi)), tol)[
        2
    ]


def run(pieces, tol=0.01, gap=0.1, keep=False):
    global dashes

    def i32(v):
        return np.array([*v, 0], dtype=np.int32)

    a = [
        i32([p[0] for p in pieces]),
        i32([p[1] for p in pieces]),
        i32([len(p[2]) for p in pieces]),
        np.concatenate([p[2].reshape(-1) for p in pieces] + [np.zeros(1)]),
    ]
    h = lib.on_drawing_create(len(pieces), *[v.ctypes.data for v in a], tol, gap, keep)

    if not h:
        return None

    dashes = lib.on_drawing_dashes(h)
    n = i32([0] * 3)
    lib.on_drawing_counts(h, n.ctypes.data)
    c, p, m = (int(v) for v in n[:3])
    roles, outlines, sizes, kinds, sources, marks = (i32([0] * k) for k in (c, c, c, p, p, m))
    xy, places = np.zeros((p + 1, 3, 2)), np.zeros((m + 1, 2))
    lib.on_drawing_result(
        h, *[v.ctypes.data for v in (roles, outlines, sizes, kinds, sources, xy, marks, places)]
    )
    lib.on_drawing_destroy(h)
    chains, at = [], 0

    for k in range(c):
        own = []

        for i in range(at, at + sizes[k]):
            own.append(
                pieces[sources[i]][2][:: -1 if kinds[i] & 4 else 1]
                if kinds[i] < 8
                else flat(kinds[i], *xy[i], tol)
            )
            check(
                "direction",
                np.allclose(own[-1][0], xy[i][0], atol=1e-6)
                and np.allclose(own[-1][-1], xy[i][2], atol=1e-6),
            )

        chains.append(
            (int(roles[k]), int(outlines[k]), np.vstack(own), list(kinds[at : at + sizes[k]] % 4))
        )
        at += sizes[k]

    return chains, [(int(marks[k]), places[k]) for k in range(m)]


def count(marks, kind):
    return sum(m[0] == kind for m in marks)


def shape(rng, x, y, tol):
    """Pieces of one part, in order: outline, holes and engravings; and its polygon."""
    kind = rng.randrange(4)
    w, h = rng.uniform(60, 200), rng.uniform(50, 150)

    if kind == 0:
        v = [(0, 0), (w, 0), (w, h), (0, h)]
    elif kind == 1:
        v = [(0, 0), (w, 0), (w, h * 0.4), (w * 0.4, h * 0.4), (w * 0.4, h), (0, h)]
    else:
        n = rng.randrange(5, 9)
        v = [
            (
                w / 2 + w / 2 * math.cos(2 * math.pi * i / n) * rng.uniform(0.7, 1),
                h / 2 + h / 2 * math.sin(2 * math.pi * i / n) * rng.uniform(0.7, 1),
            )
            for i in range(n)
        ]

    v = [np.array(p) + (x, y) for p in v]

    if kind == 3:  # a slot with round ends
        r = h / 4
        a, b = np.array([x, y]), np.array([x + w, y])
        outline = [
            line(a + (0, -r), b + (0, -r)),
            arc(b, r, -math.pi / 2, math.pi / 2, tol),
            line(b + (0, r), a + (0, r)),
            arc(a, r, math.pi / 2, 3 * math.pi / 2, tol),
        ]
        middle, room = (a + b) / 2, r
    else:
        outline = [line(p, q) for p, q in zip(v, v[1:] + v[:1])]
        middle = np.array([x + 0.2 * w, y + 0.2 * h]) if kind == 1 else np.mean(v, 0)
        room = Polygon(v).exterior.distance(Point(middle))

    loops = [outline]

    if rng.random() < 0.7:
        r = room * rng.uniform(0.2, 0.5)

        if rng.random() < 0.5:
            loops.append([arc(middle, r, 0, 2 * math.pi, tol)])
            loops[-1][0][2][-1] = loops[-1][0][2][0]
        else:
            q = [
                middle + r * np.array(p)
                for p in ((-0.7, -0.7), (0.7, -0.7), (0.7, 0.7), (-0.7, 0.7))
            ]
            loops.append([line(a, b) for a, b in zip(q, q[1:] + q[:1])])

    marks = (
        [line(middle + room * np.array([-0.5, 0.8]), middle + room * np.array([0.5, 0.8]))]
        if rng.random() < 0.5
        else []
    )

    def ring(loop_part):
        return np.vstack([p[2][:-1] for p in loop_part])

    return loops, marks, Polygon(ring(loops[0]), [ring(loop_part) for loop_part in loops[1:]])


def broken(rng, tol, gap, far):
    """A drawing of some parts, broken. Returns pieces, polygons, engravings and the repairs that must be marked."""
    pieces, polygons, engraved, closed, doubled = [], [], 0, 0, 0

    for k in range(rng.randrange(1, 7)):
        loops, marks, polygon = shape(rng, far + 300 * (k % 3), far / 3 + 300 * (k // 3), tol)
        polygons.append(polygon)
        engraved += len(marks)

        for loop in loops:
            for i, p in enumerate(loop):
                p = [p[0], -1, p[2].copy()]

                if len(loop) > 1 and p[0] == 0 and rng.random() < 0.25:
                    # one end too short or too long, by less than the gap
                    d = p[2][1] - p[2][0]
                    p[2][1] += (
                        d / np.linalg.norm(d) * rng.uniform(0.2, 0.6) * gap * rng.choice((-1, 1))
                    )
                    closed += 1

                if rng.random() < 0.15:
                    pieces.append([p[0], -1, p[2][:: rng.choice((-1, 1))].copy()])
                    doubled += 1
                elif p[0] == 0 and rng.random() < 0.15:
                    # two lines that overlap
                    a, b = p[2]
                    pieces.append(line(a, a + 0.7 * (b - a)))
                    p = line(b, a + 0.4 * (b - a))
                    doubled += 1

                pieces.append(p)

        pieces += marks

    rng.shuffle(pieces)

    return (
        [[p[0], -1, p[2][:: rng.choice((-1, 1))].copy()] for p in pieces],
        polygons,
        engraved,
        closed,
        doubled,
    )


def random_drawings(rng):
    n = 40 if "--quick" in sys.argv else 200

    for k in range(n):
        tol, far = 0.01, (0, 0, 1e5)[k % 3]
        gap = 0.2
        pieces, polygons, engraved, closed, doubled = broken(rng, tol, gap, far)
        chains, marks = run(pieces, tol, gap)
        outlines = {i: c for i, c in enumerate(chains) if c[0] == OUTLINE}
        name = f"drawing {k}"

        if len(outlines) != len(polygons):
            check(
                name,
                False,
                f"{len(outlines)} outlines, not {len(polygons)}, roles {[c[0] for c in chains]}",
            )
            continue

        for i, c in outlines.items():
            got = Polygon(c[2], [d[2] for d in chains if d[0] == HOLE and d[1] == i])
            best = min(polygons, key=lambda p: p.centroid.distance(got.centroid))
            off = max(best.boundary.hausdorff_distance(got.boundary), 0)
            check(
                name + ", outline",
                len(best.interiors) == len(got.interiors) and off < tol,
                f"off by {off}, holes {len(got.interiors)} of {len(best.interiors)}",
            )

        check(
            name + ", engravings",
            sum(c[0] == ENGRAVING for c in chains) == engraved
            and not any(c[0] in (OPEN, CROSSING) for c in chains),
            [c[0] for c in chains],
        )
        check(
            name + ", marks",
            count(marks, CLOSED) == closed
            and count(marks, DOUBLE) + count(marks, MERGED) == doubled,
            (closed, doubled, [m[0] for m in marks]),
        )


def square(x, y, s):
    v = [(x, y), (x + s, y), (x + s, y + s), (x, y + s)]
    return [line(a, b) for a, b in zip(v, v[1:] + v[:1])]


def closed_curve(points, number):
    return [[0, number, np.array([a, b], float)] for a, b in zip(points, points[1:] + points[:1])]


def rect(x, y, w, h):
    v = [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]
    return [line(a, b) for a, b in zip(v, v[1:] + v[:1])]


def paper(square, hole, roles):
    """Frames with good signs go, a plate that looks like one stays."""
    plate = rect(100, 120, 90, 60) + [hole(120, 150, 6, 900), hole(170, 150, 6, 901)]
    inner = rect(10, 10, 400, 277)
    ticks = [
        line(a, b) for x in (105, 210, 315) for a, b in (((x, 0), (x, 10)), ((x, 287), (x, 297)))
    ] + [line((0, 148), (10, 148)), line((410, 148), (420, 148))]
    title = (
        [line((230, 10), (230, 60)), line((230, 60), (410, 60))]
        + [line((230, y), (410, y)) for y in (20, 30, 45)]
        + [line((300, 10), (300, 60))]
    )

    for name, border in (
        ("two lines and ticks", rect(0, 0, 420, 297) + inner + ticks),
        ("two lines and a title block", rect(0, 0, 420, 297) + inner + title),
        ("everything", rect(0, 0, 420, 297) + inner + ticks + title),
        ("one line, title block, paper size", rect(10, 10, 400, 283) + title),
        ("ticks on a paper size", rect(0, 0, 420, 297) + ticks),
    ):
        c, m = run(border + plate)
        parts = [Polygon(x[2]).bounds for x in c if x[0] == OUTLINE]
        check(
            "paper, " + name,
            [x for x in roles(c) if x != FRAME] == [OUTLINE, HOLE, HOLE]
            and np.allclose(parts[0], (100, 120, 190, 180))
            and roles(c).count(FRAME) == len(border)
            and [x[0] for x in m] == [LEFT_OUT],
            (name, collections.Counter(roles(c)), m),
        )
        c, m = run(border + plate, keep=True)
        check(
            "paper kept, " + name,
            FRAME not in roles(c) and count(m, PAPER) == 1,
            collections.Counter(roles(c)),
        )

    c, m = run(rect(0, 0, 420, 297) + inner + ticks + title)
    check("a frame with nothing in it stays", FRAME not in roles(c), roles(c))
    double = rect(0, 0, 420, 297) + [[0, 77, p[2]] for p in inner]

    for name, border, n in (
        ("a frame with a part in its window", double, 2),
        ("a sheet with a part", rect(0, 0, 420, 297), 2),
        (
            "a sheet with parts in a corner",
            rect(0, 0, 500, 250) + [q for i in range(3) for q in rect(40 * i, 0, 40, 50)],
            2,
        ),
    ):
        c, m = run(border + plate)
        check(name + " stays", FRAME not in roles(c) and not count(m, LEFT_OUT), (roles(c), m))


def pointers(square, hole, roles):
    holes = [
        hole(x, y, 4, 800 + 10 * i + k)
        for i, x in enumerate((30, 100, 170))
        for k, y in enumerate((30, 170))
    ]
    plate = square(0, 0, 200) + holes
    letter = [line((60, 90), (80, 120)), line((80, 120), (100, 90)), line((67, 100), (93, 100))]
    leader = [line((34, 30), (60, -30)), line((60, -30), (90, -30)), line((60, -30), (100, 26))]
    c, m = run(plate + letter + leader)
    check(
        "pointers to holes",
        sum(len(x[3]) for x in c if x[0] == ENGRAVING) == 3
        and roles(c).count(NOTE) == 3
        and not count(m, LOOSE_END),
        (roles(c), m),
    )
    chain = [
        line((100, 34), (120, 100)),
        line((120, 100), (170, 166)),
        line((166, 170), (104, 170)),
    ]
    c, m = run(plate + letter + leader + chain)
    check("on from hole to hole", roles(c).count(NOTE) == 5, (roles(c), m))
    c, m = run(plate + letter + chain)
    check("the same without a pointer is engraved", roles(c).count(NOTE) == 0, (roles(c), m))
    c, m = run(plate + leader + [line((170, 34), (170, 166)), line((174, 30), (200, 30))])
    check(
        "straight from hole to hole or to the edge is engraved",
        roles(c).count(ENGRAVING) == 2,
        (roles(c), m),
    )
    cross = [
        line((24, 30), (36, 30)),
        line((30, 24), (30, 36)),
        line((100, 170), (100, 176)),
        line((100, 170), (106, 170)),
        line((100, 170), (100, 164)),
        line((100, 170), (94, 170)),
    ]
    c, m = run(plate + letter + cross)
    check("centre marks", roles(c).count(NOTE) == 6 and not count(m, LOOSE_END), (roles(c), m))
    c, m = run(plate + [line((0, 30), (200, 30)), line((100, 0), (100, 200))])
    check(
        "long lines through holes are engraved",
        roles(c).count(NOTE) == 0 and roles(c).count(ENGRAVING) == 2,
        (roles(c), m),
    )


def dashed(square, roles):
    def dashes_of(points, dash, gap):
        out = []

        for a, b in zip(points, points[1:] + points[:1]):
            a, b = np.array(a, float), np.array(b, float)
            n = max(1, round(np.linalg.norm(b - a) / (dash + gap)))
            step = (b - a) / n
            out += [
                line(
                    a + i * step + step / np.linalg.norm(step) * gap / 2,
                    a + (i + 1) * step - step / np.linalg.norm(step) * gap / 2,
                )
                for i in range(n)
            ]

        return out

    row = dashes_of([(0, 0), (60, 0), (60, 40), (0, 40)], 6, 1.4) + dashes_of(
        [(100, 0), (140, 0), (120, 50)], 6, 1.4
    )
    c, m = run(row, gap=0.1)
    check(
        "dashed outlines",
        roles(c) == [OPEN] * len(row) and [x[0] for x in m] == [DASHED] * 2 and dashes == 1.5,
        (len(row), m, dashes),
    )
    c, m = run(row, gap=dashes)
    check("closed with that gap", roles(c) == [OUTLINE] * 2 and dashes == 0, (roles(c), dashes))
    c, m = run([p for i, p in enumerate(row) if i != 3], gap=0.1)
    check("one dash is missing", count(m, DASHED) == 1, m)
    c, m = run(
        [line(p[2][0] + 0.2 * (p[2][1] - p[2][0]), p[2][1]) for p in square(0, 0, 100)], gap=0.1
    )
    check("open at the corners is not dashed", not count(m, DASHED) and count(m, LOOSE_END) == 8, m)
    c, m = run([line((8 * i, 0), (8 * i + 6, 0)) for i in range(30)], gap=0.1)
    check("a dashed line leads nowhere", not count(m, DASHED) and dashes == 0, m)


def known_cases():
    def roles(c):
        return sorted(x[0] for x in c)

    s = square(0, 0, 100)
    s[2][2][1] = (1, 100)
    c, m = run(s)
    check(
        "a wide gap stays open",
        roles(c) == [OPEN] and count(m, LOOSE_END) == 2 and count(m, CLOSED) == 0,
        (roles(c), m),
    )
    c, m = run(closed_curve([(0, 0), (100, 100), (100, 0), (0, 100)], 0))
    check(
        "crossing itself",
        roles(c) == [CROSSING] and count(m, CROSS) == 1 and np.allclose(m[0][1], (50, 50)),
        (roles(c), m),
    )
    c, m = run(
        square(0, 0, 100)
        + square(20, 20, 60)
        + square(40, 40, 20)
        + [line((5, 5), (5, 90)), line((25, 25), (30, 30))]
    )
    check("a part in a hole", roles(c) == [OUTLINE, OUTLINE, HOLE, ENGRAVING, OPEN], roles(c))
    tiles = closed_curve([(0, 0), (100, 0), (100, 100), (0, 100)], 0) + closed_curve(
        [(100, 0), (200, 0), (200, 100), (100, 100)], 1
    )
    c, m = run(tiles)
    check("closed tiles side by side", roles(c) == [OUTLINE] * 2 and not m, (roles(c), m))
    c, m = run(
        tiles
        + [line((100, 100), (100, 0))]
        + closed_curve([(100, 100), (0, 100), (0, 0), (100, 0)], 2)
    )
    check(
        "doubles of closed curves",
        roles(c) == [OUTLINE] * 2 and count(m, DOUBLE) == 2,
        (roles(c), m),
    )
    c, m = run(square(0, 0, 100) + [line((0, 40), (100, 40))])
    check(
        "a line across",
        roles(c) == [OUTLINE, ENGRAVING]
        and count(m, BRANCH) == 2
        and abs(Polygon(c[0][2]).area - 1e4) < 1e-6,
        (roles(c), m),
    )
    small = [line((100, 20), (150, 20)), line((150, 20), (150, 70)), line((150, 70), (100, 70))]
    c, m = run(square(0, 0, 100) + small)
    check(
        "a part drawn onto another",
        roles(c) == [OUTLINE, ENGRAVING]
        and count(m, BRANCH) == 2
        and abs(Polygon(c[0][2]).area - 12500) < 1e-6,
        (roles(c), m),
    )
    c, m = run(square(0, 0, 100) + square(100, 100, 50))
    check(
        "two parts that touch in a corner",
        roles(c) == [OUTLINE] * 2 and count(m, BRANCH) == 1,
        (roles(c), m),
    )
    c, m = run([arc((0, 0), 50, 0, 4, 0.01), arc((0, 0), 50, 3, 2 * math.pi + 1, 0.01)])
    check(
        "a circle of two arcs that overlap",
        roles(c) == [OUTLINE]
        and c[0][3] == [1]
        and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5,
        (roles(c), m),
    )

    def ring(n, turn):
        return [
            (50 * math.cos(turn + 2 * math.pi * i / n), 50 * math.sin(turn + 2 * math.pi * i / n))
            for i in range(n)
        ]

    def loose(v):
        return [line(a, b) for a, b in zip(v, v[1:])]

    a, b = ring(300, 0), ring(700, 0.001)
    c, m = run(loose(a + a[:1]) + loose(b + b[:1]))
    check(
        "a circle drawn twice with different corners",
        roles(c) == [OUTLINE] and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5,
        (roles(c), len(m)),
    )
    mixed = loose(a + a[:1]) + loose(b + b[:1])
    random.Random(3).shuffle(mixed)
    c, m = run([p if k % 3 else [p[0], p[1], p[2][::-1].copy()] for k, p in enumerate(mixed)])
    check(
        "the same in any order",
        roles(c) == [OUTLINE]
        and count(m, DOUBLE) < 10
        and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5,
        (roles(c), len(m)),
    )
    c, m = run(loose(a + a[:1]) + loose(b[50:200]))
    check(
        "a part of a circle drawn twice",
        roles(c) == [OUTLINE] and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5,
        (roles(c), len(m)),
    )
    c, m = run(
        [
            line((0, 0), (100, 0)),
            line((0, 0), (40, 0)),
            line((40.5, 0), (100, 0)),
            line((100, 0), (100, 100)),
            line((100, 100), (0, 100)),
            line((0, 100), (0, 0)),
        ]
    )
    check(
        "a line drawn twice, once with a gap",
        roles(c) == [OUTLINE] and abs(Polygon(c[0][2]).area - 1e4) < 1e-6,
        (roles(c), m),
    )
    plate = [[1, 0, p[2]] for p in [arc((0, 0), 125, 0, 2 * math.pi, 0.01)]]
    plate[0][2][-1] = plate[0][2][0]
    c, m = run(
        plate
        + [
            arc((0, 0), 110, -math.pi / 2, math.pi / 2, 0.01),
            line((0, 110), (168, 110)),
            line((168, 110), (168, -110)),
            line((168, -110), (0, -110)),
            arc((60, 0), 10, 0, math.pi, 0.01),
            arc((60, 0), 10, math.pi, 2 * math.pi, 0.01),
        ]
    )
    check(
        "a loop that reaches out of its part",
        roles(c) == [OUTLINE, HOLE, CROSSING]
        and count(m, CROSS) == 2
        and [x[1] for x in c if x[0] == HOLE] == [[x[0] for x in c].index(OUTLINE)],
        (roles(c), m),
    )

    def hole(x, y, r, number):
        return [1, number, np.vstack([(q := arc((x, y), r, 0, 2 * math.pi, 0.01)[2])[:-1], q[:1]])]

    turn = [
        (100 + 40 * math.cos(k * math.pi / 3), 100 + 40 * math.sin(k * math.pi / 3))
        for k in range(6)
    ]
    c, m = run(
        square(0, 0, 200)
        + [hole(100, 100, 40, 4)]
        + [hole(x, y, 4, 5 + k) for k, (x, y) in enumerate(turn)]
        + [hole(100, 100, 10, 11)]
    )
    check(
        "drill holes on a circle",
        roles(c) == [OUTLINE] + [HOLE] * 7 + [ENGRAVING] and count(m, CROSS) == 12,
        (roles(c), m),
    )
    leaves = square(0, 0, 100) + [line((50, 50), (50, 120))]
    c, m = run(leaves)
    check("a pointer from inside to outside", roles(c) == [OUTLINE, NOTE] and not m, (roles(c), m))
    c, m = run(leaves, keep=True)

    def ends(role):
        return sorted(
            (round(x, 6), round(y, 6)) for v in c if v[0] == role for x, y in (v[2][0], v[2][-1])
        )

    check(
        "an engraving that leaves its part",
        roles(c) == [OUTLINE, ENGRAVING, OPEN]
        and ends(ENGRAVING) == [(50, 50), (50, 100)]
        and ends(OPEN) == [(50, 100), (50, 120)]
        and count(m, CROSS) == 1
        and not count(m, LOOSE_END),
        (roles(c), m),
    )
    c, m = run(square(0, 0, 100) + [line((50, 50), (50, 101)), line((-20, 30), (120, 30))])
    check(
        "a line a little too long and a bending line",
        roles(c) == [OUTLINE, ENGRAVING, ENGRAVING, OPEN, OPEN, OPEN],
        (roles(c), m),
    )
    c, m = run(
        [
            arc((0, 0), 50, 0, 3, 0.01),
            arc((0, 0), 50, 3, 2 * math.pi, 0.01),
            arc((40, 0), 30, math.pi / 2 - 0.3, 3 * math.pi / 2 + 0.3, 0.01),
        ]
    )
    far = [np.linalg.norm(v[2], axis=1).max() for v in c if v[0] == ENGRAVING]
    check(
        "an arc that leaves its part twice",
        roles(c) == [OUTLINE, ENGRAVING, OPEN, OPEN] and max(far) < 50.02 and count(m, CROSS) == 2,
        (roles(c), far, m),
    )
    c, m = run(
        square(0, 0, 100)
        + square(60, 40, 20)
        + [line((10, 50), (90, 50)), line((0, 20), (100, 20))]
    )
    check(
        "engravings that stay whole",
        roles(c) == [OUTLINE, HOLE, ENGRAVING, ENGRAVING] and not count(m, CROSS),
        (roles(c), m),
    )
    plate = square(100, 100, 50) + [hole(125, 125, 5, 20)]
    c, m = run(square(0, 0, 300) + plate)
    check(
        "a border of the paper",
        roles(c) == [OUTLINE, OUTLINE, HOLE] and [x[0] for x in m] == [PAPER],
        (roles(c), m),
    )

    for name, more in (
        ("a plate with holes", plate[:4]),
        ("a part beside the border", plate + square(400, 0, 50)),
    ):
        c, m = run(square(0, 0, 300) + more)
        check(name + " is no paper", not count(m, PAPER), (roles(c), m))

    c, m = run([hole(125, 125, 150, 21)] + plate)
    check("a round frame is no paper", not count(m, PAPER), (roles(c), m))
    paper(square, hole, roles)
    pointers(square, hole, roles)
    dashed(square, roles)
    check("nothing", run([]) == ([], []))
    check("a dot", run([line((0, 0), (0, 0))]) == ([], []))
    check("not a number", run([line((0, 0), (math.nan, 0))]) is None)
    many = [p for i in range(40) for k in range(25) for p in square(120 * i, 120 * k, 100)]
    import time

    start = time.perf_counter()
    c, m = run(many)
    took = time.perf_counter() - start
    check("1000 squares", len(c) == 1000 and not m and took < 3, (len(c), took))
    rng = random.Random(5)
    spots = [(rng.uniform(0, 3000), rng.uniform(0, 3000)) for _ in range(20000)]
    busy = (
        square(-10, -10, 3100)
        + [
            hole(60 * i + 20, 60 * k + 20, 5, 1000 + 50 * i + k)
            for i in range(50)
            for k in range(50)
        ]
        + [line(p, (p[0] + rng.uniform(-9, 9), p[1] + 9)) for p in spots]
    )
    start = time.process_time()
    c, m = run(busy)
    late = time.process_time() - start
    check(
        "20000 short lines and 2500 holes",
        roles(c).count(HOLE) == 2500 and late < 20,
        (roles(c).count(HOLE), late),
    )
    print(f"  20000 short lines and 2500 holes: {late:.2f} s")
    print(f"  1000 loose squares: {took:.2f} s")


known_cases()
random_drawings(random.Random(11))
print("drawings:", "all checks passed" if bad == 0 else f"{bad} failed")
sys.exit(1 if bad else 0)
