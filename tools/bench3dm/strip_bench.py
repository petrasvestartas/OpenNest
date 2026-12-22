"""Strip-packing A/B bench of nest_physics builds on sparrow's instance files (one subprocess per run).

    python tools/bench3dm/strip_bench.py --data <sparrow>/data/input --instances swim,shirts --seeds 1-5 \
        --iters 6000 --variant base=<old.so> --variant new=<new.so> --variant "new+x=<new.so>;NP_X=1" --out runs.csv
    python tools/bench3dm/strip_bench.py --report runs.csv[,more.csv] [--baseline base]

Drives the shipped C ABI (np_nest, fit_mode 1) with one sheet that is far wider than the packing, so the run is a
single exploration + compression pass and the used width of the result is the strip-packing objective. The width and
the overlap / containment check are computed here with shapely from the ORIGINAL outlines and the returned
transforms; nothing is taken from the solver's own report. Instances are read from the given folder and never copied.
--secs S uses a wall-clock budget instead of --iters. Every (variant, instance, seed) runs in its own process:
loading two builds into one process would share their C++ inline globals.
"""
from __future__ import annotations

import argparse
import csv
import ctypes
import json
import math
import os
import resource
import statistics as st
import subprocess
import sys
import time
from pathlib import Path

FIELDS = ["variant", "instance", "seed", "budget", "density", "width", "wall_s", "cpu_s", "rounds",
          "overlap_rel", "oob", "unplaced"]


class NpParams(ctypes.Structure):
    _fields_ = [("num_rotations", ctypes.c_int), ("spacing", ctypes.c_double), ("simplify_tolerance", ctypes.c_double),
                ("seed", ctypes.c_int), ("time_budget_secs", ctypes.c_double), ("iter_budget", ctypes.c_longlong),
                ("iter_mode", ctypes.c_int), ("max_sheets", ctypes.c_int), ("n_starts", ctypes.c_int),
                ("part_holes_mode", ctypes.c_int), ("pole_max", ctypes.c_int), ("final_compact", ctypes.c_int),
                ("fit_mode", ctypes.c_int), ("n_threads", ctypes.c_int)]


def load(path: Path, scale: float, free: bool):
    d = json.loads(path.read_text())
    parts, rots = [], []
    for it in d["items"]:
        pts = [(x * scale, y * scale) for x, y in it["shape"]["data"]]
        if pts[0] == pts[-1]:
            pts = pts[:-1]
        rot = (it.get("orientation") or {}).get("rotation") or {"mode": "continuous"}
        n = {"continuous": 0, "fixed": 1, "none": 1}.get(rot["mode"], None)
        if n is None:
            n = len(rot["angles"])
            step = 360.0 / n
            if any(abs(a - k * step) > 1e-6 for k, a in enumerate(sorted(rot["angles"]))):
                raise ValueError(f"{path.name}: angles {rot['angles']} are not equal steps")
        for _ in range(it["demand"]):
            parts.append(pts)
            rots.append(0 if free else n)
    return parts, rots, d["strip_height"] * scale


def run_one(a) -> dict:
    from shapely.geometry import Polygon
    from shapely.strtree import STRtree
    parts, rots, height = load(Path(a.data) / f"{a.instance}.json", a.scale, a.free)
    area = sum(Polygon(p).area for p in parts)
    sheet_w = 3.0 * area / height + 2.0 * max(max(math.dist(p, q) for q in pts) for pts in parts for p in pts[:1])
    n = len(parts)
    ints = lambda v: (ctypes.c_int * max(1, len(v)))(*v)
    dbls = lambda v: (ctypes.c_double * max(1, len(v)))(*v)
    pr = NpParams(num_rotations=a.rots, seed=a.seed, time_budget_secs=a.secs, iter_budget=a.iters,
                  iter_mode=0 if a.secs > 0 else 1, max_sheets=1, n_starts=1, part_holes_mode=0, pole_max=48,
                  final_compact=1, fit_mode=1, n_threads=1)
    tx, ty, ang = (dbls([0.0] * n) for _ in range(3))
    sid, ns = ints([-1] * n), ints([0])
    lib = ctypes.CDLL(a.lib)
    lib.np_progress.restype = ctypes.c_longlong
    t0, c0 = time.perf_counter(), resource.getrusage(resource.RUSAGE_SELF)
    lib.np_nest(n, ints([len(p) for p in parts]), dbls([c for p in parts for q in p for c in q]), ints(rots),
                1, ints([4]), dbls([0, 0, sheet_w, 0, sheet_w, height, 0, height]), ints([0]), None, None,
                None, None, None, ctypes.byref(pr), tx, ty, ang, sid, ns)
    wall, c1 = time.perf_counter() - t0, resource.getrusage(resource.RUSAGE_SELF)
    polys = []
    for i, p in enumerate(parts):
        if sid[i] < 0:
            continue
        c, s = math.cos(ang[i]), math.sin(ang[i])
        polys.append(Polygon([(c * x - s * y + tx[i], s * x + c * y + ty[i]) for x, y in p]))
    width = max((q.bounds[2] for q in polys), default=0.0)
    tree, worst = STRtree(polys), 0.0
    for i, q in enumerate(polys):
        for j in tree.query(q):
            if j > i:
                worst = max(worst, q.intersection(polys[j]).area / min(q.area, polys[j].area))
    oob = max((max(-q.bounds[0], -q.bounds[1], q.bounds[3] - height) for q in polys), default=0.0) / height
    if a.layout:
        Path(a.layout).write_text(repr([(sid[i], tx[i], ty[i], ang[i]) for i in range(n)]))
    return dict(variant=a.name, instance=a.instance + ("/free" if a.free else ""), seed=a.seed,
                budget=f"{a.secs}s" if a.secs > 0 else f"{a.iters}i",
                density=round(100.0 * area / (width * height), 4) if width else 0.0, width=round(width, 6),
                wall_s=round(wall, 3), cpu_s=round(c1.ru_utime + c1.ru_stime - c0.ru_utime - c0.ru_stime, 3),
                rounds=lib.np_progress(), overlap_rel=f"{worst:.2e}", oob=f"{max(oob, 0.0):.2e}",
                unplaced=n - len(polys))


def report(files: str, baseline: str | None) -> None:
    rows = [r for f in files.split(",") for r in csv.DictReader(open(f))]
    variants = list(dict.fromkeys(r["variant"] for r in rows))
    base = baseline or variants[0]
    key = lambda r: (r["instance"], r["seed"], r["budget"])
    by = {v: {key(r): r for r in rows if r["variant"] == v} for v in variants}
    bad = [r for r in rows if float(r["overlap_rel"]) > 1e-3 or float(r["oob"]) > 1e-3 or int(r["unplaced"])]
    for v in variants:
        print(f"\n== {v} vs {base} (density %, higher is better)")
        print(f"{'instance':16s} n  {'min':>7s} {'median':>7s} {'max':>7s}   d.median  d.paired-mean  win/tie/loss  cpu ratio")
        diffs_all, meds, cpus, wtl = [], [], [], [0, 0, 0]
        for inst in dict.fromkeys(r["instance"] for r in rows):
            ks = [k for k in by[v] if k[0] == inst and k in by[base]]
            if not ks:
                continue
            x = [float(by[v][k]["density"]) for k in ks]
            y = [float(by[base][k]["density"]) for k in ks]
            d = [p - q for p, q in zip(x, y)]
            w = [sum(e > 0.005 for e in d), sum(abs(e) <= 0.005 for e in d), sum(e < -0.005 for e in d)]
            cpu = sum(float(by[v][k]["cpu_s"]) for k in ks) / max(1e-9, sum(float(by[base][k]["cpu_s"]) for k in ks))
            print(f"{inst:16s} {len(ks)}  {min(x):7.2f} {st.median(x):7.2f} {max(x):7.2f}   {st.median(x) - st.median(y):+8.2f}"
                  f"  {st.mean(d):+13.2f}  {w[0]:3d}/{w[1]}/{w[2]:<5d}  {cpu:8.2f}")
            diffs_all += d; meds.append(st.mean(d)); cpus.append(cpu); wtl = [p + q for p, q in zip(wtl, w)]
        if diffs_all:
            se = st.stdev(meds) / math.sqrt(len(meds)) if len(meds) > 1 else 0.0
            print(f"{'ALL':16s} {len(diffs_all)}  mean of per-instance paired means {st.mean(meds):+.3f} (s.e. over instances {se:.3f}),"
                  f" win/tie/loss {wtl[0]}/{wtl[1]}/{wtl[2]}, cpu ratio (geomean) {math.exp(st.mean(map(math.log, cpus))):.3f}")
    print(f"\nindependent check: {len(rows) - len(bad)}/{len(rows)} runs clean")
    for r in bad:
        print("  BAD", r)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--data"); ap.add_argument("--instances", default="")
    ap.add_argument("--seeds", default="1-3"); ap.add_argument("--iters", type=int, default=6000)
    ap.add_argument("--secs", type=float, default=0.0); ap.add_argument("--rots", type=int, default=3600)
    ap.add_argument("--scale", type=float, default=1.0); ap.add_argument("--free", action="store_true")
    ap.add_argument("--variant", action="append", default=[]); ap.add_argument("--out")
    ap.add_argument("--report"); ap.add_argument("--baseline")
    ap.add_argument("--stderr", help="append each run's stderr to this file (e.g. with NP_SIMPL_REPORT=1)")
    ap.add_argument("--layout"); ap.add_argument("--lib"); ap.add_argument("--name", default=""); ap.add_argument("--instance"); ap.add_argument("--seed", type=int)
    a = ap.parse_args()
    if a.report:
        report(a.report, a.baseline)
        return 0
    if a.lib:
        print(json.dumps(run_one(a)))
        return 0
    lo, _, hi = a.seeds.partition("-")
    seeds = range(int(lo), int(hi or lo) + 1)
    new = not Path(a.out).exists()
    with open(a.out, "a", newline="") as f:
        w = csv.DictWriter(f, FIELDS)
        if new:
            w.writeheader()
        for inst in a.instances.split(","):
            for seed in seeds:
                for v in a.variant:
                    name, _, spec = v.partition("=")
                    lib, *envs = spec.split(";")
                    env = dict(os.environ, **dict(e.split("=", 1) for e in envs if e))
                    cmd = [sys.executable, __file__, "--lib", lib, "--name", name, "--instance", inst, "--seed", str(seed),
                           "--data", a.data, "--iters", str(a.iters), "--secs", str(a.secs), "--rots", str(a.rots),
                           "--scale", str(a.scale)] + (["--free"] if a.free else [])
                    p = subprocess.run(cmd, env=env, capture_output=True, text=True)
                    if a.stderr:
                        with open(a.stderr, "a") as e:
                            e.write(f"## {name} {inst} s{seed}\n{p.stderr}")
                    if p.returncode:
                        print(f"FAILED {name} {inst} s{seed} rc={p.returncode}\n{p.stderr[-800:]}", flush=True)
                        continue
                    w.writerow(json.loads(p.stdout.strip().splitlines()[-1])); f.flush()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
