"""Tests of the repair of drawings (part of the nfp_nest library), checked with Shapely.

    python drawing_test.py path/to/nfp_nest.so [--quick]

200 random drawings of known parts with holes and engravings are broken on purpose: exploded, in any order and direction, with
gaps, doubled and overlapping lines. The parts have to come back within the tolerance, and every repair has to be marked.
Heights and planes are laid flat before, in C#.
"""
import ctypes as C
import math
import random
import sys

import numpy as np
from shapely.geometry import LineString, Point, Polygon

P = C.c_void_p
lib = C.CDLL([a for a in sys.argv[1:] if not a.startswith("--")][0])
lib.on_drawing_create.restype = P
lib.on_drawing_create.argtypes = [C.c_int, P, P, P, P, C.c_double, C.c_double]
lib.on_drawing_destroy.argtypes, lib.on_drawing_counts.argtypes, lib.on_drawing_result.argtypes = [P], [P, P], [P] * 9
OUTLINE, HOLE, ENGRAVING, OPEN, CROSSING = range(5)
DOUBLE, MERGED, CLOSED, LOOSE_END, CROSS, BRANCH, PAPER = range(7)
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
        return arc(c, np.linalg.norm(start - c), math.atan2(*(start - c)[::-1]), math.atan2(*(start - c)[::-1]) + 2 * math.pi, tol)[2]
    (ax, ay), (bx, by), (cx, cy) = start, mid, end
    d = 2 * ((bx - ax) * (cy - ay) - (by - ay) * (cx - ax))
    u, v = (bx - ax) ** 2 + (by - ay) ** 2, (cx - ax) ** 2 + (cy - ay) ** 2
    c = np.array([ax + ((cy - ay) * u - (by - ay) * v) / d, ay + ((bx - ax) * v - (cx - ax) * u) / d])
    a, m, e = (math.atan2(*(p - c)[::-1]) for p in (start, mid, end))
    turn = 1 if d > 0 else -1
    return arc(c, np.linalg.norm(start - c), a, a + turn * ((turn * (e - a)) % (2 * math.pi)), tol)[2]


def run(pieces, tol=0.01, gap=0.1):
    i32 = lambda v: np.array([*v, 0], dtype=np.int32)
    a = [i32([p[0] for p in pieces]), i32([p[1] for p in pieces]), i32([len(p[2]) for p in pieces]), np.concatenate([p[2].reshape(-1) for p in pieces] + [np.zeros(1)])]
    h = lib.on_drawing_create(len(pieces), *[v.ctypes.data for v in a], tol, gap)
    if not h:
        return None
    n = i32([0] * 3)
    lib.on_drawing_counts(h, n.ctypes.data)
    c, p, m = (int(v) for v in n[:3])
    roles, outlines, sizes, kinds, sources, marks = (i32([0] * k) for k in (c, c, c, p, p, m))
    xy, places = np.zeros((p + 1, 3, 2)), np.zeros((m + 1, 2))
    lib.on_drawing_result(h, *[v.ctypes.data for v in (roles, outlines, sizes, kinds, sources, xy, marks, places)])
    lib.on_drawing_destroy(h)
    chains, at = [], 0
    for k in range(c):
        own = []
        for i in range(at, at + sizes[k]):
            own.append(pieces[sources[i]][2][::-1 if kinds[i] & 4 else 1] if kinds[i] < 8 else flat(kinds[i], *xy[i], tol))
            check("direction", np.allclose(own[-1][0], xy[i][0], atol=1e-6) and np.allclose(own[-1][-1], xy[i][2], atol=1e-6))
        chains.append((int(roles[k]), int(outlines[k]), np.vstack(own), list(kinds[at:at + sizes[k]] % 4)))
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
        v = [(w / 2 + w / 2 * math.cos(2 * math.pi * i / n) * rng.uniform(0.7, 1), h / 2 + h / 2 * math.sin(2 * math.pi * i / n) * rng.uniform(0.7, 1)) for i in range(n)]
    v = [np.array(p) + (x, y) for p in v]
    if kind == 3:                               # a slot with round ends
        r = h / 4
        a, b = np.array([x, y]), np.array([x + w, y])
        outline = [line(a + (0, -r), b + (0, -r)), arc(b, r, -math.pi / 2, math.pi / 2, tol), line(b + (0, r), a + (0, r)), arc(a, r, math.pi / 2, 3 * math.pi / 2, tol)]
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
            q = [middle + r * np.array(p) for p in ((-0.7, -0.7), (0.7, -0.7), (0.7, 0.7), (-0.7, 0.7))]
            loops.append([line(a, b) for a, b in zip(q, q[1:] + q[:1])])
    marks = [line(middle + room * np.array([-0.5, 0.8]), middle + room * np.array([0.5, 0.8]))] if rng.random() < 0.5 else []
    ring = lambda l: np.vstack([p[2][:-1] for p in l])
    return loops, marks, Polygon(ring(loops[0]), [ring(l) for l in loops[1:]])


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
                    p[2][1] += d / np.linalg.norm(d) * rng.uniform(0.2, 0.6) * gap * rng.choice((-1, 1))
                    closed += 1
                if rng.random() < 0.15:
                    pieces.append([p[0], -1, p[2][::rng.choice((-1, 1))].copy()])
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
    return [[p[0], -1, p[2][::rng.choice((-1, 1))].copy()] for p in pieces], polygons, engraved, closed, doubled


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
            check(name, False, f"{len(outlines)} outlines, not {len(polygons)}, roles {[c[0] for c in chains]}")
            continue
        for i, c in outlines.items():
            got = Polygon(c[2], [d[2] for d in chains if d[0] == HOLE and d[1] == i])
            best = min(polygons, key=lambda p: p.centroid.distance(got.centroid))
            off = max(best.boundary.hausdorff_distance(got.boundary), 0)
            check(name + ", outline", len(best.interiors) == len(got.interiors) and off < tol, f"off by {off}, holes {len(got.interiors)} of {len(best.interiors)}")
        check(name + ", engravings", sum(c[0] == ENGRAVING for c in chains) == engraved and not any(c[0] in (OPEN, CROSSING) for c in chains), [c[0] for c in chains])
        check(name + ", marks", count(marks, CLOSED) == closed and count(marks, DOUBLE) + count(marks, MERGED) == doubled, (closed, doubled, [m[0] for m in marks]))


def square(x, y, s):
    v = [(x, y), (x + s, y), (x + s, y + s), (x, y + s)]
    return [line(a, b) for a, b in zip(v, v[1:] + v[:1])]


def closed_curve(points, number):
    return [[0, number, np.array([a, b], float)] for a, b in zip(points, points[1:] + points[:1])]


def known_cases():
    roles = lambda c: sorted(x[0] for x in c)
    s = square(0, 0, 100)
    s[2][2][1] = (1, 100)
    c, m = run(s)
    check("a wide gap stays open", roles(c) == [OPEN] and count(m, LOOSE_END) == 2 and count(m, CLOSED) == 0, (roles(c), m))
    c, m = run(closed_curve([(0, 0), (100, 100), (100, 0), (0, 100)], 0))
    check("crossing itself", roles(c) == [CROSSING] and count(m, CROSS) == 1 and np.allclose(m[0][1], (50, 50)), (roles(c), m))
    c, m = run(square(0, 0, 100) + square(20, 20, 60) + square(40, 40, 20) + [line((5, 5), (5, 90)), line((25, 25), (30, 30))])
    check("a part in a hole", roles(c) == [OUTLINE, OUTLINE, HOLE, ENGRAVING, OPEN], roles(c))
    tiles = closed_curve([(0, 0), (100, 0), (100, 100), (0, 100)], 0) + closed_curve([(100, 0), (200, 0), (200, 100), (100, 100)], 1)
    c, m = run(tiles)
    check("closed tiles side by side", roles(c) == [OUTLINE] * 2 and not m, (roles(c), m))
    c, m = run(tiles + [line((100, 100), (100, 0))] + closed_curve([(100, 100), (0, 100), (0, 0), (100, 0)], 2))
    check("doubles of closed curves", roles(c) == [OUTLINE] * 2 and count(m, DOUBLE) == 2, (roles(c), m))
    c, m = run(square(0, 0, 100) + [line((0, 40), (100, 40))])
    check("a line across", roles(c) == [OUTLINE, ENGRAVING] and count(m, BRANCH) == 2 and abs(Polygon(c[0][2]).area - 1e4) < 1e-6, (roles(c), m))
    small = [line((100, 20), (150, 20)), line((150, 20), (150, 70)), line((150, 70), (100, 70))]
    c, m = run(square(0, 0, 100) + small)
    check("a part drawn onto another", roles(c) == [OUTLINE, ENGRAVING] and count(m, BRANCH) == 2 and abs(Polygon(c[0][2]).area - 12500) < 1e-6, (roles(c), m))
    c, m = run(square(0, 0, 100) + square(100, 100, 50))
    check("two parts that touch in a corner", roles(c) == [OUTLINE] * 2 and count(m, BRANCH) == 1, (roles(c), m))
    c, m = run([arc((0, 0), 50, 0, 4, 0.01), arc((0, 0), 50, 3, 2 * math.pi + 1, 0.01)])
    check("a circle of two arcs that overlap", roles(c) == [OUTLINE] and c[0][3] == [1] and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5, (roles(c), m))
    ring = lambda n, turn: [(50 * math.cos(turn + 2 * math.pi * i / n), 50 * math.sin(turn + 2 * math.pi * i / n)) for i in range(n)]
    loose = lambda v: [line(a, b) for a, b in zip(v, v[1:])]
    a, b = ring(300, 0), ring(700, 0.001)
    c, m = run(loose(a + a[:1]) + loose(b + b[:1]))
    check("a circle drawn twice with different corners", roles(c) == [OUTLINE] and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5, (roles(c), len(m)))
    mixed = loose(a + a[:1]) + loose(b + b[:1])
    random.Random(3).shuffle(mixed)
    c, m = run([p if k % 3 else [p[0], p[1], p[2][::-1].copy()] for k, p in enumerate(mixed)])
    check("the same in any order", roles(c) == [OUTLINE] and count(m, DOUBLE) < 10 and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5, (roles(c), len(m)))
    c, m = run(loose(a + a[:1]) + loose(b[50:200]))
    check("a part of a circle drawn twice", roles(c) == [OUTLINE] and abs(Polygon(c[0][2]).area - math.pi * 2500) < 5, (roles(c), len(m)))
    c, m = run([line((0, 0), (100, 0)), line((0, 0), (40, 0)), line((40.5, 0), (100, 0)), line((100, 0), (100, 100)), line((100, 100), (0, 100)), line((0, 100), (0, 0))])
    check("a line drawn twice, once with a gap", roles(c) == [OUTLINE] and abs(Polygon(c[0][2]).area - 1e4) < 1e-6, (roles(c), m))
    plate = [[1, 0, p[2]] for p in [arc((0, 0), 125, 0, 2 * math.pi, 0.01)]]
    plate[0][2][-1] = plate[0][2][0]
    c, m = run(plate + [arc((0, 0), 110, -math.pi / 2, math.pi / 2, 0.01), line((0, 110), (168, 110)), line((168, 110), (168, -110)), line((168, -110), (0, -110)), arc((60, 0), 10, 0, math.pi, 0.01), arc((60, 0), 10, math.pi, 2 * math.pi, 0.01)])
    check("a loop that reaches out of its part", roles(c) == [OUTLINE, HOLE, CROSSING] and count(m, CROSS) == 2 and [x[1] for x in c if x[0] == HOLE] == [[x[0] for x in c].index(OUTLINE)], (roles(c), m))
    hole = lambda x, y, r, number: [1, number, np.vstack([(q := arc((x, y), r, 0, 2 * math.pi, 0.01)[2])[:-1], q[:1]])]
    turn = [(100 + 40 * math.cos(k * math.pi / 3), 100 + 40 * math.sin(k * math.pi / 3)) for k in range(6)]
    c, m = run(square(0, 0, 200) + [hole(100, 100, 40, 4)] + [hole(x, y, 4, 5 + k) for k, (x, y) in enumerate(turn)] + [hole(100, 100, 10, 11)])
    check("drill holes on a circle", roles(c) == [OUTLINE] + [HOLE] * 7 + [ENGRAVING] and count(m, CROSS) == 12, (roles(c), m))
    c, m = run(square(0, 0, 100) + [line((50, 50), (50, 120))])
    ends = lambda role: sorted((round(x, 6), round(y, 6)) for v in c if v[0] == role for x, y in (v[2][0], v[2][-1]))
    check("an engraving that leaves its part", roles(c) == [OUTLINE, ENGRAVING, OPEN] and ends(ENGRAVING) == [(50, 50), (50, 100)] and ends(OPEN) == [(50, 100), (50, 120)]
          and count(m, CROSS) == 1 and not count(m, LOOSE_END), (roles(c), m))
    c, m = run([arc((0, 0), 50, 0, 3, 0.01), arc((0, 0), 50, 3, 2 * math.pi, 0.01), arc((40, 0), 30, math.pi / 2 - 0.3, 3 * math.pi / 2 + 0.3, 0.01)])
    far = [np.linalg.norm(v[2], axis=1).max() for v in c if v[0] == ENGRAVING]
    check("an arc that leaves its part twice", roles(c) == [OUTLINE, ENGRAVING, OPEN, OPEN] and max(far) < 50.02 and count(m, CROSS) == 2, (roles(c), far, m))
    c, m = run(square(0, 0, 100) + square(60, 40, 20) + [line((10, 50), (90, 50)), line((0, 20), (100, 20))])
    check("engravings that stay whole", roles(c) == [OUTLINE, HOLE, ENGRAVING, ENGRAVING] and not count(m, CROSS), (roles(c), m))
    plate = square(100, 100, 50) + [hole(125, 125, 5, 20)]
    c, m = run(square(0, 0, 300) + plate)
    check("a border of the paper", roles(c) == [OUTLINE, OUTLINE, HOLE] and [x[0] for x in m] == [PAPER], (roles(c), m))
    for name, more in (("a plate with holes", plate[:4]), ("a part beside the border", plate + square(400, 0, 50))):
        c, m = run(square(0, 0, 300) + more)
        check(name + " is no paper", not count(m, PAPER), (roles(c), m))
    c, m = run([hole(125, 125, 150, 21)] + plate)
    check("a round frame is no paper", not count(m, PAPER), (roles(c), m))
    check("nothing", run([]) == ([], []))
    check("a dot", run([line((0, 0), (0, 0))]) == ([], []))
    check("not a number", run([line((0, 0), (math.nan, 0))]) is None)
    many = [p for i in range(40) for k in range(25) for p in square(120 * i, 120 * k, 100)]
    import time
    start = time.perf_counter()
    c, m = run(many)
    took = time.perf_counter() - start
    check("1000 squares", len(c) == 1000 and not m and took < 3, (len(c), took))
    print(f"  1000 loose squares: {took:.2f} s")


known_cases()
random_drawings(random.Random(11))
print("drawings:", "all checks passed" if bad == 0 else f"{bad} failed")
sys.exit(1 if bad else 0)
