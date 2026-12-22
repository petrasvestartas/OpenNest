"""Fixed-work timing of the NFP solver: CPU seconds, counters and a layout fingerprint per job.

    python speed_bench.py LIB [--jobs fu,shirts,...] [--reps 5] [--threads 1] [--set key=value ...]
                          [--json OUT.jsonl] [--label NAME] [--validate]

Every run is the call the Grasshopper component makes (tools/nfp_job.py, GH_DEFAULTS) with a fixed seed and a
fixed number of generations, so two libraries do the same work and can be compared

  * by `cpu` (user + system seconds of the whole process during the call, all threads): the machine is shared,
    wall time is noise;
  * by `layout`, a hash of every returned number: a pure speed change must leave it unchanged.

Jobs: public strip instances (../sparrow/data/input), generated validation cases (wt_validation) and a few jobs
built here to cover what those do not: many copies, many sheets, parts that do not fit, rectangles.
Counters come from the library's NFP_PROFILE lines when it prints them (stderr of this process).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import resource
import statistics
import struct
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import nfp_job  # noqa: E402

REPO = HERE.parents[2]
STRIPS = REPO.parent / "sparrow" / "data" / "input"
VALIDATION = REPO.parent / "wt_validation" / "tools" / "validation"


def _strip(name, sheets=1, length_factor=3.0, qty_factor=1):
    job = nfp_job.strip_job(STRIPS / f"{name}.json", length_factor)
    for p in job["parts"]:
        p["qty"] *= qty_factor
    job["sheets"][0]["count"] = sheets
    return job


def _case(name):
    return nfp_job._load(VALIDATION / "instances.py", "instances").build(name)


# name -> (builder, parameter overrides). Sizes are chosen so one run takes seconds, not minutes.
JOBS = {
    # one long sheet
    "fu": (lambda: _strip("fu"), {}),                          # 12 convex parts
    "jakobs1": (lambda: _strip("jakobs1"), {}),                # 25 concave parts, few points
    "shirts": (lambda: _strip("shirts"), {}),                  # 99 parts, 8 shapes: many copies
    "trousers": (lambda: _strip("trousers"), {}),              # 64 parts, 17 shapes
    "swim": (lambda: _strip("swim"), {"generations": 3}),      # 48 parts, curves with many points
    # several sheets: the strip cut into sheets that hold about a third of the parts each
    "jakobs1_sheets": (lambda: _strip("jakobs1", sheets=6, length_factor=0.45), {}),
    "shirts_sheets": (lambda: _strip("shirts", sheets=8, length_factor=0.3), {}),
    # more parts than the sheets hold: most parts are tried on every sheet and fit nowhere
    "shirts_full": (lambda: _strip("shirts", sheets=2, length_factor=0.3), {}),
    # generated cases of the validation suite
    "concave": (lambda: _case("concave"), {}),
    "holes": (lambda: _case("holes"), {}),
    "identical": (lambda: _case("identical"), {}),
    "multi_sheet": (lambda: _case("multi_sheet"), {}),
    "multi_sheet_large": (lambda: _case("multi_sheet_large"), {}),
    "over_capacity": (lambda: _case("over_capacity"), {}),     # rectangles: the fast path
    # the engine's own compaction (off in the Grasshopper call, on by default in the engine)
    "jakobs1_compact": (lambda: _strip("jakobs1"), {"compactionPasses": 4}),
    "shirts_compact": (lambda: _strip("shirts"), {"compactionPasses": 4, "generations": 3}),
    # the other placement rules
    "jakobs1_squeeze": (lambda: _strip("jakobs1"), {"placementType": 2}),
    "jakobs1_box": (lambda: _strip("jakobs1"), {"placementType": 0}),
    # search options
    "trousers_extended": (lambda: _strip("trousers"), {"extendedSearch": 1}),
    "trousers_inputorder": (lambda: _strip("trousers"), {"inputOrder": 1}),
    "swim_simplified": (lambda: _strip("swim"), {"simplifiedSearch": 1, "generations": 3}),
}
DEFAULT = ("fu,jakobs1,shirts,trousers,swim,jakobs1_sheets,shirts_sheets,shirts_full,concave,holes,identical,"
           "multi_sheet,multi_sheet_large,over_capacity,jakobs1_compact,jakobs1_squeeze,trousers_extended,"
           "trousers_inputorder,swim_simplified")


def fingerprint(res):
    h = hashlib.sha1()
    for pi, copy, sheet, tx, ty, deg in res["rows"]:
        h.update(struct.pack("<iiiddd", pi, copy, sheet, tx, ty, deg))
    h.update(struct.pack("<id", res["rc"], res["fitness"]))
    return h.hexdigest()[:12]


def cpu_seconds():
    r = resource.getrusage(resource.RUSAGE_SELF)
    return r.ru_utime + r.ru_stime


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("lib", type=Path)
    ap.add_argument("--jobs", default=DEFAULT)
    ap.add_argument("--reps", type=int, default=5)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--threads", type=int, default=1, help="NFP_THREADS (0 = leave unset: all hardware threads)")
    ap.add_argument("--set", action="append", default=[], metavar="KEY=VALUE")
    ap.add_argument("--label", default="")
    ap.add_argument("--json", type=Path)
    ap.add_argument("--validate", action="store_true", help="check each layout once with the independent validator")
    ap.add_argument("--cap", type=float, default=600)
    a = ap.parse_args()
    if a.threads:
        os.environ["NFP_THREADS"] = str(a.threads)
    lib = nfp_job.load_lib(a.lib)
    validator = nfp_job._load(VALIDATION / "layout_validator.py", "layout_validator") if a.validate else None
    extra = {k: json.loads(v) for k, v in (s.split("=", 1) for s in a.set)}
    label = a.label or a.lib.stem
    print(f"{'job':22s} {'parts':>5s} {'pts':>6s} {'sheets':>6s} {'placed':>6s} {'cpu med s':>10s} {'min':>7s} {'max':>7s} "
          f"{'wall med':>8s} {'peak MB':>7s}  layout")
    for name in a.jobs.split(","):
        build, over = JOBS[name]
        job = build()
        parts, sheets, frames, origins, u = nfp_job.prepare_job(job, 0.02)
        params = {**over, **extra, "seed": a.seed}
        n = sum(p["qty"] for p in parts)
        pts = sum(len(p["outer"]) * p["qty"] for p in parts)
        cpus, walls, prints, placed = [], [], set(), 0
        for rep in range(a.reps):
            c0, w0 = cpu_seconds(), time.perf_counter()
            res = nfp_job.call_engine(lib, parts, sheets, params, a.cap)
            cpus.append(cpu_seconds() - c0)
            walls.append(time.perf_counter() - w0)
            prints.add(fingerprint(res))
            placed = sum(1 for r in res["rows"] if r[2] >= 0)
            if validator and rep == 0:
                v = validator.validate(job, nfp_job.job_result(job, res, frames, origins, u), tol=1e-3 / nfp_job.MM[job.get("units", "mm")])
                if not v["valid"]:
                    print(f"  INVALID layout for {name}: {v['violation_counts']}")
        peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024
        fp = "/".join(sorted(prints))
        print(f"{name:22s} {n:5d} {pts:6d} {len(sheets):6d} {placed:6d} {statistics.median(cpus):10.3f} {min(cpus):7.3f} "
              f"{max(cpus):7.3f} {statistics.median(walls):8.3f} {peak:7.0f}  {fp}", flush=True)
        if a.json:
            with open(a.json, "a") as f:
                f.write(json.dumps({"label": label, "job": name, "parts": n, "points": pts, "sheets": len(sheets), "placed": placed,
                                    "cpu": cpus, "wall": walls, "layout": sorted(prints), "threads": a.threads, "params": params}) + "\n")


if __name__ == "__main__":
    raise SystemExit(main())
