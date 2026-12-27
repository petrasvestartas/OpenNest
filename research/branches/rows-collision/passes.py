"""How much narrower every pass of Collision made its strip at 4000 rounds, and which steps took the time.

    python cloud/passes.py cloud/passes.jsonl --lib FOLDER [--seeds 1-3]

Collision alone (no exact fit, no search for fewer sheets, no finish), so its processor time is that of the rounds."""
import argparse
import ctypes as C
import json
import os
import re
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import measure


def one(folder, name, seed):
    core = C.CDLL(str(Path(folder, "nfp_nest.so").resolve()))
    nest = measure.gh_solvers.Job(core, measure.job_of(name))
    o = measure.Options(struct_size=C.sizeof(measure.Options))
    nest.need(core.on_nest_options_default(measure.COLLISION, C.byref(o)))
    o.seed, o.rounds, o.exact_fit, o.fewer_sheets, o.tidy = seed, 4000, 0, 0, 0
    start = time.process_time()
    nest.need(core.on_nest_solve(nest.h, C.byref(o)))
    print("ROW", round(time.process_time() - start, 2))


def run(item):
    folder, name, seed = item
    env = {**os.environ, "NP_THREADS": "1", "NFP_THREADS": "1", "OMP_NUM_THREADS": "1", "NP_EXPL_VERBOSE": "1"}
    p = subprocess.run([sys.executable, "-B", __file__, "_one", folder, name, str(seed)], env=env, capture_output=True, text=True)
    strips = []
    for number, width, limit in re.findall(r"run_strip pass (\d+)/\d+ -> width ([\d.]+) .*? limit ([\d.]+)", p.stderr):
        if number == "1":
            strips.append(dict(limit=float(limit), widths=[]))
        strips[-1]["widths"].append(float(width))
    return dict(job=name, seed=seed, cpu=float(p.stdout.split("ROW")[1]), strips=strips)


if __name__ == "__main__":
    if sys.argv[1] == "_one":
        one(sys.argv[2], sys.argv[3], int(sys.argv[4]))
        sys.exit()
    a = argparse.ArgumentParser()
    a.add_argument("out")
    a.add_argument("--lib", required=True)
    a.add_argument("--seeds", default="1-3")
    a = a.parse_args()
    names = [f"many:{k}" for k in measure.MANY] + [f"dev:{k}" for k in measure.dev()]
    with ThreadPoolExecutor(len(os.sched_getaffinity(0))) as pool, open(a.out, "w") as f:
        for r in pool.map(run, [(a.lib, n, s) for s in measure.bench.numbers(a.seeds) for n in names]):
            f.write(json.dumps(r, separators=(",", ":")) + "\n")
