#!/usr/bin/env python3
"""Measures the flat solvers for docs/components/which_solver.md: six made-up jobs, five seeds, the native engines with the
default settings of the Grasshopper components.

    taskset -c 0,1 python tools/web/compare.py        # writes docs/javascripts/data/compare.json

Every layout is checked with shapely. Seconds are processor
time of all threads, so other programs do not matter much; OpenNestConstructive gets 10 s on the clock with two threads. Sheets: the last sheet counts by the used part of its width or height, the smaller one.
"""
import json, sys, time
from pathlib import Path
from check import HERE, ROOT, Native, Polygon, affinity, problems

W, H, GAP = 300, 200, 4
JOBS = json.loads((HERE / "jobs.json").read_text())      # six made-up jobs, also used by figures.mjs
SOLVERS = {"OpenNest2": dict(rotations=4, generations=10), "OpenNest2, 40 iterations": dict(rotations=4, generations=40),
           "OpenNestCollision": dict(rotations=3600, iterations=4000), "OpenNestConstructive": dict(rotations=8)}

if __name__ == "__main__":
    native, out = Native(ROOT / "build/tests"), dict(width=W, height=H, gap=GAP, seeds=5, jobs=[])
    for name, parts in JOBS.items():
        area = sum(Polygon(p["outline"], p["holes"]).area * p["copies"] for p in parts)
        entry = dict(name=name, count=sum(p["copies"] for p in parts), area=round(area / W / H, 2), parts=parts, runs=[])
        for solver, options in SOLVERS.items():
            rows = []
            for seed in range(1, 6):
                job = dict(solver=solver.split(",")[0], parts=parts, sheets=[dict(width=W, height=H, copies=8)], seconds=10, threads=2, options=dict(spacing=GAP, seed=seed, **options))
                t = time.process_time(); r = native.solve(job); r["milliseconds"] = 1000 * (time.process_time() - t); bad = problems(job, r)
                if bad: print("INVALID", name, solver, seed, bad[:2])
                box = {}
                for p in r["placements"]:
                    if p["sheet"] < 0: continue
                    b = affinity.translate(affinity.rotate(Polygon(parts[p["part"]]["outline"]), p["angle"], (0, 0)), p["x"], p["y"]).bounds
                    c = box.get(p["sheet"], (9e9, 9e9, -9e9, -9e9)); box[p["sheet"]] = (min(b[0], c[0]), min(b[1], c[1]), max(b[2], c[2]), max(b[3], c[3]))
                share = [min(b[2] / W, b[3] / H, 1 - b[0] / W, 1 - b[1] / H) for b in box.values()]
                rows.append(dict(seed=seed, sheets=len(box), used=len(box) - 1 + min(share), ms=r["milliseconds"], left=sum(p["sheet"] < 0 for p in r["placements"]), valid=not bad,
                                 p=[[p["part"], p["sheet"], round(p["x"], 1), round(p["y"], 1), round(p["angle"], 1)] for p in r["placements"]]))
            rows.sort(key=lambda r: r["used"]); mean = lambda k: sum(r[k] for r in rows) / len(rows)
            entry["runs"].append(dict(solver=solver, used=round(mean("used"), 2), best=round(rows[0]["used"], 2), worst=round(rows[-1]["used"], 2), sheets=[r["sheets"] for r in rows],
                                      seconds=round(mean("ms") / 1000, 2), left=sum(r["left"] for r in rows), valid=all(r["valid"] for r in rows), p=rows[2]["p"]))
            e = entry["runs"][-1]; print(f"{name:12}{entry['count']:4}{entry['area']:6.2f} {solver:28}{e['used']:6.2f} ({e['best']:.2f}-{e['worst']:.2f}) {e['seconds']:7.2f} s left {e['left']} {e['sheets']}", flush=True)
        out["jobs"].append(entry)
    (ROOT / "docs/javascripts/data/compare.json").write_text(json.dumps(out, separators=(",", ":")))
