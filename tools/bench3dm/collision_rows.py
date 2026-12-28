"""Do regular rows after OpenNestCollision pay? Builds the engines and measures, from a clean clone:

    python tools/bench3dm/collision_rows.py result.jsonl            # 10 jobs, 3 seeds; one processor core for each job at a time
    python tools/bench3dm/collision_rows.py result.jsonl --quick    # two jobs with few rounds: does everything work?
    python tools/bench3dm/collision_rows.py result.jsonl --summary  # only read the file

Needs git, cmake, a C++ compiler and Python 3.10 or newer; numpy is put into build/collision_rows when it is missing.
Everything is in the one file: a line on the computer and the commit, a line per job and seed, the summary at the end.
Started again with the same file, it goes on where it stopped.

Three solves for each job and seed, one thread each:
  plain  Collision with 4000 rounds, as it is now
  rows   the same and then regular rows of many equal parts (on_nest_exact_fit, tidy bit 4)
  equal  Collision without rows, with more rounds, so that it has the processor time of `rows`
`rows` has to beat `equal`. The number compared is `filled` of bench.py: area of the parts in percent of the material used.
The jobs are made here; two use the stool of the public OpenCutList jobs, which bench_jobs.py loads and checks against its sum.
"""

import argparse
import importlib.util
import json
import math
import os
import platform
import shutil
import statistics as st
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from queue import Queue

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
WORK = ROOT / "build" / "collision_rows"
PACKAGES = WORK / "packages"
ENGINES = {"nfp": ("src/cpp/nfp", "nfp_nest"), "physics": ("src/cpp/collision", "nest_physics")}
ROUNDS = 4000


# ---- jobs ----------------------------------------------------------------------------------------
def rect(w, h, x=0, y=0):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


def circle(x, y, r, n=48):
    return [
        [x + r * math.cos(2 * math.pi * k / n), y + r * math.sin(2 * math.pi * k / n)]
        for k in range(n)
    ]


def bow(outer, inner, degrees, n=30):
    turns = [math.radians(degrees) * k / n for k in range(n + 1)]
    return [[outer * math.cos(t), outer * math.sin(t)] for t in turns] + [
        [inner * math.cos(t), inner * math.sin(t)] for t in reversed(turns)
    ]


L = [[0, 0], [180, 0], [180, 35], [35, 35], [35, 140], [0, 140]]
U = [[0, 0], [160, 0], [160, 110], [130, 110], [130, 28], [30, 28], [30, 110], [0, 110]]
T = [[60, 0], [95, 0], [95, 120], [155, 120], [155, 155], [0, 155], [0, 120], [60, 120]]
Z = [[0, 0], [110, 0], [110, 120], [180, 120], [180, 150], [80, 150], [80, 30], [0, 30]]
TRIANGLE = [[0, 0], [170, 0], [50, 120]]
FRAME = [[0, 0], [220, 0], [220, 90], [90, 90], [90, 220], [0, 220]]
L_SHEET = [[0, 0], [1300, 0], [1300, 500], [600, 500], [600, 1000], [0, 1000]]
MIX = [(rect(130, 60), 6), (circle(0, 0, 55), 6), ([[0, 0], [200, 0], [160, 90], [30, 110]], 4)]
MIX2 = [
    (rect(200, 80), 4),
    ([[0, 0], [160, 0], [0, 130]], 4),
    (circle(0, 0, 55, 30), 4),
    ([[0, 0], [90, 20], [70, 120], [-10, 90]], 4),
]


def job(name, parts, sheet=None, count=12):
    """parts: (outline, copies[, rotations[, holes]])."""
    rows = [
        dict(
            id=i,
            outer=[list(map(float, q)) for q in p[0]],
            qty=p[1],
            rotations=p[2] if len(p) > 2 else 4,
            holes=p[3] if len(p) > 3 else [],
        )
        for i, p in enumerate(parts)
    ]

    return dict(
        schema="opennest.job/1",
        name=name,
        measure="sheets",
        units="mm",
        spacing=3,
        margin=3,
        parts=rows,
        sheets=[
            dict(
                count=count, outer=[list(map(float, q)) for q in sheet or rect(1000, 700)], holes=[]
            )
        ],
    )


def jobs():
    holes = [[[x, y], [x, y + 60], [x + 60, y + 60], [x + 60, y]] for x, y in ((15, 15), (140, 15))]
    made = [
        job("L60", [(L, 60)]),
        job("Z40mix", [(Z, 40)] + MIX),
        job("boomer50", [(bow(150, 100, 110), 50, 0)]),
        job("tri60mix", [(TRIANGLE, 60)] + MIX),
        job("U45half", [(U, 45, 2)]),
        job("round_T40", [(T, 40)], circle(500, 500, 500, 72), 8),
        job("d_L_T30", [(T, 30)] + MIX2, L_SHEET, 8),
        job("Lframe36_sq72", [(FRAME, 36, 4, holes), (rect(52, 52), 72)], rect(1400, 900), 8),
    ]
    import bench_jobs

    (instance,) = bench_jobs.select("stool_x10")
    data = os.environ.get("OPENNEST_BENCH_DATA") or str(ROOT / "build" / "bench_data")
    bench_jobs.fetch(data, [instance])
    stool = bench_jobs.build(data, instance)
    stool["sheets"] = [dict(stool["sheets"][0], count=4)]
    legs = json.loads(json.dumps(stool))
    legs["parts"] = [dict(legs["parts"][0], qty=96)]
    legs["sheets"][0]["count"] = 5

    return {"stool_x10": stool, "legs96": legs, **{j["name"]: j for j in made}}


# ---- one job and seed, in a process of its own ---------------------------------------------------
def one(name, seed, rounds):
    import bench
    import gh_solvers

    j = jobs()[name]
    libraries = gh_solvers.find_libraries(WORK, "collision")

    def solve(budget, rows):
        import time

        start = time.process_time()
        placements, info = gh_solvers.solve(
            libraries,
            json.loads(json.dumps(j)),
            "collision",
            seed,
            work=budget,
            settings=dict(rows=rows, n_threads=1),
        )
        cpu = time.process_time() - start
        m = bench.measure(j, placements)

        return {
            **{k: m[k] for k in ("filled", "sheets", "placed", "parts", "valid")},
            "cpu": round(cpu, 2),
            "after": round(info.get("exact_fit_cpu", 0), 2),
            "budget": budget,
            "layout": bench.fingerprint(placements),
        }

    rows = solve(rounds, 1)
    plain = solve(rounds, 0)
    budget, equal = rounds, plain
    each = (
        max(0.1, plain["cpu"] - plain["after"]) / rounds
    )  # seconds of a round, at first with what comes before and after

    for _ in range(3):
        if equal["cpu"] >= 0.95 * rows["cpu"]:
            break

        budget += math.ceil((rows["cpu"] - equal["cpu"]) / each)
        equal = solve(budget, 0)

        if equal["cpu"] > plain["cpu"]:
            each = (equal["cpu"] - plain["cpu"]) / (budget - rounds)

    print(
        "ROW "
        + json.dumps(dict(job=name, seed=seed, rounds=rounds, plain=plain, rows=rows, equal=equal))
    )


# ---- building and running ------------------------------------------------------------------------
def prepare(processes):
    lacks = [t for t in ("git", "cmake") if not shutil.which(t)]

    if lacks:
        sys.exit("Please install: " + ", ".join(lacks))

    if importlib.util.find_spec("numpy") is None and not (PACKAGES / "numpy").exists():
        ways = (
            [["uv", "pip", "install", "-q", "--python", sys.executable]]
            if shutil.which("uv")
            else []
        )
        ways += (
            [[sys.executable, "-m", "pip", "install", "-q"]]
            if importlib.util.find_spec("pip")
            else []
        )

        if not any(
            subprocess.run([*w, "--target", str(PACKAGES), "numpy"]).returncode == 0 for w in ways
        ):
            sys.exit("Please install numpy, for example: apt install python3-numpy")

    for key, (source, target) in ENGINES.items():
        for command in (
            [
                "cmake",
                "-S",
                str(ROOT / source),
                "-B",
                str(WORK / key),
                "-DCMAKE_BUILD_TYPE=Release",
            ],
            [
                "cmake",
                "--build",
                str(WORK / key),
                "--config",
                "Release",
                "--target",
                target,
                "--parallel",
                str(processes),
            ],
        ):
            p = subprocess.run(command, capture_output=True, text=True)

            if p.returncode:
                sys.exit(" ".join(command) + "\n" + (p.stdout + p.stderr)[-3000:])


def summary(rows):
    print(
        f"{'job':<15}{'seeds':>5}{'plain':>8}{'rows':>8}{'equal':>8}{'gain':>7}{'sheets':>14}{'cpu s':>16}   (medians)"
    )
    gains, only = {}, {}

    for name in dict.fromkeys(r["job"] for r in rows):
        own = [r for r in rows if r["job"] == name]

        def mid(k, f):
            return st.median(r[k][f] for r in own)

        gains[name] = st.median(r["rows"]["filled"] - r["equal"]["filled"] for r in own)
        # rows only where the search after Collision has not run anyway: else the plain layout
        # counts
        only[name] = st.median(
            (r["rows"] if r["plain"]["after"] < 0.05 else r["plain"])["filled"]
            - r["equal"]["filled"]
            for r in own
        )
        print(
            f"{name:<15}{len(own):>5}"
            + "".join(f"{mid(k, 'filled'):8.2f}" for k in ("plain", "rows", "equal"))
            + f"{gains[name]:+7.2f}   "
            + "/".join(f"{mid(k, 'sheets'):g}" for k in ("plain", "rows", "equal")).rjust(11)
            + "  "
            + "/".join(f"{mid(k, 'cpu'):.0f}" for k in ("plain", "rows", "equal")).rjust(14)
        )

    ordered = sorted(gains.values(), reverse=True)
    bad = [
        f"{r['job']} {r['seed']} {k}"
        for r in rows
        for k in ("plain", "rows", "equal")
        if not r[k]["valid"] or r[k]["placed"] < r[k]["parts"]
    ]
    out = dict(
        kind="summary",
        jobs=len(gains),
        solves=len(rows),
        mean_gain=round(st.mean(ordered), 3),
        better=sum(g > 0.05 for g in ordered),
        worse=sum(g < -0.05 for g in ordered),
        mean_without_best_two=round(st.mean(ordered[2:]), 3) if len(ordered) > 2 else None,
        mean_gain_rows_only_when_nothing_to_save=round(st.mean(only.values()), 3),
        invalid_or_parts_left=bad,
    )
    print(json.dumps(out, indent=1))

    return out


def main():
    a = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    a.add_argument("file", type=Path)
    a.add_argument("--seeds", type=int, default=3)
    a.add_argument(
        "--at-once",
        type=int,
        default=max(1, (os.cpu_count() or 2) // 2),
        help="solves at a time, each on a core of its own (default: half of the cores)",
    )
    a.add_argument("--jobs", default="", help="names separated by commas (default: all)")
    a.add_argument("--quick", action="store_true")
    a.add_argument("--summary", action="store_true")
    a.add_argument("--one", nargs=3, metavar=("JOB", "SEED", "ROUNDS"), help=argparse.SUPPRESS)
    args = a.parse_args()
    sys.path[:0] = [str(HERE), str(ROOT / "tools" / "validation")]

    if args.one:
        return one(args.one[0], int(args.one[1]), int(args.one[2]))

    rounds = 100 if args.quick else ROUNDS
    lines = (
        [json.loads(line) for line in args.file.read_text().splitlines() if line.endswith("}")]
        if args.file.exists()
        else []
    )
    rows = [r for r in lines if "job" in r and r["rounds"] == rounds]

    if args.summary:
        return summary(rows) and None

    prepare(args.at_once)

    if args.file.exists() and not args.file.read_text().endswith(
        "\n"
    ):  # stopped while it wrote a line
        with args.file.open("a") as f:
            f.write("\n")

    def add(line):
        with args.file.open("a") as f:
            f.write(json.dumps(line) + "\n")

    commit = subprocess.run(
        ["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True
    ).stdout.strip()
    commits = {r["commit"] for r in lines if r.get("kind") == "computer"}

    if commits - {commit}:
        sys.exit("The file has rows of another commit. Please give a new file.")

    model = (
        next(
            (
                line.split(":")[1].strip()
                for line in Path("/proc/cpuinfo").read_text().splitlines()
                if line.startswith("model name")
            ),
            "",
        )
        if Path("/proc/cpuinfo").exists()
        else platform.processor()
    )
    add(
        dict(
            kind="computer",
            commit=commit,
            system=platform.system(),
            processor=model,
            cores=os.cpu_count(),
            at_once=args.at_once,
        )
    )
    names = (
        args.jobs.split(",")
        if args.jobs
        else ["legs96", "L60"]
        if args.quick
        else [
            "stool_x10",
            "legs96",
            "L60",
            "Z40mix",
            "boomer50",
            "tri60mix",
            "U45half",
            "round_T40",
            "d_L_T30",
            "Lframe36_sq72",
        ]
    )
    done = {(r["job"], r["seed"]) for r in rows}
    todo = [
        (n, s)
        for s in range(1, 1 + (1 if args.quick else args.seeds))
        for n in names
        if (n, s) not in done
    ]
    cores = Queue()

    for c in (
        sorted(os.sched_getaffinity(0))
        if hasattr(os, "sched_getaffinity")
        else [None] * args.at_once
    )[: args.at_once]:
        cores.put(c)

    env = dict(
        os.environ,
        NFP_THREADS="1",
        NP_WORKERS="1",
        OMP_NUM_THREADS="1",
        OPENBLAS_NUM_THREADS="1",
        PYTHONPATH=os.pathsep.join([*filter(None, [os.environ.get("PYTHONPATH")]), str(PACKAGES)]),
    )
    failed = []

    def run(item):
        core = cores.get()

        try:
            pin = (lambda: os.sched_setaffinity(0, {core})) if core is not None else None
            p = subprocess.run(
                [
                    sys.executable,
                    str(Path(__file__).resolve()),
                    str(args.file),
                    "--one",
                    item[0],
                    str(item[1]),
                    str(rounds),
                ],
                capture_output=True,
                text=True,
                env=env,
                preexec_fn=pin,
            )
        finally:
            cores.put(core)

        return (
            item,
            next(
                (json.loads(line[4:]) for line in p.stdout.splitlines() if line.startswith("ROW ")),
                None,
            ),
            p.stderr[-500:],
        )

    with ThreadPoolExecutor(args.at_once) as pool:
        for (name, seed), row, error in pool.map(run, todo):
            if row is None:
                failed.append(f"{name} {seed}")
                add(dict(kind="failed", name=name, seed=seed, error=error.replace(str(ROOT), "")))
                print(f"{name} seed {seed} FAILED\n{error}", flush=True)
                continue

            rows.append(row)
            add(row)
            print(
                f"{name} seed {seed}: "
                + ", ".join(
                    f"{k} {row[k]['filled']:.2f} ({row[k]['cpu']:.0f} s)"
                    for k in ("plain", "rows", "equal")
                ),
                flush=True,
            )

    if rows:
        add(dict(summary(rows), rounds=rounds, failed=failed))

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
