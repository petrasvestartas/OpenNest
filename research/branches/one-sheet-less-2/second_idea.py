"""The test of SECOND_IDEA.md for one job: python cloud/second_idea.py FOLDER_13 FOLDER_18 JOB|SEED, one line of JSON per seed and arm."""
import ctypes as C
import json
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / p) for p in ("tools/bench3dm", "tools/validation", "src/cpp/core/tests")]
import bench  # noqa: E402
import bench_jobs  # noqa: E402
import gh_solvers  # noqa: E402
from solve_test import Options  # noqa: E402


def solve(folder, job_doc, seed, generations):
    core, start = C.CDLL(str(Path(folder).resolve() / "nfp_nest.so")), time.process_time()
    job, options = gh_solvers.Job(core, job_doc), Options(struct_size=C.sizeof(Options))
    core.on_nest_options_default(0, C.byref(options))
    options.rotations, options.seed, options.generations = 0, seed, generations
    job.need(core.on_nest_solve(job.h, C.byref(options)))
    cpu, m = time.process_time() - start, bench.measure(job_doc, job.result())
    return dict(sheets=m["sheets"], left=m["parts"] - m["placed"], valid=m["valid"], filled=m["filled"], cpu=round(cpu, 1), generations=generations)


def main():
    old, new, name = sys.argv[1:4]
    if name.isdigit():
        instance = dict(name=f"straight_{name}", set="new", source="generated", file="few_jobs.py", kind="strips", shape="straight", sheets=5, seed=int(name), best=5)
    else:
        instance = next(i for i in bench_jobs.sets()["instances"] if i["name"] == name)
    job = bench_jobs.build(bench.DATA, instance)
    for seed in (1, 2, 3):
        rows = {"13": solve(old, job, seed, 10), "18": solve(new, job, seed, 10)}
        rows["13, same time"] = solve(old, job, seed, max(10, round(10 * rows["18"]["cpu"] / rows["13"]["cpu"])))
        for arm, row in rows.items():
            print(json.dumps(dict(job=instance["name"], seed=seed, arm=arm, **row)), flush=True)


if __name__ == "__main__":
    main()
