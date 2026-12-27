"""Exact outlines, non-exact mode and simplified search with an exact final pass, on the same jobs and seeds.

    python simplify_bench.py NEW_LIB [--old OLD_LIB] [--seeds 1,2,3] [--generations 3]

Columns: seconds, placed / required, sheets, overlapping pairs measured on the ORIGINAL outlines (shapely).
Modes: exact (exactNfp = 1), nonexact (exactNfp = 0), simplified (exactNfp = 1 + NFP_X_SIMPLIFIEDSEARCH = 1).
Each solve runs in its own process (one thread: NFP_THREADS=1).
"""

import argparse
import ctypes as C
import json
import math
import os
import subprocess
import sys
import time

F = (
    "placementType:i rotations:i mutationRate:i populationSize:i seed:i curveTolerance:d clipperScale:d spacing:d "
    "sheetSpacing:d rotationLimit:d useHoles:i exploreConcave:i clipByHull:i clipByRects:i simplify:i mode:i "
    "generations:i numSeeds:i useParallel:i timeBudgetSecs:d maxSheets:i edgeSamples:i compactionPasses:i "
    "tryAllRotations:i exactNfp:i stagnationGens:i exactVoids:i smartRotations:i rotationTiltDeg:d"
).split()


class P(C.Structure):
    _fields_ = [(n, C.c_int if t == "i" else C.c_double) for n, t in (s.split(":") for s in F)]


def arc(cx, cy, r, a0, a1, n):
    return [
        (cx + r * math.cos(a0 + (a1 - a0) * k / n), cy + r * math.sin(a0 + (a1 - a0) * k / n))
        for k in range(n + 1)
    ]


def c_ring(r_out, r_in, n):
    return arc(0, 0, r_out, 0.35, 2 * math.pi - 0.35, n) + arc(
        0, 0, r_in, 2 * math.pi - 0.35, 0.35, n
    )


def ell(w, h, t):
    return [(0, 0), (w, 0), (w, t), (t, t), (t, h), (0, h)]


def blob(n, r, lobes, depth):
    return [
        (
            (r * (1 + depth * math.cos(lobes * 2 * math.pi * k / n)))
            * math.cos(2 * math.pi * k / n),
            (r * (1 + depth * math.cos(lobes * 2 * math.pi * k / n)))
            * math.sin(2 * math.pi * k / n),
        )
        for k in range(n)
    ]


def notched(s):
    return [
        (0, 0),
        (40 * s, 0),
        (40 * s, 30 * s),
        (60 * s, 30 * s),
        (60 * s, 0),
        (100 * s, 0),
        (100 * s, 60 * s),
        (0, 60 * s),
    ]


def jobs():
    yield (
        "rings122+bars",
        [(c_ring(100, 60, 60), 5), ([(0, 0), (150, 0), (150, 30), (0, 30)], 5)],
        (600, 400),
    )
    yield "L 6x7 on 30x20", [(ell(6, 7, 2), 40)], (30, 20)
    yield "L 60x70 on 300x200", [(ell(60, 70, 20), 40)], (300, 200)
    yield "blobs 240 pts", [(blob(240, 60, 5, 0.25), 8), (blob(160, 35, 3, 0.3), 10)], (700, 500)
    yield "notched + keys", [(notched(1), 8), ([(0, 0), (18, 0), (18, 28), (0, 28)], 8)], (320, 260)
    yield (
        "notched + keys, metres",
        [(notched(0.001), 8), ([(0, 0), (0.018, 0), (0.018, 0.028), (0, 0.028)], 8)],
        (0.32, 0.26),
    )
    yield (
        "discs 96 pts",
        [
            (arc(0, 0, 40, 0, 2 * math.pi, 96)[:-1], 14),
            (arc(0, 0, 22, 0, 2 * math.pi, 64)[:-1], 14),
        ],
        (400, 300),
    )


def solve(lib_path, parts, sheet, exact, seed, generations):
    lib = C.CDLL(lib_path)

    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbl(v):
        return (C.c_double * max(1, len(v)))(*v)

    n = sum(q for _, q in parts)
    sheets = n
    w, h = sheet
    p = P(
        placementType=1,
        rotations=4,
        mutationRate=10,
        populationSize=10,
        seed=seed,
        curveTolerance=0.72,
        clipperScale=1e5 if w > 5 else 1e8,
        rotationLimit=360,
        useHoles=1,
        clipByRects=1,
        mode=1,
        generations=generations,
        useParallel=1,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=exact,
        stagnationGens=-1,
        smartRotations=0,
    )
    tx, ty, ang = dbl([0.0] * n), dbl([0.0] * n), dbl([0.0] * n)
    sid, idx, ns, fit = ints([-1] * n), ints([0] * n), C.c_int(), C.c_double()
    t0 = time.perf_counter()
    lib.nfp_nest(
        len(parts),
        ints([len(q) for q, _ in parts]),
        dbl([c for q, _ in parts for pt in q for c in pt]),
        ints([q for _, q in parts]),
        ints([0] * len(parts)),
        ints([0] * len(parts)),
        None,
        None,
        sheets,
        ints([4] * sheets),
        dbl([0, 0, w, 0, w, h, 0, h] * sheets),
        ints([0] * sheets),
        None,
        None,
        C.byref(p),
        tx,
        ty,
        ang,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    secs = time.perf_counter() - t0
    from shapely import affinity
    from shapely.geometry import Polygon

    placed = []
    i = 0

    for q, k in parts:
        for _ in range(k):
            if sid[i] >= 0:
                placed.append(
                    (
                        sid[i],
                        affinity.translate(
                            affinity.rotate(Polygon(q), ang[i], origin=(0, 0)), tx[i], ty[i]
                        ),
                    )
                )

            i += 1

    scale = w * h
    overlaps = sum(
        1
        for a in range(len(placed))
        for b in range(a + 1, len(placed))
        if placed[a][0] == placed[b][0]
        and placed[a][1].intersection(placed[b][1]).area > 1e-7 * scale
    )
    outside = sum(
        1
        for _, g in placed
        if g.bounds[0] < -1e-4 * w
        or g.bounds[1] < -1e-4 * h
        or g.bounds[2] > w * (1 + 1e-4)
        or g.bounds[3] > h * (1 + 1e-4)
    )

    return {
        "secs": round(secs, 2),
        "placed": len(placed),
        "required": n,
        "sheets": len({s for s, _ in placed}),
        "overlaps": overlaps,
        "outside": outside,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("lib")
    ap.add_argument("--old")
    ap.add_argument("--seeds", default="1,2,3")
    ap.add_argument("--generations", type=int, default=3)
    ap.add_argument("--one")
    ap.add_argument("--only")
    a = ap.parse_args()

    if a.one:
        name, mode, lib, seed = json.loads(a.one)
        job = next(j for j in jobs() if j[0] == name)
        print(
            json.dumps(
                solve(lib, job[1], job[2], 0 if mode == "nonexact" else 1, seed, a.generations)
            )
        )

        return

    variants = [("exact", a.lib), ("nonexact", a.lib), ("simplified", a.lib)]

    if a.old:
        variants = [("exact (old)", a.old), ("nonexact (old)", a.old)] + variants

    print(
        "| job | mode | seconds | placed | sheets | overlaps | outside |\n|---|---|---|---|---|---|---|"
    )

    for name, parts, sheet in jobs():
        if a.only and a.only not in name:
            continue

        for label, lib in variants:
            mode = label.split()[0]
            rows = []

            for seed in [int(s) for s in a.seeds.split(",")]:
                env = dict(os.environ, NFP_THREADS="1")

                if mode == "simplified":
                    env["NFP_X_SIMPLIFIEDSEARCH"] = "1"

                try:
                    out = subprocess.run(
                        [
                            sys.executable,
                            __file__,
                            lib,
                            "--generations",
                            str(a.generations),
                            "--one",
                            json.dumps([name, mode, lib, seed]),
                        ],
                        env=env,
                        capture_output=True,
                        text=True,
                        timeout=900,
                    )
                    rows.append(json.loads(out.stdout.strip().splitlines()[-1]))
                except Exception as e:
                    rows.append(
                        {
                            "secs": float("nan"),
                            "placed": 0,
                            "required": sum(q for _, q in parts),
                            "sheets": 0,
                            "overlaps": -1,
                            "outside": -1,
                            "error": str(e)[:60],
                        }
                    )

            def col(k):
                return " / ".join(str(r[k]) for r in rows)

            print(
                f"| {name} | {label} | {col('secs')} | {col('placed')} of {rows[0]['required']} | {col('sheets')} | {col('overlaps')} | {col('outside')} |",
                flush=True,
            )


if __name__ == "__main__":
    main()
