"""The step "all parts at once onto one sheet fewer" on few-parts jobs: one line of JSON per job.

    python cloud/run_jobs.py LIBRARY_FOLDER NAME[,NAME...]|new SEED [--data FOLDER] [--unit 0.001]

LIBRARY_FOLDER holds nfp_nest, nest_physics and nest_constructive (.so). OpenNest2 solves without the search over sheet
groups, then comes that search, then the step alone; each gets its own processor time. "new" stands for the 18 jobs of
NEW_JOBS. --data is needed only for jobs of bench_sets.json that are not generated.
"""
import argparse
import ctypes as C
import hashlib
import json
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / p) for p in ("tools/bench3dm", "tools/validation", "src/cpp/core/tests")]
import bench  # noqa: E402
import bench_jobs  # noqa: E402
import gh_solvers  # noqa: E402

KINDS = [dict(kind="strips", shape="straight", sheets=5), dict(kind="strips", shape="curved", sheets=5),
         dict(kind="strips", shape="both", sheets=6), dict(kind="cut", room=0.05, sheets=5),
         dict(kind="cut", room=0.1, sheets=6), dict(kind="cut", room=0.2, sheets=7)]


class Groups(C.Structure):
    """on_groups_settings of on_core_capi.h"""
    _fields_ = [(n, C.c_int) for n in ("struct_size", "seed", "rotations", "input_order", "solid_parts", "reserved")]
    _fields_ += [("seconds", C.c_double), ("work", C.c_double), ("nc_solve", C.c_void_p)]


def new_jobs():
    """18 jobs that nothing was tuned on: seeds 201 to 218 of the generator few_jobs.py, three of every kind."""
    jobs = []
    for seed in range(201, 219):
        kind = KINDS[(seed - 201) % len(KINDS)]
        label = kind.get("shape") or f"cut{round(100 * kind['room'])}"
        jobs.append(dict(kind, name=f"new_{label}_{seed}", set="new", source="generated", file="few_jobs.py", seed=seed, best=kind["sheets"]))
    return jobs


def area(ring):
    return abs(sum(ring[k - 1][0] * ring[k][1] - ring[k][0] * ring[k - 1][1] for k in range(len(ring)))) / 2


def in_unit(job, factor):
    """The job drawn in another unit, 0.001 for metres."""
    ring = lambda points: [[x * factor, y * factor] for x, y in points]
    shapes = lambda many: [dict(s, outer=ring(s["outer"]), holes=[ring(h) for h in s.get("holes") or []]) for s in many]
    return dict(job, sheets=shapes(job["sheets"]), parts=shapes(job["parts"]), spacing=job.get("spacing", 0) * factor, margin=job.get("margin", 0) * factor)


def run(folder, instance, seed, data, unit=1.0):
    from solve_test import Options
    job = in_unit(bench_jobs.build(data, instance), unit)
    core = C.CDLL(str(folder / "nfp_nest.so"))
    fill = C.cast(C.CDLL(str(folder / "nest_constructive.so")).nc_solve, C.c_void_p)
    nest = gh_solvers.Job(core, job)
    options = Options(struct_size=C.sizeof(Options))
    core.on_nest_options_default(0, C.byref(options))
    options.rotations, options.seed, options.fewer_sheets = 0, seed, 0
    nest.need(core.on_nest_solve(nest.h, C.byref(options)))
    solved = bench.measure(job, nest.result())

    def search(step, work, filler):
        settings = Groups(C.sizeof(Groups), seed, 0, 0, 0, step, 0.0, work, filler)
        started = time.process_time()
        nest.need(core.on_nest_fewer_sheets(nest.h, C.byref(settings)))
        return bench.measure(job, nest.result()), round(time.process_time() - started, 1)
    groups, groups_cpu = search(0, 0.0, fill)
    step, step_cpu = search(1, 1.0, None)
    parts = sum(p["qty"] * (area(p["outer"]) - sum(area(h) for h in p.get("holes", []))) for p in job["parts"])
    return dict(job=instance["name"], seed=seed, sheets_of_parts=round(parts / area(job["sheets"][0]["outer"]), 3), solve=solved["sheets"],
                groups=groups["sheets"], step=step["sheets"], left=step["parts"] - step["placed"], valid=step["valid"],
                groups_cpu=groups_cpu, step_cpu=step_cpu, layout=hashlib.md5(repr(nest.result()).encode()).hexdigest()[:8])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=lambda f: Path(f).resolve())
    parser.add_argument("names")
    parser.add_argument("seed", type=int)
    parser.add_argument("--data", default="bench_data")
    parser.add_argument("--unit", type=float, default=1.0, help="0.001: the same job drawn in metres")
    args = parser.parse_args()
    sys.argv[1:] = [str(args.folder / f) for f in ("nfp_nest.so", "nest_constructive.so")]     # solve_test reads the library there
    known = {i["name"]: i for i in bench_jobs.sets()["instances"] + new_jobs()}
    names = [i["name"] for i in new_jobs()] if args.names == "new" else args.names.split(",")
    for name in names:
        print(json.dumps(run(args.folder, known[name], args.seed, args.data, args.unit)), flush=True)


if __name__ == "__main__":
    main()
