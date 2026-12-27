"""Processor time and layouts of two builds of OpenNestCollision on five public jobs, old and new in turn.

    python tools/bench3dm/bench.py fetch
    python cloud/compare_speed.py OLD NEW [repeats]        folders with nfp_nest.so and nest_physics.so

One thread a run, three runs side by side. The time is that of the engine, without the exact-fit search after it.
"""
import json
import math
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
JOBS = ["swim", "gardeyn9", "bins_trousers", "three_sheet_sizes", "hides1"]


def solve(folder, name):
    sys.path[:0] = [ROOT + "/tools/bench3dm", ROOT + "/tools/validation"]
    import time

    import bench
    import bench_jobs
    import gh_solvers
    job, = bench_jobs.select(name)
    document = bench_jobs.build(bench.DATA, job)
    libraries = {"nfp": folder + "/nfp_nest.so", "physics": folder + "/nest_physics.so"}
    begin = time.process_time()
    placements, info = gh_solvers.solve(libraries, document, "collision", 1, work=4000, settings={"n_threads": 1})
    return {"seconds": time.process_time() - begin - info.get("exact_fit_cpu", 0), "layout": bench.fingerprint(placements)}


def run(task):
    out = subprocess.run([sys.executable, "-B", __file__, "--one", *task], capture_output=True, text=True, check=True,
                         env={**os.environ, "NP_THREADS": "1", "NFP_THREADS": "1"}).stdout
    return json.loads(out.split("ROW ")[1])


def main():
    old, new = map(os.path.abspath, sys.argv[1:3])
    repeats = int(sys.argv[3]) if len(sys.argv) > 3 else 3
    tasks = [(folder, job) for _ in range(repeats) for job in JOBS for folder in (old, new)]
    with ThreadPoolExecutor(3) as pool:
        rows = list(zip(tasks, pool.map(run, tasks)))
    ratios = []
    for job in JOBS:
        before, after = (min(r["seconds"] for t, r in rows if t == (folder, job)) for folder in (old, new))
        layouts = {r["layout"] for t, r in rows if t[1] == job}
        ratios.append(after / before)
        print(f"{job:20} {before:7.2f} {after:7.2f} {after / before:.3f}", "same layout" if len(layouts) == 1 else "DIFFERENT")
    print(f"geometric mean {math.exp(sum(map(math.log, ratios)) / len(ratios)):.3f}")


if __name__ == "__main__":
    if sys.argv[1] == "--one":
        print("ROW " + json.dumps(solve(*sys.argv[2:4])))
    else:
        main()
