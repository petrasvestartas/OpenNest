#!/usr/bin/env python3
"""Measures the flat solvers for docs/components/which_solver.md: six made-up jobs, five seeds, the native engines with the
default settings of the Grasshopper components.

    python tools/web/compare.py
    python tools/web/compare.py --cut [job]    # for cut_lines.md: parts that touch, length that Cut Lines saves

Every layout is checked with shapely. Seconds are processor
time of all threads. OpenNestConstructive works against the clock: 10 s with two threads, longer if other programs took its processor time. Sheets: the last sheet counts by the used part of its width or height, the smaller one.
"""

import json
import os
import sys
import time

from check import HERE
from check import ROOT
from check import Native
from check import Polygon
from check import affinity
from check import problems

W, H, GAP = 300, 200, 4
JOBS = json.loads((HERE / "jobs.json").read_text())  # six made-up jobs, also used by figures.mjs
SOLVERS = {
    "OpenNest2": dict(rotations=4, generations=10),
    "OpenNest2, 40 iterations": dict(rotations=4, generations=40),
    "OpenNestCollision": dict(rotations=3600, iterations=4000),
    "OpenNestConstructive": dict(rotations=8),
}


def fair(native, job):
    """Solves a job. If the clock ran out before the two threads had their 20 s of processor time, once more with more time."""

    for _ in range(4):
        t = time.process_time()
        r = native.solve(job)
        r["milliseconds"] = 1000 * (time.process_time() - t)
        short = 2 * 10 / max(0.1, r["milliseconds"] / 1000)

        if job["solver"] != "OpenNestConstructive" or short < 1.12:
            break

        job["seconds"] = min(60, job["seconds"] * short)

    return r


def cut(native):
    """Length saved by Cut Lines with its default tolerance: mean, smallest, largest of ten seeds."""
    sys.path.insert(0, str(ROOT / "tools/docs/players"))
    from cut import cut_lines

    for name, parts in JOBS.items():
        if sys.argv[2:] and name not in sys.argv[2:]:
            continue

        for solver in ("OpenNest2", "OpenNestConstructive", "OpenNestCollision"):
            saved, starts = [], []

            for seed in range(1, 11):
                job = dict(
                    solver=solver,
                    parts=parts,
                    sheets=[dict(width=W, height=H, copies=8)],
                    seconds=10,
                    threads=2,
                    options=dict(spacing=0, seed=seed, **SOLVERS[solver]),
                )
                r = fair(native, job)
                bad = problems(job, r)

                if bad:
                    print("INVALID", name, solver, seed, bad[:2])

                rings, n = [], 1 + max(p["sheet"] for p in r["placements"])

                for p in r["placements"]:
                    if p["sheet"] < 0:
                        continue

                    q = parts[p["part"]]
                    g = affinity.translate(
                        affinity.rotate(
                            Polygon(q["outline"], q.get("holes", [])), p["angle"], (0, 0)
                        ),
                        p["x"] + p["sheet"] * 2 * W,
                        p["y"],
                    )
                    rings += [list(x.coords)[:-1] for x in (g.exterior, *g.interiors)]

                sheets = [
                    [(i * 2 * W, 0), (i * 2 * W + W, 0), (i * 2 * W + W, H), (i * 2 * W, H)]
                    for i in range(n)
                ]
                c = cut_lines(str(ROOT / "build/tests/nfp"), rings, sheets)[3]
                saved.append(100 * (1 - c.length_after / c.length_before))
                starts.append((c.starts_before, c.lines))

            def mean(v):
                return sum(v) / len(v)

            print(
                f"{name:12}{solver:24}{mean(saved):6.1f} % ({min(saved):.1f} to {max(saved):.1f})  starts {mean([a for a, _ in starts]):.0f} -> {mean([b for _, b in starts]):.1f}",
                flush=True,
            )


if __name__ == "__main__":
    os.environ["NP_WORKERS"] = "2"  # two threads for every solver
    native = Native(ROOT / "build/tests")

    if "--cut" in sys.argv:
        cut(native)
        sys.exit()

    for name, parts in JOBS.items():
        area = sum(Polygon(p["outline"], p["holes"]).area * p["copies"] for p in parts)
        entry = dict(
            name=name,
            count=sum(p["copies"] for p in parts),
            area=round(area / W / H, 2),
            parts=parts,
            runs=[],
        )

        for solver, options in SOLVERS.items():
            rows = []

            for seed in range(1, 6):
                job = dict(
                    solver=solver.split(",")[0],
                    parts=parts,
                    sheets=[dict(width=W, height=H, copies=8)],
                    seconds=10,
                    threads=2,
                    options=dict(spacing=GAP, seed=seed, **options),
                )
                r = fair(native, job)
                bad = problems(job, r)

                if bad:
                    print("INVALID", name, solver, seed, bad[:2])

                box = {}

                for p in r["placements"]:
                    if p["sheet"] < 0:
                        continue

                    b = affinity.translate(
                        affinity.rotate(Polygon(parts[p["part"]]["outline"]), p["angle"], (0, 0)),
                        p["x"],
                        p["y"],
                    ).bounds
                    c = box.get(p["sheet"], (9e9, 9e9, -9e9, -9e9))
                    box[p["sheet"]] = (
                        min(b[0], c[0]),
                        min(b[1], c[1]),
                        max(b[2], c[2]),
                        max(b[3], c[3]),
                    )

                share = [min(b[2] / W, b[3] / H, 1 - b[0] / W, 1 - b[1] / H) for b in box.values()]
                rows.append(
                    dict(
                        seed=seed,
                        sheets=len(box),
                        used=len(box) - 1 + min(share),
                        ms=r["milliseconds"],
                        left=sum(p["sheet"] < 0 for p in r["placements"]),
                        valid=not bad,
                        p=[
                            [
                                p["part"],
                                p["sheet"],
                                round(p["x"], 1),
                                round(p["y"], 1),
                                round(p["angle"], 1),
                            ]
                            for p in r["placements"]
                        ],
                    )
                )

            rows.sort(key=lambda r: r["used"])

            def mean(k):
                return sum(r[k] for r in rows) / len(rows)

            entry["runs"].append(
                dict(
                    solver=solver,
                    used=round(mean("used"), 2),
                    best=round(rows[0]["used"], 2),
                    worst=round(rows[-1]["used"], 2),
                    sheets=[r["sheets"] for r in rows],
                    seconds=round(mean("ms") / 1000, 2),
                    left=sum(r["left"] for r in rows),
                    valid=all(r["valid"] for r in rows),
                    p=rows[2]["p"],
                )
            )
            e = entry["runs"][-1]
            print(
                f"{name:12}{entry['count']:4}{entry['area']:6.2f} {solver:28}{e['used']:6.2f} ({e['best']:.2f}-{e['worst']:.2f}) {e['seconds']:7.2f} s left {e['left']} {e['sheets']}",
                flush=True,
            )
