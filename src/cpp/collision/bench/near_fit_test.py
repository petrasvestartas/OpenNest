"""Tests of OpenNestCollision on jobs that nearly fit one sheet, and of the same layout with any number of threads.

    python near_fit_test.py path/to/nest_physics.so [--quick]

A square is cut into slanted pieces, which are then packed into a larger square. The search must go on from its best
layout until they are on one sheet, instead of opening a second one. The layout must not depend on the number of threads.
Parts that lie on one sheet at once get the rounds that are left, for a larger rest.
"""

import ctypes as C
import json
import math
import os
import random
import subprocess
import sys
import threading
import time

from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import split

sys.path.append(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "core", "tests")
)
from fair_time import load  # noqa: E402

SIZE, PIECES, FILL = 100.0, 14, 0.80


class Params(C.Structure):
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


def pieces(number):
    rng, cut = random.Random(number), [box(0, 0, SIZE, SIZE)]

    while len(cut) < PIECES:
        cut.sort(key=lambda p: -p.area)
        part = cut.pop(0)
        at, a = part.representative_point(), rng.uniform(0, math.pi)
        dx, dy = 3 * SIZE * math.cos(a), 3 * SIZE * math.sin(a)
        cut += split(part, LineString([(at.x - dx, at.y - dy), (at.x + dx, at.y + dy)])).geoms

    scale = math.sqrt(FILL)

    return [[(x * scale, y * scale) for x, y in p.exterior.coords[:-1]] for p in cut]


def nest(lib, parts, seed, iterations, seconds=0.0):
    """(sheets, largest overlap as a share of a part, farthest distance beyond the sheet, poses)"""

    def array(kind, values):
        return (kind * len(values))(*values)

    n, sheets = len(parts), 3
    tx, ty, angle = ((C.c_double * n)() for _ in range(3))
    sheet, used = (C.c_int * n)(), C.c_int()
    params = Params(
        3600, 0, 0, seed, seconds, iterations, 0 if seconds else 1, sheets, 1, 1, 16, 1, 0, 0
    )
    code = lib.np_nest(
        n,
        array(C.c_int, [len(p) for p in parts]),
        array(C.c_double, [v for p in parts for q in p for v in q]),
        None,
        sheets,
        array(C.c_int, [4] * sheets),
        array(C.c_double, [0, 0, SIZE, 0, SIZE, SIZE, 0, SIZE] * sheets),
        None,
        None,
        None,
        None,
        None,
        None,
        C.byref(params),
        tx,
        ty,
        angle,
        sheet,
        C.byref(used),
    )
    placed = [
        affinity.translate(affinity.rotate(Polygon(p), a, origin=(0, 0), use_radians=True), x, y)
        for p, a, x, y in zip(parts, angle, tx, ty)
    ]
    overlap = max(
        (
            a.intersection(b).area / min(a.area, b.area)
            for i, a in enumerate(placed)
            for j, b in enumerate(placed[:i])
            if sheet[i] == sheet[j]
        ),
        default=0.0,
    )
    outside = max(max(-b[0], -b[1], b[2] - SIZE, b[3] - SIZE) for b in (p.bounds for p in placed))

    if code or min(sheet) < 0:
        raise RuntimeError(f"code {code}, sheets {list(sheet)}")

    return used.value, overlap, outside, [v for pose in zip(sheet, tx, ty, angle) for v in pose]


def lengths(lib):
    """What a layout of small pieces takes of the length of its sheet, and the rounds it had."""
    lib.np_progress.restype = C.c_longlong
    found = []

    for k in range(4):
        small = [[(x / 2, y / 2) for x, y in p] for p in pieces(k)]
        sheets, _, _, poses = nest(lib, small, 1, 1000)
        placed = [
            affinity.rotate(Polygon(p), a, origin=(0, 0), use_radians=True).bounds[2] + x
            for p, (_, x, _, a) in zip(small, zip(*[iter(poses)] * 4))
        ]
        found.append((sheets, max(placed), lib.np_progress()))

    return found


def rings_in_rings(lib, seed):
    """Three rings of falling size and a disc, twice each. Returns (how many of the smaller ones lie in a hole, largest overlap)."""

    def array(kind, values):
        return (kind * len(values))(*values)

    def circle(r, turn=1):
        return [
            (r * math.cos(turn * 2 * math.pi * k / 48), r * math.sin(turn * 2 * math.pi * k / 48))
            for k in range(48)
        ]

    kinds = [(140, 115), (108, 80), (74, 48), (20, None)] * 2
    outer, holes = [circle(a) for a, _ in kinds], [circle(b, -1) for _, b in kinds if b]
    n, flat = (
        len(kinds),
        lambda rings: array(C.c_double, [v for ring in rings for q in ring for v in q]),
    )
    tx, ty, angle = ((C.c_double * n)() for _ in range(3))
    sheet, used = (C.c_int * n)(), C.c_int()
    params = Params(3600, 0, 0, seed, 0.0, 500, 1, 2, 1, 1, 16, 1, 0, 0)
    code = lib.np_nest(
        n,
        array(C.c_int, [48] * n),
        flat(outer),
        None,
        2,
        array(C.c_int, [4] * 2),
        array(C.c_double, [0, 0, 900, 0, 900, 600, 0, 600] * 2),
        None,
        None,
        None,
        array(C.c_int, [int(b is not None) for _, b in kinds]),
        array(C.c_int, [48] * len(holes)),
        flat(holes),
        C.byref(params),
        tx,
        ty,
        angle,
        sheet,
        C.byref(used),
    )

    if code or min(sheet) < 0:
        raise RuntimeError(f"code {code}, sheets {list(sheet)}")

    def lay(ring, k):
        return affinity.translate(
            affinity.rotate(Polygon(ring), angle[k], origin=(0, 0), use_radians=True), tx[k], ty[k]
        )

    full = [lay(outer[k], k) for k in range(n)]
    hole = [lay(circle(b), k) if b else None for k, (_, b) in enumerate(kinds)]
    solid = [f.difference(h) if h else f for f, h in zip(full, hole)]
    inside = sum(
        any(h and sheet[i] == sheet[k] and h.buffer(1e-3).covers(f) for i, h in enumerate(hole))
        for k, f in enumerate(full)
    )

    return inside, max(
        solid[i].intersection(solid[k]).area
        for k in range(n)
        for i in range(k)
        if sheet[i] == sheet[k]
    )


def main():
    lib = C.CDLL(sys.argv[1])

    if "--lengths" in sys.argv:
        print(json.dumps(lengths(lib)))
        return 0

    if "--poses" in sys.argv:
        print(nest(lib, pieces(0), 1, 500)[3])
        return 0

    jobs = 4 if "--quick" in sys.argv else 12
    runs = [nest(lib, pieces(k), 1, 500) for k in range(jobs)]
    one = sum(r[0] == 1 for r in runs)
    results = [
        (f"{one} of {jobs} jobs that nearly fit are on one sheet", one >= 0.75 * jobs),
        ("no part overlaps another", max(r[1] for r in runs) < 1e-6),
        ("no part is outside its sheet", max(r[2] for r in runs) < 2.1e-3),
    ]
    rings = [rings_in_rings(lib, seed) for seed in (1, 2, 3)]
    results.append(
        (
            f"rings in rings: {[r[0] for r in rings]} of 6 smaller parts lie in holes",
            all(r[0] == 6 and r[1] < 0.5 for r in rings),
        )
    )
    hard = [
        [(x * 1.08, y * 1.08) for x, y in p] for p in pieces(1)
    ]  # 93 % full: the search runs to its limits
    lib.np_progress.restype = C.c_longlong
    nest(lib, hard, 1, 500)
    results.append(
        (
            f"{lib.np_progress()} rounds of 500 iterations, two sheets included",
            lib.np_progress() <= 750,
        )
    )
    begin = time.time()
    nest(lib, hard, 1, 0, seconds=3.0)
    took = time.time() - begin
    results.append((f"a limit of 3 s ends after {took:.1f} s", took < 3 + 2 * load()))
    stop = threading.Timer(1.0, lib.np_cancel)
    begin = time.time()
    stop.start()
    nest(lib, hard, 1, 10_000_000)
    took = time.time() - begin
    results.append((f"Stop after 1 s ends after {took:.1f} s", took < 1 + 3 * load()))
    poses = [
        subprocess.run(
            [sys.executable, "-B", __file__, sys.argv[1], "--poses"],
            capture_output=True,
            text=True,
            check=True,
            env={**os.environ, "NP_THREADS": threads},
        ).stdout
        for threads in ("1", "5")
    ]
    results.append(("one thread and five give the same layout", poses[0] == poses[1]))
    once, on = (
        json.loads(
            subprocess.run(
                [sys.executable, "-B", __file__, sys.argv[1], "--lengths"],
                capture_output=True,
                text=True,
                check=True,
                env={**os.environ, "NP_ALL_PASSES": v},
            ).stdout
        )
        for v in ("0", "1")
    )
    before, after = (sum(length for _, length, _ in runs) / len(runs) for runs in (once, on))
    results.append(
        (
            f"small parts take {before:.1f} of the sheet after one pass, {after:.1f} after all",
            after < before - 0.5 and all(r[0] == 1 for r in once + on),
        )
    )
    results.append(
        (f"at most {max(r[2] for r in on)} rounds of 1000 for it", max(r[2] for r in on) <= 700)
    )

    for name, ok in results:
        print("ok  " if ok else "FAIL", name)

    return 0 if all(ok for _, ok in results) else 1


if __name__ == "__main__":
    sys.exit(main())
