"""Runs drive.py over versions x jobs x seeds, two at a time; rows are appended, finished rows are skipped.

    python matrix.py ROOT OUT.jsonl MODE VERSIONS JOBS SEEDS     MODE: work (fixed work) or a time limit in seconds

ROOT holds ver/<version>/ (build_versions.sh) and jobs/<job>.json (jobs.py). Fixed work is one construction and
300 moves of the layout search (NC_LS_MOVES), no time limit, one worker.
"""

import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Lock

HERE = Path(__file__).resolve().parent
root, out, mode = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3]
versions, jobs, seeds = sys.argv[4].split(","), sys.argv[5].split(","), sys.argv[6].split(",")
extra = sys.argv[7:]
done = set()
if out.exists():
    for line in out.read_text().splitlines():
        try:
            r = json.loads(line)
            done.add((r["version"], r["job"], r["seed"]))
        except ValueError:
            pass
lock = Lock()


def one(task):
    job, seed, version = task
    if (version, job, int(seed)) in done:
        return
    command = [sys.executable, "-I", str(HERE / "drive.py"), str(root / "ver" / version), str(root / "jobs" / (job + ".json")), "--seed", seed, *extra]
    command += ["--restarts", "1"] if mode == "work" else ["--seconds", mode]
    env = dict(os.environ, NC_LS_MOVES="300") if mode == "work" else dict(os.environ)
    env.update(OMP_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1")  # threads of the maths library would count as CPU time of the solve
    try:
        p = subprocess.run(command, capture_output=True, text=True, timeout=420, env=env)
        line = (
            p.stdout.strip().splitlines()[-1] if p.stdout.strip() else json.dumps({"version": version, "job": job, "seed": int(seed), "status": "crash", "note": p.stderr[-300:]})
        )
    except subprocess.TimeoutExpired:
        line = json.dumps({"version": version, "job": job, "seed": int(seed), "status": "timeout"})
    with lock:
        with open(out, "a") as stream:
            stream.write(line + "\n")


tasks = [(j, s, v) for j in jobs for s in seeds for v in versions]
with ThreadPoolExecutor(2) as pool:
    list(pool.map(one, tasks))
print("done", len(tasks))
