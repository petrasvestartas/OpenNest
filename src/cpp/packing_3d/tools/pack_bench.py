"""Speed and equality check of nest_spectral on seeded meshes. Standard library only.

    python pack_bench.py LIB [--base OLD_LIB] [--quick] [--threads 1] [--repeat 1]

Prints the CPU seconds of every job. With --base every job runs through both libraries, and any difference in the
output (compared bit for bit) is a failure. A base from before the voxels covered the parts lets parts overlap: then only
the jobs with boxes of whole voxels must be the same. Every layout is also checked: placed parts stay inside the container.
"""

import argparse
import ctypes as C
import math
import random
import statistics
import sys
import time


class Params(C.Structure):
    _fields_ = [
        ("voxel_resolution", C.c_int),
        ("num_orientations", C.c_int),
        ("height_penalty", C.c_double),
        ("sort_by_volume", C.c_int),
        ("threads", C.c_int),
        ("clearance", C.c_double),
    ]


def prism(ring, height):
    """Closed prism over a star-shaped ring (fan triangulation from the first vertex)."""
    n = len(ring)
    v = [(x, y, z) for z in (0.0, height) for x, y in ring]
    t = [(0, i + 1, i) for i in range(1, n - 1)] + [(n, n + i, n + i + 1) for i in range(1, n - 1)]

    for i in range(n):
        j = (i + 1) % n
        t += [(i, j, n + j), (i, n + j, n + i)]

    return v, t


def box(a, b, c):
    return prism([(0, 0), (a, 0), (a, b), (0, b)], c)


def ell(a, b, t, c):
    return prism([(0, 0), (a, 0), (a, t), (t, t), (t, b), (0, b)], c)


def torus(r, s, n=24, m=12):
    v = [
        ((r + s * math.cos(q)) * math.cos(p), (r + s * math.cos(q)) * math.sin(p), s * math.sin(q))
        for p in (2 * math.pi * i / n for i in range(n))
        for q in (2 * math.pi * j / m for j in range(m))
    ]
    t = []

    for i in range(n):
        for j in range(m):
            a, b, c, d = (
                i * m + j,
                (i + 1) % n * m + j,
                (i + 1) % n * m + (j + 1) % m,
                i * m + (j + 1) % m,
            )
            t += [(a, b, c), (a, c, d)]

    return v, t


def mixed(rng, kinds):
    out = []

    for k in range(kinds):
        a, b, c = (rng.uniform(8, 28) for _ in range(3))
        out.append([box(a, b, c), ell(a + 8, b + 8, 6, c), torus(a / 2 + 4, 3)][k % 3])

    return out


def jobs(quick):
    """name, parts, copies of each, container, resolution, orientations, clearance"""
    rng = random.Random(3)
    few, many = mixed(rng, 6), mixed(rng, 15)
    whole = [box(16, 12, 10), box(10, 10, 20), box(24, 8, 8), box(14, 14, 14)]
    yield "whole voxels", whole, 6, (48, 40, 36), 48, 6, 0
    yield "whole voxels, clearance 2", whole, 3, (60, 48, 40), 30, 24, 2.0
    yield (
        "boxes, 6 turns",
        [box(16, 12, 10), box(10, 10, 20), box(24, 8, 8), box(14, 14, 14)],
        5,
        (60, 60, 60),
        40,
        6,
        0,
    )
    yield "mixed, no turns", few, 4, (100, 80, 70), 48, 1, 0
    yield "mixed, 24 turns", few, 2, (90, 80, 70), 32, 24, 0
    yield "mixed, clearance 2", few, 2, (100, 80, 70), 48, 4, 2.0

    if quick:
        return

    yield "mixed, resolution 64", many, 2, (110, 100, 90), 64, 6, 0
    yield "container too small", many, 4, (60, 50, 40), 48, 6, 0
    yield "large, resolution 96", few, 3, (120, 100, 90), 96, 6, 0


def solve(lib, parts, copies, container, res, turns, clearance, threads):
    n = len(parts) * copies

    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbls(v):
        return (C.c_double * max(1, len(v)))(*v)

    out = [dbls([0.0] * n) for _ in range(3)] + [dbls([0.0] * 9 * n)]
    cid, idx, used, gpu = ints([0] * n), ints([0] * n), C.c_int(), C.c_int()
    par = Params(res, turns, 1e8, 1, threads, clearance)
    args = [
        len(parts),
        ints([len(v) for v, _ in parts]),
        dbls([c for v, _ in parts for p in v for c in p]),
        ints([len(t) for _, t in parts]),
        ints([i for _, t in parts for f in t for i in f]),
        ints([copies] * len(parts)),
        *(C.c_double(c) for c in container),
        C.byref(par),
        *out,
        cid,
        idx,
        C.byref(used),
        C.byref(gpu),
    ]
    t = time.process_time()
    placed = lib.nest_spectral(*args)
    seconds = time.process_time() - t

    return seconds, placed, [list(o) for o in out] + [list(cid), list(idx)]


def outside(parts, container, res, result):
    """Largest distance by which a placed vertex leaves the container, in voxels."""
    tx, ty, tz, rot, cid, idx = result
    worst = 0.0

    for i, c in enumerate(cid):
        if c < 0:
            continue

        r = rot[9 * i : 9 * i + 9]

        for p in parts[idx[i]][0]:
            for d, move in enumerate((tx[i], ty[i], tz[i])):
                q = sum(r[3 * d + k] * p[k] for k in range(3)) + move
                worst = max(worst, -q, q - container[d])

    return worst * res / max(container)


def overlapping(lib):
    """Does the engine lay two boxes of 10.4 voxels into each other?"""
    _, placed, (tx, *_) = solve(lib, [box(10.4, 10.4, 10.4)], 2, (40, 11, 11), 40, 1, 0, 1)

    return placed == 2 and abs(tx[0] - tx[1]) < 10.4


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("lib")
    ap.add_argument("--base")
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--threads", type=int, default=1)
    ap.add_argument("--repeat", type=int, default=1)
    a = ap.parse_args()
    libs = [C.CDLL(p) for p in (a.lib, a.base) if p]
    old = a.base and overlapping(libs[1])
    bad = overlapping(libs[0])

    for name, parts, copies, container, res, turns, clearance in jobs(a.quick):
        rows = []

        for lib in libs:
            runs = [
                solve(lib, parts, copies, container, res, turns, clearance, a.threads)
                for _ in range(a.repeat)
            ]
            rows.append((statistics.median(r[0] for r in runs), runs[0][1], runs[0][2]))

        seconds, placed, result = rows[0]
        far = outside(parts, container, res, result)
        same = all(r[1:] == rows[0][1:] for r in rows)
        ok = placed > 0 and far <= 1e-3 and (same or old and not name.startswith("whole"))
        bad += not ok
        base = (
            f", base {rows[1][0]:.3f} s, {rows[1][0] / max(seconds, 1e-9):.1f} times, {rows[1][1]} placed{'' if same else ', other layout'}"
            if a.base
            else ""
        )
        print(
            f"{'ok  ' if ok else 'FAIL'} {name}: {placed} of {len(parts) * copies} placed, {seconds:.3f} s{base}",
            flush=True,
        )

    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
