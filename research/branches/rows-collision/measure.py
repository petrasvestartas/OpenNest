"""Runs OpenNestCollision through on_nest_solve on the jobs with many equal parts and the public development jobs.

    python cloud/measure.py OUT.jsonl --lib FOLDER --label main --rounds 4000,6000 [--jobs many,dev] [--seeds 1-3]
    python cloud/measure.py OUT.jsonl --lib FOLDER --label main --equal rows      with the processor time that `rows` took

FOLDER holds nfp_nest, nest_physics and nest_constructive of one version. Every solve is a process of its own on a core of its
own with one thread; it ends by work. A row that is in OUT is not made again. `cpu` is the processor time of on_nest_solve.
"""
import argparse
import ctypes as C
import json
import os
import statistics as st
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from queue import Queue
from threading import Lock

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "tools" / "bench3dm"), str(ROOT / "tools" / "validation"), str(ROOT / "src" / "cpp" / "core" / "tests")]
import bench  # noqa: E402
import bench_jobs  # noqa: E402
import collision_rows  # noqa: E402
import gh_solvers  # noqa: E402
from solve_test import Options  # noqa: E402

COLLISION = 1
MANY = ["stool_x10", "legs96", "L60", "Z40mix", "boomer50", "tri60mix", "U45half", "round_T40", "d_L_T30", "Lframe36_sq72"]


def dev():
    """Without stool_x10, which is one of the jobs with many equal parts already (same layouts)."""
    return [i["name"] for i in bench_jobs.select("dev") if i["name"] not in MANY]


def job_of(name):
    """many:NAME of collision_rows.py, dev:NAME of the benchmark."""
    kind, _, short = name.partition(":")
    if kind == "many":
        return collision_rows.jobs()[short]
    instance, = bench_jobs.select(short)
    return bench_jobs.build(bench.DATA, instance)


def one(folder, name, seed, rounds):
    job = job_of(name)
    core = C.CDLL(str(Path(folder, "nfp_nest.so").resolve()))
    nest = gh_solvers.Job(core, job)
    options = Options(struct_size=C.sizeof(Options))
    nest.need(core.on_nest_options_default(COLLISION, C.byref(options)))
    options.seed, options.rounds = seed, rounds
    start = time.process_time()
    nest.need(core.on_nest_solve(nest.h, C.byref(options)))
    cpu = time.process_time() - start
    placements = nest.result()
    m = bench.measure(job, placements)
    row = {k: m[k] for k in ("valid", "complete", "filled", "sheets", "placed", "parts")}
    print("ROW " + json.dumps({**row, "cpu": round(cpu, 2), "layout": bench.fingerprint(placements), "clock_ended": core.on_nest_message(nest.h, 0, None)}))


def equal_rounds(rows, reference, label, name, seed):
    """Rounds with which `label` takes the processor time of `reference`, on the line between the two runs next to it."""
    own = lambda who: [r for r in rows if r["label"] == who and r["job"] == name and "cpu" in r]
    wanted = st.fmean(r["cpu"] for r in own(reference) if r["seed"] == seed)
    points = {}
    for r in own(label):
        points.setdefault(r["rounds"], []).append(r["cpu"])
    line = sorted((k, st.fmean(v)) for k, v in points.items())
    # the seed's own run at 4000 rounds fixes the height of the line, the mean of the seeds its slope
    shift = st.fmean(r["cpu"] for r in own(label) if r["seed"] == seed and r["rounds"] == 4000) - dict(line)[4000]
    if line[-1][1] <= line[0][1]:        # the searches after Collision take most of the time: no line, so in proportion
        return max(4000, round(40 * wanted / (dict(line)[4000] + shift)) * 100)
    (a, ta), (b, tb) = next(((p, q) for p, q in zip(line, line[1:]) if q[1] + shift >= wanted), (line[0], line[-1]))
    return max(4000, round((a + (wanted - ta - shift) / max(tb - ta, 1e-6) * (b - a)) / 100) * 100)


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("out", type=Path)
    a.add_argument("--lib", required=True)
    a.add_argument("--label", required=True)
    a.add_argument("--rounds", default="4000")
    a.add_argument("--equal", default="", help="label whose processor time is wanted, instead of --rounds")
    a.add_argument("--jobs", default="many,dev", help="many, dev or names such as many:L60,dev:swim")
    a.add_argument("--seeds", default="1-3")
    a = a.parse_args()
    names = []
    for n in a.jobs.split(","):
        names += [f"many:{k}" for k in MANY] if n == "many" else [f"dev:{k}" for k in dev()] if n == "dev" else [n]
    rows = [json.loads(line) for line in a.out.read_text().splitlines()] if a.out.exists() else []
    done = {(r["label"], r["job"], r["seed"], r["asked"]) for r in rows if "cpu" in r}
    todo = []
    for seed in bench.numbers(a.seeds):
        for n in names:
            for asked in [f"as {a.equal}"] if a.equal else a.rounds.split(","):
                rounds = equal_rounds(rows, a.equal, a.label, n, seed) if a.equal else int(asked)
                if (a.label, n, seed, asked) not in done:
                    todo.append((n, seed, asked, rounds))
    cores, lock = Queue(), Lock()
    for c in sorted(os.sched_getaffinity(0)):
        cores.put(c)
    env = {**os.environ, "NP_THREADS": "1", "NFP_THREADS": "1", "OMP_NUM_THREADS": "1", "OPENBLAS_NUM_THREADS": "1"}

    def run(item):
        name, seed, asked, rounds = item
        core = cores.get()
        try:
            p = subprocess.run(["taskset", "-c", str(core), sys.executable, "-B", __file__, "_one", a.lib, name, str(seed), str(rounds)], env=env,
                               capture_output=True, text=True)
        finally:
            cores.put(core)
        found = next((json.loads(x[4:]) for x in p.stdout.splitlines() if x.startswith("ROW ")), {"error": f"exit {p.returncode} " + p.stderr[-200:]})
        row = dict(label=a.label, job=name, seed=seed, asked=asked, rounds=rounds, **found)
        with lock, a.out.open("a") as f:
            f.write(json.dumps(row, separators=(",", ":")) + "\n")
        return row

    with ThreadPoolExecutor(cores.qsize()) as pool:
        for r in pool.map(run, todo):
            print(r["label"], r["job"], r["seed"], r["rounds"], r.get("filled"), r.get("sheets"), r.get("cpu"), r.get("error", ""), flush=True)


if __name__ == "__main__":
    if sys.argv[1:2] == ["_one"]:
        one(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]))
    else:
        main()
