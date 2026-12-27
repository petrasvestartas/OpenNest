"""One solver on one few-parts job with a typed time, measured in processor time: one line of JSON per seed.

    python cloud/typed_time.py CHECKOUT BUILD SOLVER JOB SECONDS [SEEDS]

CHECKOUT and BUILD: the repository and the libraries of the version that is measured. A version without on_nest_solve (2.111) runs as its
own test program runs it: Constructive with SECONDS as its limit; OpenNest2 and Collision, which had none, with as many generations or
rounds as take about SECONDS, found with seed 9999. The clock of the engines is the processor time (bench_preload.c).
"""
import ctypes as C
import importlib.util
import json
import os
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / p) for p in ("tools/bench3dm", "tools/validation", "src/cpp/core/tests")]
import bench  # noqa: E402
import bench_jobs  # noqa: E402

START, SMALLEST = {"opennest2": 10, "collision": 4000}, {"opennest2": 1, "collision": 500}


def solvers_of(checkout):
    spec = importlib.util.spec_from_file_location("solvers", Path(checkout) / "tools/bench3dm/gh_solvers.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def timed(solve):
    start = time.process_time()
    return solve(), time.process_time() - start


def work_for(solve, solver, seconds):
    """Fixed work that takes about `seconds`: at most five trials."""
    work, best = START[solver], None
    for _ in range(5):
        _, cpu = timed(lambda: solve(9999, work, 0.0))
        if best is None or abs(cpu - seconds) < abs(best[1] - seconds):
            best = (work, cpu)
        if abs(cpu / seconds - 1) < 0.1 or (work == SMALLEST[solver] and cpu > seconds):
            break
        work = max(SMALLEST[solver], round(work * min(6.0, seconds / max(cpu, 0.01))))
    return best[0]


def new_solve(solvers, folder, job_doc, solver, seed, seconds):
    from solve_test import Options
    core = C.CDLL(str(folder / "nfp_nest.so"))
    job, options = solvers.Job(core, job_doc), Options(struct_size=C.sizeof(Options))
    core.on_nest_options_default(solvers.SOLVERS.index(solver), C.byref(options))
    options.seed, options.threads = seed, 1
    if solver == "constructive":
        options.seconds, options.rotations, options.edge_angles = seconds, 8, 1       # as the Grasshopper components set them
    else:
        options.time_limit, options.rotations = seconds, 0
    job.need(core.on_nest_solve(job.h, C.byref(options)))
    return job.result()


def main():
    checkout, build, solver, name, seconds = sys.argv[1:6]
    seconds, seeds, build = float(seconds), int((sys.argv + ["3"])[6]), Path(build).resolve()
    solvers = solvers_of(checkout)
    libraries = solvers.find_libraries(build, solver)
    if "LD_PRELOAD" not in os.environ:
        env = dict(os.environ, LD_PRELOAD=bench.preload(), BENCH_CPU_CLOCK="1", BENCH_NFP_LIB=libraries["nfp"], NP_THREADS="1", NFP_THREADS="1")
        os.execve(sys.executable, [sys.executable, "-B", *sys.argv], env)
    instance = next(i for i in bench_jobs.sets()["instances"] if i["name"] == name)
    job = bench_jobs.build(bench.DATA, instance)
    one_thread = {"workers": 1} if solver == "constructive" else {}
    old = lambda seed, work, limit: solvers.solve(libraries, job, solver, seed, work, limit, one_thread)[0]
    has_solve = hasattr(C.CDLL(libraries["nfp"]), "on_nest_solve")
    work = 0 if has_solve or solver == "constructive" else work_for(old, solver, seconds)
    for seed in range(1, seeds + 1):
        if has_solve:
            placements, cpu = timed(lambda: new_solve(solvers, build, job, solver, seed, seconds))
        else:
            placements, cpu = timed(lambda: old(seed, work, 0.0 if work else seconds))
        m = bench.measure(job, placements)
        print(json.dumps(dict(build=build.name, solver=solver, job=name, seconds=seconds, seed=seed, sheets=m["sheets"], left=m["parts"] - m["placed"],
                              valid=m["valid"], filled=m["filled"], best=instance["best"], cpu=round(cpu, 1), work=work)), flush=True)


if __name__ == "__main__":
    main()
