"""Tests of the box packing and the inscribed circle in the C++ core (part of the nfp_nest library).

    python core_test.py path/to/nfp_nest.so
"""
import ctypes as C
import math
import random
import sys

lib = C.CDLL(sys.argv[1])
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
    used = lib.on_pack_boxes(dbl(bin_), n, dbl([v for b in boxes for v in b]), tilt, 5, max_bins, where, out)
    return used, list(where), [tuple(out[6 * i:6 * i + 6]) for i in range(n)]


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
        if min(x, y, z) < -eps or x + w > bin_[0] + eps or y + h > bin_[1] + eps or z + d > bin_[2] + eps:
            return f"box {i} is outside"
        for j in range(i):
            if where[j] == where[i]:
                X, Y, Z, W, H, D = out[j]
                if min(x + w, X + W) - max(x, X) > eps and min(y + h, Y + H) - max(y, Y) > eps \
                        and min(z + d, Z + D) - max(z, Z) > eps:
                    return f"boxes {j} and {i} overlap"
    return ""


def circle(rings, scale=10.0):
    out = dbl([0.0] * 3)
    pts = [r + [r[0]] for r in rings]
    rc = lib.on_inscribed_circle(len(pts), (C.c_int * len(pts))(*[len(r) for r in pts]),
                                 dbl([c for r in pts for x, y in r for c in (x, y, 0.0)]), C.c_double(scale), out)
    return (rc, *out)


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
            room = all(p <= q for p, q in zip(sorted(b), sorted(bin_))) if tilt else \
                b[1] <= bin_[1] and sorted((b[0], b[2])) <= sorted((bin_[0], bin_[2])) \
                and max(b[0], b[2]) <= max(bin_[0], bin_[2]) and min(b[0], b[2]) <= min(bin_[0], bin_[2])
            if (k >= 0) != room:
                errors.append("a box was left out that fits, or the other way round")
    check(not any(errors), "120 random packings are valid and complete " + next((e for e in errors if e), ""))
    used, where, _ = pack([100, 100, 100], [[50, 50, 50]] * 8)
    check(used == 1 and where == [0] * 8, "8 half cubes fill one bin exactly")
    used, where, _ = pack([2400, 2000, 2400], [[600, 500, 600]] * 64)
    check(used == 1, "a full container of 11.5 m3 in mm")
    used, where, _ = pack([100, 100, 100], [[50, 50, 50], [10, 101, 10], [200, 5, 5], [20, 20, 20]])
    check(where == [0, -1, -1, 0], "boxes that do not fit are left out, the rest is packed")
    used, where, _ = pack([100, 100, 100], [[90, 90, 90]] * 3, max_bins=1)
    check(used == 1 and sorted(where) == [-1, -1, 0], "one bin only")
    check(pack([0.3, 0.2, 0.1], [[0.1, 0.1, 0.1]] * 6)[1] == [0] * 6, "sizes in metres")
    a, b = pack([90, 80, 70], [[13 + k, 20, 31 - k] for k in range(20)]), pack([90, 80, 70], [[13 + k, 20, 31 - k] for k in range(20)])
    check(a == b, "same input, same packing")
    check(pack([100, 100, 100], [[10, 0, 10], [50, 50, 50]])[1] == [0, 0], "a flat item is packed")
    check(pack([100, 0, 100], [[10, 10, 10]])[0] < 0, "a flat container is refused")

    worst = 0
    for size in (0.002, 0.5, 3.7, 100.3, 25000):
        for dx, dy in ((0, 0), (-7.3, 1234.56)):
            move = lambda pts: [(size * x + dx, size * y + dy) for x, y in pts]
            square = move([(0, 0), (1, 0), (1, 1), (0, 1)])
            triangle = move([(0, 0), (1, 0), (0, 1)])
            for pts, want in ((square, 0.5), (triangle, 1 - math.sqrt(0.5))):
                rc, x, y, r = circle([pts])
                worst = max(worst, abs(r / size - want) if rc == 0 else 9)
    check(worst < 0.0011, f"squares and triangles from 0.002 to 25000 units: worst radius error {worst:.5f} of the size")
    rc, x, y, r = circle([[(0, 0), (3, 0), (3, 1), (0, 1)], [(0.2, 0.2), (1.4, 0.2), (1.4, 0.8), (0.2, 0.8)]], 0)
    check(rc == 0 and abs(r - 0.5) < 0.002 and x > 1.8, "a hole is avoided, and tolerance 0 works")
    return bad > 0


sys.exit(main())
