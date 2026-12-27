"""Parts and holes with many vertices: discs, rings and a sheet with a notch must nest exactly and within seconds.

    python round_parts_test.py path/to/nfp_nest.so

A circle arrives from the user interfaces with up to 256 chords. Fitting such parts into holes and onto sheets must
not cost the product of the two vertex counts: that made this job take minutes.
"""

import ctypes as C
import math
import sys
import time

from part_rotations_test import Params

CHORDS, LIMIT = 256, 60.0  # seconds; the job takes about one
RINGS, DISCS = 4, 14  # number of parts
RING, HOLE, DISC = 120.0, 82.0, 38.0  # radii
SHEET = [(0, 0), (900, 0), (900, 420), (520, 420), (450, 300), (380, 420), (0, 420)]
TOLERANCE = 1e-3


def circle(x, y, r):
    return [
        (x + r * math.cos(2 * math.pi * i / CHORDS), y + r * math.sin(2 * math.pi * i / CHORDS))
        for i in range(CHORDS)
    ]


def solve(lib, seed):
    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbl(v):
        return (C.c_double * max(1, len(v)))(*v)

    def size(rings):
        return ints([len(r) for r in rings])

    def xy(rings):
        return dbl([c for r in rings for p in r for c in p])

    outer = [circle(0, 0, RING)] * RINGS + [circle(0, 0, DISC)] * DISCS
    holes, n = [circle(0, 0, HOLE)] * RINGS, len(outer)
    p = Params(
        placementType=1,
        rotations=8,
        mutationRate=10,
        populationSize=10,
        seed=seed,
        curveTolerance=0,
        clipperScale=1e5,
        rotationLimit=360,
        useHoles=1,
        clipByRects=1,
        mode=1,
        generations=2,
        useParallel=1,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=1,
        stagnationGens=30,
    )
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([0] * n), ints([0] * n), C.c_int(), C.c_double()
    start = time.time()
    rc = lib.nfp_nest(
        n,
        size(outer),
        xy(outer),
        ints([1] * n),
        ints([0] * n),
        ints([1] * RINGS + [0] * DISCS),
        size(holes),
        xy(holes),
        2,
        size([SHEET] * 2),
        xy([SHEET] * 2),
        ints([0, 0]),
        ints([]),
        dbl([]),
        C.byref(p),
        tx,
        ty,
        ang,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    assert rc >= 0, rc

    # every part is drawn around the origin, so its translation is its centre
    return [(idx[k] < RINGS, sid[k], tx[k], ty[k]) for k in range(n)], time.time() - start


def to_edge(x, y, ring):
    best = math.inf

    for (ax, ay), (bx, by) in zip(ring, ring[1:] + ring[:1]):
        t = ((x - ax) * (bx - ax) + (y - ay) * (by - ay)) / ((bx - ax) ** 2 + (by - ay) ** 2)
        t = min(1.0, max(0.0, t))
        best = min(best, math.hypot(ax + t * (bx - ax) - x, ay + t * (by - ay) - y))

    return best


def worst_gap(parts):
    flat = math.cos(math.pi / CHORDS)  # a chord polygon lies between r * flat and r
    gap = math.inf

    for i, (ring, sheet, x, y) in enumerate(parts):
        gap = min(gap, to_edge(x, y, SHEET) - (RING if ring else DISC) * flat)

        for other, on, u, v in parts[:i]:
            if on != sheet:
                continue

            d, ra, rb = math.hypot(x - u, y - v), RING if ring else DISC, RING if other else DISC
            apart = d - (ra + rb) * flat

            if ring != other:
                apart = max(apart, HOLE - DISC * flat - d)

            gap = min(gap, apart)

    return gap


def main():
    lib, bad = C.CDLL(sys.argv[1]), 0

    for seed in (30, 7):
        parts, seconds = solve(lib, seed)
        left, gap = sum(s < 0 for _, s, _, _ in parts), worst_gap([p for p in parts if p[1] >= 0])
        inside = sum(
            not r and any(q and s == t and math.hypot(x - u, y - v) < HOLE for q, t, u, v in parts)
            for r, s, x, y in parts
        )
        ok = left == 0 and gap > -TOLERANCE and inside > 0 and seconds < LIMIT
        bad += not ok
        print(
            f"{'ok  ' if ok else 'FAIL'} seed {seed}: {left} parts left out, smallest gap {gap:.4f}, {inside} discs in holes, {seconds:.1f} s"
        )

    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
