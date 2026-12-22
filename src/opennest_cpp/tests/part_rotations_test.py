"""Per-part rotation limits (`part_rotations` of nfp_nest) must hold for every placed copy.

    python part_rotations_test.py path/to/nfp_nest.so

Rule: 0 = the solver's own setting; N > 0 = only multiples of 360/N degrees; 1 = never turned.
Covers a mixed nest (limited and free parts together), the rectangle fast path, and All Rotations on/off.
"""
import ctypes as C
import math
import sys

FIELDS = [(n, C.c_int if t == "i" else C.c_double) for n, t in (s.split(":") for s in (
    "placementType:i rotations:i mutationRate:i populationSize:i seed:i curveTolerance:d clipperScale:d spacing:d "
    "sheetSpacing:d rotationLimit:d useHoles:i exploreConcave:i clipByHull:i clipByRects:i simplify:i mode:i "
    "generations:i numSeeds:i useParallel:i timeBudgetSecs:d maxSheets:i edgeSamples:i compactionPasses:i "
    "tryAllRotations:i exactNfp:i stagnationGens:i exactVoids:i smartRotations:i rotationTiltDeg:d").split())]


class Params(C.Structure):
    _fields_ = FIELDS


assert C.sizeof(Params) == 152


def solve(lib, parts, rots, qty, rotations, seed, all_rot, sheet=(400, 300), sheets=6):
    ints = lambda v: (C.c_int * max(1, len(v)))(*v)
    dbl = lambda v: (C.c_double * max(1, len(v)))(*v)
    n = sum(qty)
    p = Params(placementType=1, rotations=rotations, mutationRate=10, populationSize=6, seed=seed, curveTolerance=0.72,
               clipperScale=1e5, rotationLimit=360, useHoles=1, clipByRects=1, mode=1, generations=4, useParallel=1,
               edgeSamples=-1, tryAllRotations=all_rot, exactNfp=1, stagnationGens=-1, smartRotations=1)
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([0] * n), ints([0] * n), C.c_int(), C.c_double()
    w, h = sheet
    rc = lib.nfp_nest(len(parts), ints([len(q) for q in parts]), dbl([c for q in parts for pt in q for c in pt]),
                      ints(qty), ints(rots), ints([0] * len(parts)), ints([]), dbl([]), sheets, ints([4] * sheets),
                      dbl([0, 0, w, 0, w, h, 0, h] * sheets), ints([0] * sheets), ints([]), dbl([]), C.byref(p),
                      tx, ty, ang, sid, idx, C.byref(ns), C.byref(fit))
    assert rc >= 0, rc
    return [(idx[k], ang[k] % 360.0) for k in range(n) if sid[k] >= 0]


def off_grid(angle, n):
    step = 360.0 / n
    r = angle % step
    return min(r, step - r) > 1e-2


L = [(0, 0), (60, 0), (60, 20), (20, 20), (20, 70), (0, 70)]
TRI = [(0, 0), (50, 8), (17, 45)]
RECT = [(0, 0), (90, 0), (90, 30), (0, 30)]
STRIP = [(0, 0), (130, 0), (130, 25), (0, 25)]


def main():
    lib = C.CDLL(sys.argv[1])
    bad = 0
    cases = [
        ("mixed nest: 4 / free, solver at 36", [L, TRI], [4, 0], [10, 10], 36, 0),
        ("mixed nest: 4 / free, solver at 36, All Rotations", [L, TRI], [4, 0], [6, 6], 36, 1),
        ("fixed / 2 / 4 / free, solver at 36", [L, TRI, L, TRI], [1, 2, 4, 0], [5, 5, 5, 5], 36, 0),
        ("18 with All Rotations", [L, TRI], [18, 18], [6, 6], 36, 1),
        ("36 with All Rotations", [L, TRI], [36, 0], [6, 6], 4, 1),
        ("rectangles: 2 (half turns only)", [RECT, STRIP], [2, 2], [14, 10], 4, 0),
        ("rectangles: 1 (fixed)", [RECT, STRIP], [1, 1], [14, 10], 4, 0),
        ("rectangles: 3", [RECT, STRIP], [3, 3], [14, 10], 4, 0),
        ("rectangles: 4 / fixed", [RECT, STRIP], [4, 1], [14, 10], 4, 0),
    ]
    for name, parts, rots, qty, solver, all_rot in cases:
        wrong, seen, free = 0, 0, set()
        for seed in (1, 2, 3):
            for i, a in solve(lib, parts, rots, qty, solver, seed, all_rot):
                seen += 1
                if rots[i] and off_grid(a, rots[i]):
                    wrong += 1
                elif not rots[i]:
                    free.add(round(a, 1))
        bad += wrong > 0
        extra = f", free parts used {len(free)} angles" if free else ""
        print(f"{'FAIL' if wrong else 'ok  '} {name}: {wrong} of {seen} placed parts at a forbidden angle{extra}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
