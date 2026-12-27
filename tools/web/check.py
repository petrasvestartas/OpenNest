#!/usr/bin/env python3
"""Compares the solvers of the documentation (docs/javascripts/wasm) with the native engines.

    pip install shapely numpy
    python tools/run_tests.py --only core         # builds the native engines into build/tests
    python tools/web/check.py [--libs build/tests] [--jobs 20]

For every job, solver and seed: no overlap, the gap kept, everything inside its sheet, no two copies missing or twice.
OpenNest2 and OpenNestCollision work a fixed number of steps, so their layouts are compared with the native ones;
OpenNestConstructive works for a time, so only the outcome is. The native engines run with the settings of the Grasshopper
components, Collision with one worker (NP_WORKERS=1) because a browser gives it one.
"""

import argparse
import ctypes as C
import json
import math
import os
import random
import subprocess
import sys
import time
from pathlib import Path

from shapely import affinity
from shapely.geometry import Polygon

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent


class Nfp(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in "struct_size rotations placement seed mutation population generations attempts all_rotations exact_nfp use_holes simplify input_order tidy".split()
    ] + [(n, C.c_double) for n in ("spacing", "curve_tolerance", "rotation_limit")]


class Tidy(C.Structure):
    _fields_ = [(n, C.c_int) for n in "struct_size passes pairs reserved".split()] + [
        (n, C.c_double) for n in "gap edge_gap tolerance work".split()
    ]


class At(C.Structure):
    _fields_ = [(n, C.c_double) for n in "a b c d x y z".split()]


class Flat(C.Structure):
    _fields_ = [("part_count", C.c_int), ("sheet_count", C.c_int)] + [
        (n, C.c_void_p) for n in "ps pxy pr ss sxy shc shs shxy phc phs phxy".split()
    ]


class Np(C.Structure):
    _fields_ = [
        ("rotations", C.c_int),
        ("spacing", C.c_double),
        ("tol", C.c_double),
        ("seed", C.c_int),
        ("secs", C.c_double),
        ("iters", C.c_longlong),
    ] + [(n, C.c_int) for n in "mode max_sheets starts holes poles compact fit threads".split()]


class NcSet(C.Structure):
    _fields_ = [(n, C.c_int) for n in "struct_size rotations mirror use_holes extra".split()]


class NcIn(C.Structure):
    _fields_ = (
        [(n, C.c_int) for n in "points rings groups angles limit reserved".split()]
        + [("w", C.c_double), ("h", C.c_double)]
        + [(n, C.c_void_p) for n in "xy rs rn rg rh q m a as_ an".split()]
    )


class NcBatch(C.Structure):
    _fields_ = [
        ("input", NcIn),
        ("copies", C.c_int),
        ("reserved", C.c_int),
        ("scan", C.c_double),
        ("scale", C.c_double),
    ]


class NcP(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in "struct_size max_sheets beam branch positions restarts workers seed rotations flags".split()
    ] + [(n, C.c_double) for n in "secs scan scale".split()]


class NcOut(C.Structure):
    _fields_ = [(n, C.c_int) for n in "part copy sheet mirrored".split()] + [
        (n, C.c_double) for n in "x y a".split()
    ]


class NcStats(C.Structure):
    _fields_ = [
        (n, C.c_int) for n in "struct_size placed requested sheets iterations cancelled".split()
    ] + [("h", C.c_int64), ("m", C.c_int64), ("elapsed", C.c_double)]


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def dbls(v):
    return (C.c_double * max(1, len(v)))(*v)


class Native:
    def __init__(self, folder):
        self.nfp, self.np, self.nc = (
            C.CDLL(str(folder / d / f))
            for d, f in (
                ("nfp", "nfp_nest.so"),
                ("physics", "nest_physics.so"),
                ("constructive", "nest_constructive.so"),
            )
        )
        self.nfp.on_nest_create.restype = C.c_void_p

    def grow(self, ring, d, shrink=0):
        if d <= 0:
            return ring

        out = (C.c_double * 8192)()
        n = self.nfp.on_offset_ring(
            len(ring),
            dbls([v for p in ring for v in p]),
            C.c_double(d),
            shrink,
            C.c_double(min(max(0.004 * d, 0.01), 0.05)),
            4096,
            out,
        )

        return [(out[2 * i], out[2 * i + 1]) for i in range(n)]

    def solve(self, job):
        o, solver, L = job["options"], job["solver"], self.nfp
        h, d, one = C.c_void_p(L.on_nest_create()), o["spacing"] / 2, solver == "OpenNest1"
        firsts, pitch = [], 2 * max(s["width"] for s in job["sheets"])

        def rings(rs, dx=0):
            return (
                len(rs),
                ints([len(r) + 1 for r in rs]),
                dbls([v for r in rs for p in [*r, r[0]] for v in (p[0] + dx, p[1], 0)]),
            )

        k = 0

        for s in job["sheets"]:
            r = [(0, 0), (s["width"], 0), (s["width"], s["height"]), (0, s["height"])]

            for _ in range(s["copies"]):
                L.on_nest_add_sheet(h, 0, *rings([self.grow(r, d if one else 0, 1)], k * pitch))
                k += 1

        for i, p in enumerate(job["parts"]):
            rs = [self.grow(p["outline"], d)] + [self.grow(q, d, 1) for q in p.get("holes", [])]
            firsts.append(rs[0][0])
            L.on_nest_add_group(h, 0, *rings(rs), p["copies"], 0, i)

        t = time.perf_counter()

        if solver in ("OpenNest2", "OpenNest1"):
            q = Nfp(
                C.sizeof(Nfp),
                o["rotations"],
                1,
                o["seed"],
                10,
                10,
                o["generations"],
                1,
                int(not one),
                1,
                1,
                0,
                int(o.get("inputOrder", False)),
                0 if o.get("inputOrder") else 3,
                0,
                0.1 if one else 0,
                0,
            )
            assert L.on_nest_solve_nfp(h, C.byref(q)) > 0
        elif solver == "OpenNestCollision":
            f = Flat()
            L.on_nest_flatten(h, 0, C.byref(f))
            n = f.part_count
            q = Np(3600, 0, 0, o["seed"], 0, o["iterations"], 1, f.sheet_count, 1, 1, 48, 1, 0, 0)
            x, y, a, s, used = (
                dbls([0] * n),
                dbls([0] * n),
                dbls([0] * n),
                ints([-1] * n),
                C.c_int(),
            )
            V = C.c_void_p
            assert (
                self.np.np_nest(
                    n,
                    V(f.ps),
                    V(f.pxy),
                    V(f.pr),
                    f.sheet_count,
                    V(f.ss),
                    V(f.sxy),
                    V(f.shc),
                    V(f.shs),
                    V(f.shxy),
                    V(f.phc),
                    V(f.phs),
                    V(f.phxy),
                    C.byref(q),
                    x,
                    y,
                    a,
                    s,
                    C.byref(used),
                )
                == 0
            )
            L.on_nest_set_result(h, 0, x, y, a, s, used)
            L.on_nest_assemble(h)
            L.on_nest_tidy(h, C.byref(Tidy(C.sizeof(Tidy), 0, 1, 14)), 0, None)
        else:
            c, b = NcSet(C.sizeof(NcSet), o["rotations"], 0, 1, 1), NcBatch()
            assert L.on_nest_constructive_batch(h, 0, C.byref(c), C.byref(b)) >= 0
            q = NcP(
                C.sizeof(NcP),
                b.input.limit,
                8,
                4,
                32,
                1000000,
                job.get("threads", 1),
                o["seed"],
                o["rotations"],
                32768 | 8192 | 16384,
                job["seconds"],
                b.scan,
                b.scale,
            )
            out, st, i, V = (NcOut * b.copies)(), NcStats(C.sizeof(NcStats)), b.input, C.c_void_p
            assert (
                self.nc.nc_solve(
                    V(i.xy),
                    i.points,
                    V(i.rs),
                    V(i.rn),
                    V(i.rg),
                    V(i.rh),
                    i.rings,
                    V(i.q),
                    V(i.m),
                    i.groups,
                    V(i.a),
                    V(i.as_),
                    V(i.an),
                    i.angles,
                    C.c_double(i.w),
                    C.c_double(i.h),
                    C.byref(q),
                    out,
                    b.copies,
                    C.byref(st),
                )
                >= 0
            )
            L.on_nest_set_mirrored(
                h,
                0,
                dbls([p.x for p in out]),
                dbls([p.y for p in out]),
                dbls([p.a for p in out]),
                ints([p.sheet for p in out]),
                ints([p.mirrored for p in out]),
                st.sheets,
            )
            L.on_nest_assemble(h)
            L.on_nest_tidy(h, C.byref(Tidy(C.sizeof(Tidy), 0, 1, 14)), max(1, o["rotations"]), None)

        ms = 1000 * (time.perf_counter() - t)
        n = sum(p["copies"] for p in job["parts"])
        g, s, at = ints([0] * n), ints([0] * n), (At * n)()
        n = L.on_nest_result(h, n, g, s, at)
        res = []

        for i in range(n):
            m, f = at[i], firsts[g[i]]
            sheet = -1 if s[i] < 0 else math.floor((m.a * f[0] + m.b * f[1] + m.x) / pitch + 0.1)
            res.append(
                dict(
                    part=g[i],
                    sheet=sheet,
                    x=m.x - max(0, sheet) * pitch,
                    y=m.y,
                    angle=math.degrees(math.atan2(m.c, m.d)),
                )
            )

        L.on_nest_destroy(h)

        return dict(placements=res, milliseconds=ms)


def problems(job, result):
    """What is wrong with a layout; [] = nothing."""
    # Rounded offset corners are chords, up to 0.4 % inside the true arc.
    gap, bad, by = job["options"]["spacing"], [], {}
    counts = [0] * len(job["parts"])

    for p in result["placements"]:
        counts[p["part"]] += 1

        if p["sheet"] < 0:
            continue

        q = job["parts"][p["part"]]
        by.setdefault(p["sheet"], []).append(
            affinity.translate(
                affinity.rotate(Polygon(q["outline"], q.get("holes", [])), p["angle"], (0, 0)),
                p["x"],
                p["y"],
            )
        )

    if counts != [p["copies"] for p in job["parts"]]:
        bad.append(f"copies {counts}")

    w, h = job["sheets"][0]["width"], job["sheets"][0]["height"]
    size = math.hypot(w, h)

    for s, list_ in by.items():
        for i, a in enumerate(list_):
            x0, y0, x1, y1 = a.bounds

            if min(x0, y0, w - x1, h - y1) < gap / 2 - 0.003 - gap / 100:
                bad.append(f"sheet {s}: edge {min(x0, y0, w - x1, h - y1):.4f}")

            for b in list_[:i]:
                if gap == 0:
                    if a.intersection(b).area > 1e-5 * size * size / 100:
                        bad.append(f"sheet {s}: overlap {a.intersection(b).area:.4f}")
                elif a.distance(b) < gap - 0.003 - gap / 100:
                    bad.append(f"sheet {s}: gap {a.distance(b):.4f} of {gap}")

    return bad


def shapes(rng):
    def L(a, b, t):
        return [(0, 0), (a, 0), (a, t), (t, t), (t, b), (0, b)]

    def U(a, b, t):
        return [(0, 0), (a, 0), (a, b), (a - t, b), (a - t, t), (t, t), (t, b), (0, b)]

    def T(a, b, c):
        return [(0, 0), (a, 0), (c, b)]

    def G(n, r):
        return [
            (r * math.cos(6.2831853 * i / n), r * math.sin(6.2831853 * i / n)) for i in range(n)
        ]

    u = rng.uniform
    pick = [
        lambda: dict(outline=L(u(30, 70), u(30, 70), u(8, 20))),
        lambda: dict(outline=U(u(40, 80), u(30, 60), u(6, 12))),
        lambda: dict(outline=T(u(20, 60), u(20, 60), u(0, 60))),
        lambda: dict(outline=G(24, u(8, 20))),
        lambda: dict(
            outline=[(0, 0), (70, 0), (70, 50), (0, 50)],
            holes=[[(10, 10), (60, 10), (60, 40), (10, 40)]],
        ),
        lambda: dict(outline=[(0, 0), (u(20, 60), 0), (u(30, 60), u(10, 30)), (0, u(10, 40))]),
    ]

    return [dict(f(), copies=rng.randint(1, 5)) for f in rng.sample(pick, 4)]


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--libs", default=str(ROOT / "build" / "tests"))
    ap.add_argument("--jobs", type=int, default=12)
    ap.add_argument("--seconds", type=float, default=3)
    ap.add_argument("--iterations", type=int, default=1000)
    A = ap.parse_args()
    os.environ["NP_WORKERS"] = "1"
    native, jobs = Native(Path(A.libs)), []

    for k in range(A.jobs):
        rng = random.Random(k)
        parts = shapes(rng)

        for solver in ("OpenNest2", "OpenNest1", "OpenNestCollision", "OpenNestConstructive"):
            jobs.append(
                dict(
                    solver=solver,
                    parts=parts,
                    sheets=[dict(width=200, height=120, copies=6)],
                    seconds=A.seconds if "Con" in solver else 0,
                    options=dict(
                        spacing=[0, 2, 5][k % 3],
                        seed=k,
                        rotations=3600 if "Coll" in solver else 4,
                        generations=6,
                        iterations=A.iterations,
                        inputOrder=k % 4 == 3,
                    ),
                )
            )

    web = json.loads(
        subprocess.run(
            ["node", str(HERE / "run.mjs")],
            input=json.dumps(jobs),
            capture_output=True,
            text=True,
            check=True,
        ).stdout
    )
    failed, table = 0, {}

    for job, w in zip(jobs, web):
        n = native.solve(job)
        row = table.setdefault(
            job["solver"],
            dict(same=0, equal_sheets=0, jobs=0, web=0, native=0, sheets=[0, 0], left=[0, 0]),
        )

        def used(r):
            return len({p["sheet"] for p in r["placements"] if p["sheet"] >= 0})

        def left(r):
            return sum(p["sheet"] < 0 for p in r["placements"])

        far = max(
            max(
                abs(a["x"] - b["x"]),
                abs(a["y"] - b["y"]),
                abs((a["angle"] - b["angle"] + 180) % 360 - 180),
            )
            + 999 * (a["sheet"] != b["sheet"])
            for a, b in zip(w["placements"], n["placements"])
        )
        row["jobs"] += 1
        row["same"] += far < 1e-3
        row["equal_sheets"] += used(w) == used(n)
        row["web"] += w["milliseconds"]
        row["native"] += n["milliseconds"]

        for i, r in enumerate((w, n)):
            row["sheets"][i] += used(r)
            row["left"][i] += left(r)

        for name, r in (("web", w), ("native", n)):
            bad = problems(job, r)

            if bad:
                failed += name == "web"
                print(f"{job['solver']} seed {job['options']['seed']} {name}: {'; '.join(bad[:3])}")

    print(
        f"{'solver':22}{'jobs':>5}{'same layout':>12}{'same sheets':>12}{'sheets web/native':>19}{'not placed':>12}{'ms web':>9}{'ms native':>10}{'factor':>8}"
    )

    for s, r in table.items():
        print(
            f"{s:22}{r['jobs']:5}{r['same']:12}{r['equal_sheets']:12}{r['sheets'][0]:>12}/{r['sheets'][1]}{r['left'][0]:>9}/{r['left'][1]}{r['web'] / r['jobs']:9.0f}{r['native'] / r['jobs']:10.0f}{r['web'] / r['native']:8.1f}"
        )

    print(f"{len(jobs)} layouts from the browser build, {failed} with a mistake")
    sys.exit(bool(failed))
