"""Validity sweep in exact mode (spacing 0) on generated jobs; every layout is checked with shapely against
the outlines as given (pairwise overlap including part holes, sheet bounds, sheet holes).

    python exact_mode_sweep.py nfp_nest.so N_INSTANCES SEEDS [FAMILY] [simplified]   (one thread: NFP_THREADS=1)

With `simplified` as the last argument the solve uses NfpOptions::simplifiedSearch (through NFP_X_SIMPLIFIEDSEARCH).

FAMILY grid (default): grid-aligned rectangles, trapezoids, triangles, L and U shapes at quarter turns. Equal
edge lengths and flush fits exposed the deep-overlap NFP defect (111 of 300 runs overlapped before the fix).
FAMILY curved: open rings, bars, discs, rings with a hole, many-point blobs, combs, on a sheet that has holes
in every second job, at 4 or 8 rotations.
FAMILY rings: a few C rings with 6 to 60 points per arc and bars, several copies of each, 4 rotations. Coarse
rings are cut into few large convex pieces whose pair sums enclose holes: this family detects a wrong union
of the convex pair sums (the flat levelled union gave overlaps here), which grid and curved did not.
"""

import ctypes as C
import json
import math
import random
import sys

from shapely import affinity
from shapely.geometry import Polygon

F = (
    "placementType:i rotations:i mutationRate:i populationSize:i seed:i curveTolerance:d clipperScale:d spacing:d "
    "sheetSpacing:d rotationLimit:d useHoles:i exploreConcave:i clipByHull:i clipByRects:i simplify:i mode:i "
    "generations:i numSeeds:i useParallel:i timeBudgetSecs:d maxSheets:i edgeSamples:i compactionPasses:i "
    "tryAllRotations:i exactNfp:i stagnationGens:i exactVoids:i smartRotations:i rotationTiltDeg:d"
).split()


class P(C.Structure):
    _fields_ = [(n, C.c_int if t == "i" else C.c_double) for n, t in (s.split(":") for s in F)]


def arc(r, a0, a1, n, cx=0.0, cy=0.0):
    return [
        (cx + r * math.cos(a0 + (a1 - a0) * k / n), cy + r * math.sin(a0 + (a1 - a0) * k / n))
        for k in range(n + 1)
    ]


def grid_job(rng):
    u = rng.choice([10.0, 26.31315815786842, 7.3])
    parts = []

    for _ in range(rng.randint(10, 18)):
        k = rng.random()
        w, h = rng.randint(2, 9), rng.randint(2, 9)

        if k < 0.35:
            p = [(0, 0), (w, 0), (w, h), (0, h)]
        elif k < 0.55:
            a = rng.randint(1, h - 1)
            p = [(0, 0), (w, a), (w, h), (0, h)]
        elif k < 0.7:
            p = [(0, 0), (w, 0), (rng.randint(0, w), h)]
        elif k < 0.85:
            a, b = rng.randint(1, w - 1), rng.randint(1, h - 1)
            p = [(0, 0), (w, 0), (w, b), (a, b), (a, h), (0, h)]
        else:
            a = rng.randint(1, max(1, w // 2))
            b = rng.randint(1, h - 1)
            p = (
                [(0, 0), (w, 0), (w, h), (w - a, h), (w - a, b), (a, b), (a, h), (0, h)]
                if w - a > a
                else [(0, 0), (w, 0), (w, h), (0, h)]
            )

        parts.append(([(x * u, y * u) for x, y in p], []))

    return parts, (400 * u, 24 * u), [], 4


def curved_job(rng):
    parts = []

    for _ in range(rng.randint(8, 14)):
        k = rng.random()
        r = rng.choice([20.0, 30.0, 45.0, 60.0])

        if k < 0.25:  # open ring
            gap = rng.uniform(0.2, 1.2)
            n = rng.choice([12, 24, 40])
            ri = r * rng.uniform(0.45, 0.75)
            parts.append(
                (arc(r, gap, 2 * math.pi - gap, n) + arc(ri, 2 * math.pi - gap, gap, n), [])
            )
        elif k < 0.4:  # bar
            parts.append(
                (
                    [
                        (0, 0),
                        (r * rng.choice([2, 3, 4]), 0),
                        (r * rng.choice([2, 3, 4]), r / 2),
                        (0, r / 2),
                    ][:2]
                    + [(r * 3, r / 2), (0, r / 2)],
                    [],
                )
            )
        elif k < 0.55:  # disc
            parts.append((arc(r * 0.4, 0, 2 * math.pi, rng.choice([16, 32, 64]))[:-1], []))
        elif k < 0.7:  # ring with a hole
            parts.append(
                (
                    arc(r, 0, 2 * math.pi, 48)[:-1],
                    [list(reversed(arc(r * 0.7, 0, 2 * math.pi, 32)[:-1]))],
                )
            )
        elif k < 0.85:  # blob
            n = rng.choice([60, 120])
            lobes = rng.choice([3, 4, 5])
            d = rng.uniform(0.15, 0.3)
            parts.append(
                (
                    [
                        (
                            r
                            * (1 + d * math.cos(lobes * 2 * math.pi * i / n))
                            * math.cos(2 * math.pi * i / n),
                            r
                            * (1 + d * math.cos(lobes * 2 * math.pi * i / n))
                            * math.sin(2 * math.pi * i / n),
                        )
                        for i in range(n)
                    ],
                    [],
                )
            )
        else:  # comb
            t = rng.randint(2, 4)
            p = [(0, 0)]

            for i in range(t):
                p += (
                    [(i * 20 + 10, 0), (i * 20 + 10, r), (i * 20 + 20, r), (i * 20 + 20, 0)]
                    if i
                    else [(10, 0)]
                )

            p = (
                [(0, -15), (t * 20, -15), (t * 20, 0)]
                + [
                    q
                    for i in reversed(range(t))
                    for q in [(i * 20 + 20, r), (i * 20 + 10, r), (i * 20 + 10, 0)]
                ][1:]
                + [(0, 0)]
            )
            g = Polygon(p)
            parts.append(
                (p, []) if g.is_valid and g.area > 0 else ([(0, 0), (40, 0), (40, 15), (0, 15)], [])
            )

    holes = (
        [
            [(300, 150), (300, 250), (380, 250), (380, 150)],
            list(reversed(arc(40, 0, 2 * math.pi, 24, 700, 200)[:-1])),
        ]
        if rng.random() < 0.5
        else []
    )

    return parts, (1400, 400), holes, rng.choice([4, 8])


def rings_job(rng):
    r = rng.choice([60.0, 80.0, 100.0])
    ri = r * rng.uniform(0.5, 0.7)
    gap = rng.uniform(0.25, 0.6)
    n = rng.choice([6, 8, 12, 20, 40, 60])
    ring = arc(r, gap, 2 * math.pi - gap, n) + arc(ri, 2 * math.pi - gap, gap, n)
    w = r * rng.choice([1.0, 1.5])
    h = r * rng.choice([0.2, 0.3])
    parts = [(ring, [])] * 5 + [([(0, 0), (w, 0), (w, h), (0, h)], [])] * rng.randint(3, 6)

    return parts, (6 * r, 4 * r), [], 4  # tight: the rings have to interlock or take bars inside


def main():
    lib = C.CDLL(sys.argv[1])
    n_inst = int(sys.argv[2])
    seeds = [int(s) for s in sys.argv[3].split(",")]
    family = sys.argv[4] if len(sys.argv) > 4 else "grid"

    if "simplified" in sys.argv[5:]:
        import os

        os.environ["NFP_X_SIMPLIFIEDSEARCH"] = "1"

    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbl(v):
        return (C.c_double * max(1, len(v)))(*v)

    runs = bad = 0
    badlist = []
    in_holes = 0

    for inst in range(n_inst):
        rng = random.Random({"grid": 1000, "curved": 5000, "rings": 9000}[family] + inst)
        parts, (L, H), sheet_holes, rots = {
            "grid": grid_job,
            "curved": curved_job,
            "rings": rings_job,
        }[family](rng)
        # copies of one part (the same object in the list) go in as one part with a quantity, as
        # callers do
        uniq, qty = [], []

        for q in parts:
            if uniq and uniq[-1] is q:
                qty[-1] += 1
            else:
                uniq.append(q)
                qty.append(1)

        n = len(parts)
        unit = (L * H) ** 0.5
        nsheets = 1 if family == "grid" else 3

        for seed in seeds:
            p = P(
                placementType=1,
                rotations=rots,
                mutationRate=10,
                populationSize=6 if family == "curved" else 10,
                seed=seed,
                curveTolerance=0.72,
                clipperScale=1e5,
                rotationLimit=360,
                useHoles=1,
                clipByRects=1,
                mode=1,
                generations=2 if family == "curved" else 3,
                edgeSamples=-1,
                compactionPasses=-1 if inst % 2 else 0,
                tryAllRotations=1,
                exactNfp=1,
                stagnationGens=-1,
                useParallel=inst % 3 == 0,
            )
            tx, ty, ang = dbl([0.0] * n), dbl([0.0] * n), dbl([0.0] * n)
            sid, idx, ns, fit = ints([-1] * n), ints([0] * n), C.c_int(), C.c_double()
            hole_counts = [len(h) for _, h in uniq]
            rc = lib.nfp_nest(
                len(uniq),
                ints([len(q) for q, _ in uniq]),
                dbl([c for q, _ in uniq for pt in q for c in pt]),
                ints(qty),
                ints([0] * len(uniq)),
                ints(hole_counts),
                ints([len(h) for _, hs in uniq for h in hs]),
                dbl([c for _, hs in uniq for h in hs for pt in h for c in pt]),
                nsheets,
                ints([4] * nsheets),
                dbl([0, 0, L, 0, L, H, 0, H] * nsheets),
                ints([len(sheet_holes)] * nsheets),
                ints([len(h) for h in sheet_holes] * nsheets),
                dbl([c for h in sheet_holes for pt in h for c in pt] * nsheets),
                C.byref(p),
                tx,
                ty,
                ang,
                sid,
                idx,
                C.byref(ns),
                C.byref(fit),
            )
            placed = [
                (
                    sid[i],
                    affinity.translate(
                        affinity.rotate(Polygon(parts[i][0], parts[i][1]), ang[i], origin=(0, 0)),
                        tx[i],
                        ty[i],
                    ),
                )
                for i in range(n)
                if sid[i] >= 0
            ]
            tol = 1e-6 * unit * unit
            worst = max(
                (
                    placed[a][1].intersection(placed[b][1]).area
                    for a in range(len(placed))
                    for b in range(a + 1, len(placed))
                    if placed[a][0] == placed[b][0]
                ),
                default=0,
            )
            out = any(
                q.bounds[0] < -1e-4 * unit
                or q.bounds[1] < -1e-4 * unit
                or q.bounds[2] > L + 1e-4 * unit
                or q.bounds[3] > H + 1e-4 * unit
                for _, q in placed
            )
            in_sheet_hole = any(
                q.intersection(Polygon(h)).area > tol for _, q in placed for h in sheet_holes
            )
            in_holes += sum(
                1
                for a in range(len(placed))
                for b in range(len(placed))
                if a != b
                and placed[a][0] == placed[b][0]
                and placed[b][1].interiors
                and Polygon(placed[b][1].exterior).contains(placed[a][1])
            )
            runs += 1

            if worst > tol or out or in_sheet_hole or rc < 0:
                bad += 1
                badlist.append((inst, seed, round(worst, 2), out, in_sheet_hole, rc, n))

    print(
        json.dumps(
            {
                "lib": sys.argv[1],
                "family": family + (" simplified" if "simplified" in sys.argv[5:] else ""),
                "runs": runs,
                "invalid": bad,
                "parts_nested_in_part_holes": in_holes,
                "cases": badlist[:40],
            }
        )
    )

    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
