"""What a user waits for: time until the first layout can be shown, fitness per generation, time from cancel to return.

    python speed_latency.py LIB [--jobs concave,multi_sheet] [--threads 1] [--generations 30] [--cancel-at 0.5]

Runs each job (speed_bench.JOBS) in a worker thread, as the Grasshopper component does, and polls nfp_poll_layout,
nfp_progress and nfp_fitness every 5 ms.
  first     seconds until nfp_poll_layout reports a placed part
  gen 1     seconds until the first generation is complete
  fitness   best fitness after generations 1, 3, 10 and the last (lower is better), and the last generation that improved it
  cancel    a second run is cancelled after --cancel-at x (its full time): seconds from nfp_cancel to return
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import nfp_job  # noqa: E402
import speed_bench  # noqa: E402


def watched_run(lib, parts, sheets, params, cancel_after=None):
    n = sum(p["qty"] for p in parts)
    out = {}
    worker = threading.Thread(target=lambda: out.update(nfp_job.call_engine(lib, parts, sheets, params, 3600)))
    tx, ty, ang = ((ctypes.c_double * n)() for _ in range(3))
    sid, pidx = ((ctypes.c_int * n)() for _ in range(2))
    ns = ctypes.c_int()
    t0 = time.perf_counter()
    worker.start()
    first = None
    gens = {}  # generation -> (seconds, fitness)
    cancelled_at = None
    while worker.is_alive():
        time.sleep(0.005)
        now = time.perf_counter() - t0
        if first is None and lib.nfp_poll_layout(n, tx, ty, ang, sid, pidx, ctypes.byref(ns)) > 0:
            first = now
        g = int(lib.nfp_progress())
        if g > 0 and g not in gens:
            gens[g] = (now, lib.nfp_fitness())
        if cancel_after is not None and cancelled_at is None and now >= cancel_after:
            lib.nfp_cancel()
            cancelled_at = time.perf_counter() - t0
    worker.join()
    total = time.perf_counter() - t0
    return {
        "first": first,
        "gens": gens,
        "total": total,
        "cancel_latency": None if cancelled_at is None else total - cancelled_at,
        "placed": sum(1 for r in out["rows"] if r[2] >= 0),
        "fitness": out["fitness"],
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("lib", type=Path)
    ap.add_argument("--jobs", default="jakobs1,shirts,concave,multi_sheet")
    ap.add_argument("--threads", type=int, default=1)
    ap.add_argument("--generations", type=int, default=30)
    ap.add_argument("--cancel-at", type=float, default=0.5)
    ap.add_argument("--set", action="append", default=[], metavar="KEY=VALUE")
    a = ap.parse_args()
    if a.threads:
        os.environ["NFP_THREADS"] = str(a.threads)
    lib = nfp_job.load_lib(a.lib)
    extra = {k: json.loads(v) for k, v in (s.split("=", 1) for s in a.set)}
    print(f"{'job':18s} {'first s':>8s} {'gen 1 s':>8s} {'total s':>8s} {'fit g1':>12s} {'g3':>12s} {'g10':>12s} {'last':>12s} {'last gain':>9s} {'cancel s':>8s}")
    for name in a.jobs.split(","):
        build, over = speed_bench.JOBS[name]
        parts, sheets, *_ = nfp_job.prepare_job(build(), 0.02)
        params = {**over, **extra, "seed": 1, "generations": a.generations}
        r = watched_run(lib, parts, sheets, params)

        def fit(g):
            return r["gens"][max(k for k in r["gens"] if k <= g)][1] if any(k <= g for k in r["gens"]) else float("nan")

        best, last_gain = None, 0
        for g in sorted(r["gens"]):
            if best is None or r["gens"][g][1] < best - 1e-9:
                best, last_gain = r["gens"][g][1], g
        c = watched_run(lib, parts, sheets, params, cancel_after=a.cancel_at * r["total"])
        print(
            f"{name:18s} {r['first'] or float('nan'):8.2f} {r['gens'].get(1, (float('nan'),))[0]:8.2f} {r['total']:8.2f} {fit(1):12.4f} "
            f"{fit(3):12.4f} {fit(10):12.4f} {r['fitness']:12.4f} {last_gain:9d} {c['cancel_latency']:8.3f}",
            flush=True,
        )


if __name__ == "__main__":
    raise SystemExit(main())
