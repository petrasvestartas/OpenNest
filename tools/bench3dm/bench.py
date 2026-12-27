"""The fair test of the three 2D solvers. Read "The fair test" in README.md first.

    python bench.py list                                              the 24 development and 16 held-out instances
    python bench.py fetch   [--data DIR]                              download the instances
    python bench.py compare --a BUILD --b BUILD --solver collision --work 4000 [--quick]     old against new, verdict
    python bench.py run     --lib BUILD --solver opennest2 --cpu 5,20,60 --out rows.jsonl    one engine, several budgets
    python bench.py sparrow --bin SPARROW --cpu 20 --out rows.jsonl   the free program sparrow on the strips
    python bench.py table   rows.jsonl [more.jsonl ...]               best / mean / worst per instance and engine

BUILD is a folder that holds nfp_nest, nest_physics and nest_constructive (for example build/tests).
"""

import argparse
import hashlib
import json
import math
import os
import random
import re
import shutil
import statistics as st
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Lock

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path[:0] = [str(HERE), str(ROOT / "tools" / "validation")]
import bench_jobs  # noqa: E402
import gh_solvers  # noqa: E402
import layout_validator  # noqa: E402

DATA = os.environ.get("OPENNEST_BENCH_DATA") or str(ROOT / "build" / "bench_data")
START = {
    "opennest2": 10,
    "collision": 4000,
}  # the defaults of the components; first guess for --cpu
SMALLEST = {
    "opennest2": 1,
    "collision": 500,
}  # below 500 rounds Collision only makes a rough preview
QUICK_WORK = {"opennest2": 4, "collision": 500}  # Constructive: 3 s of processor time


# ----------------------------------------------------------------------------------------------- measuring
def measure(job, placements, tol=1e-6):
    """Checks a layout on the outlines as drawn and measures it. `filled` = 100 x area of the parts / material used.

    Material used: every used sheet in full, but of the emptiest one only the part that has to be cut off (the smaller
    of full height x used length and full width x used height); of a strip the used length. When parts are left out, no
    rest is kept and each of them counts as three times its area of material, so that leaving out never pays."""
    sheets = [s for s in job["sheets"] for _ in range(s["count"])]
    size = (
        max(max(v) - min(v) for s in sheets for v in zip(*s["outer"]))
        if job["measure"] == "sheets"
        else bench_jobs.HEIGHT
    )
    verdict = layout_validator.validate(
        job,
        {"schema": "opennest.result/1", "status": "ok", "placements": placements},
        tol=tol * size,
    )
    parts = {p["id"]: p for p in job["parts"]}
    total = sum(bench_jobs.part_area(p) * p["qty"] for p in job["parts"])
    placed, boxes = 0.0, {}

    for r in placements:
        if not 0 <= r["sheet"] < len(sheets):
            continue

        p, c, s = parts[r["part"]], math.cos(r["angle"]), math.sin(r["angle"])
        flip = -1.0 if r.get("mirrored") else 1.0
        xs = [c * flip * x - s * y + r["tx"] for x, y in p["outer"]]
        ys = [s * flip * x + c * y + r["ty"] for x, y in p["outer"]]
        b = boxes.setdefault(r["sheet"], [math.inf, math.inf, -math.inf, -math.inf])
        b[:] = min(b[0], *xs), min(b[1], *ys), max(b[2], *xs), max(b[3], *ys)
        placed += bench_jobs.part_area(p)

    material, shares = 0.0, []

    for k, b in boxes.items():
        xs, ys = zip(*sheets[k]["outer"])
        w, h = max(xs) - min(xs), max(ys) - min(ys)
        across = (
            min(max(b[2] - min(xs), 0.0), max(max(xs) - b[0], 0.0)) / w
        )  # the rest may lie on either side
        up = min(max(b[3] - min(ys), 0.0), max(max(ys) - b[1], 0.0)) / h
        usable = abs(bench_jobs.area(sheets[k]["outer"])) - sum(
            abs(bench_jobs.area(q)) for q in sheets[k]["holes"]
        )

        if job["measure"] == "length":
            across = up = max(b[2] - min(xs), 0.0) / w

        shares.append((usable * (1.0 - min(1.0, across, up)), usable))
        material += usable

    if verdict["placed"] == verdict["required"]:
        material -= max(shares, default=(0.0, 0.0))[0]  # one rest is kept: the largest

    material += 3.0 * max(0.0, total - placed)

    return {
        "valid": bool(verdict["valid"]),
        "complete": bool(verdict["complete"]),
        "filled": round(100.0 * total / material, 4) if material else 0.0,
        "sheets": len(boxes),
        "placed": verdict["placed"],
        "parts": verdict["required"],
        "violations": verdict["violation_counts"],
        "shortfall": verdict["worst_shortfall"],
    }


def fingerprint(placements):
    return hashlib.sha256(json.dumps(placements, sort_keys=True).encode()).hexdigest()[:16]


def one(spec):
    """In a process of its own: solve, check, print one row."""

    if spec["core"] is not None:  # before the solver counts the cores
        os.sched_setaffinity(0, {spec["core"]})

    (instance,) = bench_jobs.select(spec["instance"])
    job = bench_jobs.build(spec["data"], instance)
    settings = dict(spec["settings"])
    broken = settings.pop("break_layout", None)  # for the tests of this program
    start = time.process_time()
    placements, info = gh_solvers.solve(
        spec["libraries"],
        job,
        spec["solver"],
        spec["seed"],
        spec["work"],
        spec["seconds"],
        settings,
    )
    cpu = time.process_time() - start

    if broken:
        a, b = [r for r in placements if r["sheet"] == 0][:2]
        b.update(tx=a["tx"], ty=a["ty"])

    if spec.get("keep"):
        folder = Path(spec["keep"])
        folder.mkdir(parents=True, exist_ok=True)
        (folder / f"{spec['label']}_{spec['instance']}_{spec['seed']}.json").write_text(
            json.dumps({"job": job, "placements": placements})
        )

    more = {k: job[k] for k in ("bound", "best") if k in job}
    print(
        "ROW "
        + json.dumps(
            {
                **measure(job, placements),
                **more,
                "cpu": round(cpu, 3),
                "layout": fingerprint(placements),
                "info": info,
            }
        )
    )


# ------------------------------------------------------------------------------------------------- running
class Cores:
    """Gives every run one processor core of its own: the least busy one that is free."""

    def __init__(self):
        self.lock, self.taken = Lock(), set()
        self.last = self.read()

    @staticmethod
    def read():
        try:
            lines = [
                x.split()
                for x in Path("/proc/stat").read_text().splitlines()
                if re.match(r"cpu\d", x)
            ]
        except OSError:
            return {}

        return {int(x[0][3:]): (int(x[4]) + int(x[5]), sum(map(int, x[1:9]))) for x in lines}

    def take(self):
        if not hasattr(os, "sched_getaffinity"):
            return None

        with self.lock:
            now = self.read()
            idle = {
                c: (now[c][0] - self.last[c][0]) / max(1, now[c][1] - self.last[c][1])
                for c in now
                if c in self.last
            }

            if any(now[c][1] - self.last[c][1] > 100 for c in idle):
                self.last = now

            core = max(
                (c for c in os.sched_getaffinity(0) if c not in self.taken),
                key=lambda c: (idle.get(c, 0), random.random()),
            )
            self.taken.add(core)

            return core

    def give_back(self, core):
        with self.lock:
            self.taken.discard(core)


class Engine:
    def __init__(self, label, folder, solver, settings=(), env=()):
        self.label, self.solver = label, solver
        self.libraries = gh_solvers.find_libraries(folder, solver)
        self.settings = dict(x.split("=", 1) for x in settings)
        self.env = dict(x.split("=", 1) for x in env)
        files = "".join(
            hashlib.sha256(Path(p).read_bytes()).hexdigest() for p in self.libraries.values()
        )
        self.key = hashlib.sha256(
            (
                files
                + json.dumps([solver, sorted(self.settings.items()), sorted(self.env.items())])
            ).encode()
        ).hexdigest()[:12]


def preload():
    """bench_preload.so, built once. None where it cannot be built: then only fixed work can be measured."""
    source = HERE / "bench_preload.c"
    target = (
        ROOT
        / "build"
        / "bench"
        / f"preload_{hashlib.sha256(source.read_bytes()).hexdigest()[:10]}.so"
    )

    if not sys.platform.startswith("linux") or not (target.exists() or shutil.which("gcc")):
        return None

    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        part = target.with_suffix(f".{os.getpid()}")
        subprocess.run(
            ["gcc", "-O2", "-Wall", "-shared", "-fPIC", "-o", str(part), str(source), "-ldl"],
            check=True,
        )
        part.replace(target)

    return str(target)


class Runner:
    """Runs solves in processes of their own. Rows go to a file; a run that is already there is not repeated."""

    def __init__(self, out, data, jobs, max_wall, keep=None):
        self.out, self.data, self.max_wall, self.keep = (
            Path(out) if out else None,
            str(Path(data).resolve()),
            max_wall,
            keep,
        )
        self.cores, self.lock, self.preload = Cores(), Lock(), preload()
        self.pool = ThreadPoolExecutor(jobs)
        self.rows, self.trials = {}, {}
        self.versions = {i["name"]: i.get("version", 1) for i in bench_jobs.sets()["instances"]}

        if self.out and self.out.exists():
            for line in self.out.read_text().splitlines():
                try:
                    r = json.loads(line)

                    if r.get("version", 1) != self.versions.get(
                        r["instance"], 1
                    ):  # the instance has changed since
                        continue

                    self.rows[(r["engine"], r["instance"], r["seed"], r["budget"])] = r
                except (ValueError, KeyError):
                    continue

    def solve(self, engine, instance, seed, budget, work, seconds):
        key = (engine.key, instance, seed, budget)

        if key in self.rows:
            return self.rows[key] | {"label": engine.label}

        spec = {
            "instance": instance,
            "data": self.data,
            "libraries": engine.libraries,
            "solver": engine.solver,
            "seed": seed,
            "work": work,
            "seconds": seconds,
            "settings": engine.settings,
            "keep": self.keep,
            "label": engine.label,
        }
        # NP_WORKERS (attempts per round) stays as it is: it changes the layout. NP_THREADS does
        # not.
        env = {
            "PATH": os.environ.get("PATH", ""),
            "NP_THREADS": "1",
            "NFP_THREADS": "1",
            "OMP_NUM_THREADS": "1",
            "OPENBLAS_NUM_THREADS": "1",
            **engine.env,
        }
        extra = [k for k in engine.settings if k in gh_solvers.NFP_OPTIONS]

        if (seconds or extra) and not self.preload:
            raise SystemExit(
                "processor-time limits and the settings "
                + ", ".join(gh_solvers.NFP_OPTIONS)
                + " need Linux and gcc"
            )

        if seconds or extra:
            env |= {
                "LD_PRELOAD": self.preload,
                "BENCH_CPU_CLOCK": "1" if seconds else "0",
                "BENCH_NFP_LIB": engine.libraries["nfp"],
            }

        core, start = self.cores.take(), time.monotonic()
        spec["core"] = core

        try:
            p = subprocess.run(
                [sys.executable, "-B", "-I", __file__, "_one", json.dumps(spec)],
                env=env,
                capture_output=True,
                text=True,
                timeout=self.max_wall,
            )
            found = [x[4:] for x in p.stdout.splitlines() if x.startswith("ROW ")]
            error = f"exit {p.returncode}: " + " ".join(p.stderr.strip().splitlines()[-1:])
        except subprocess.TimeoutExpired:
            found, error = [], f"no result after {self.max_wall:g} s"
        finally:
            self.cores.give_back(core)

        row = (
            json.loads(found[0])
            if found
            else {
                "valid": False,
                "complete": False,
                "filled": 0.0,
                "sheets": 0,
                "placed": 0,
                "parts": 0,
                "cpu": 0.0,
                "violations": {"no_result": 1},
                "layout": "",
                "info": {"error": error},
            }
        )
        row = {
            "engine": engine.key,
            "label": engine.label,
            "solver": engine.solver,
            "instance": instance,
            "seed": seed,
            "budget": budget,
            "work": work,
            "version": self.versions.get(instance, 1),
            **row,
            "wall": round(time.monotonic() - start, 2),
        }
        self.store(row)

        return row

    def store(self, row):
        with self.lock:
            self.rows[(row["engine"], row["instance"], row["seed"], row["budget"])] = row

            if self.out:
                self.out.parent.mkdir(parents=True, exist_ok=True)

                with self.out.open("a") as f:
                    f.write(json.dumps(row) + "\n")

    def work_for(self, engine, instance, cpu):
        """Generations or rounds that take about `cpu` seconds of processor time, from up to six trial runs (within 15 %)."""

        with self.lock:
            trial = self.trials.setdefault((engine.key, instance, cpu), Lock())

        with trial:
            return self.calibrated(engine, instance, cpu)

    def calibrated(self, engine, instance, cpu):
        smallest, tried = SMALLEST[engine.solver], []
        w = START[engine.solver] if cpu >= 5 else smallest

        for _ in range(6):
            trial = self.solve(engine, instance, 9999, f"trial {w}", w, 0.0)
            c = (
                max(trial["cpu"], 0.01) if trial["layout"] else math.inf
            )  # no layout within --max-wall
            tried.append((w, c))

            if abs(c / cpu - 1) < 0.15 or (w == smallest and c > cpu):
                break

            below, above = [t for t in tried if t[1] <= cpu], [t for t in tried if t[1] > cpu]
            lo, hi = max(below, default=None), min(above, default=None)

            if c == math.inf:
                w = (lo[0] + w) / 2 if lo else w / 8
            elif lo and hi and lo[0] < hi[0] and hi[1] < math.inf:  # between the two nearest trials
                w = lo[0] + (hi[0] - lo[0]) * (cpu - lo[1]) / (hi[1] - lo[1])
            else:
                w = w * min(cpu / c, 4.0)  # in steps: the cost of a round is not constant

            w = max(smallest, round(w))
            ends = (
                len(below) > 1
                and max(below)[0] >= 2 * sorted(below)[-2][0]
                and max(below)[1] < 1.1 * sorted(below)[-2][1]
            )

            if ends or w in [t[0] for t in tried]:  # the solver stops by itself before the budget
                break

        return min(tried, key=lambda t: (abs(math.log(t[1] / cpu)), -t[0]))[0]

    def budgeted(self, engine, instance, seed, work, cpu):
        """One run with fixed work, or with `cpu` seconds of processor time."""

        if work:
            return self.solve(engine, instance, seed, f"{work:g}", work, 0.0)

        if engine.solver == "constructive":
            return self.solve(engine, instance, seed, f"{cpu:g} s", 0, cpu)

        return self.solve(
            engine, instance, seed, f"{cpu:g} s", self.work_for(engine, instance, cpu), 0.0
        )


# ---------------------------------------------------------------------------------------------- statistics
LIMIT = math.log(19)  # both kinds of error 5 %


def judge(pairs, passes, gain=0.5, simplify=False, least=5, last=True, samples=4000):
    """Verdict on complete passes. pairs: {instance: [difference per seed]}, in points of `filled`, new minus old.

    Sequential test on the mean over all instances: H0 no gain, H1 a gain of `gain` points (simplify: H0 a loss of `gain`,
    H1 no change). The spread is estimated from the seeds of each instance. The interval takes the instances as
    a sample: 95 % bootstrap over the means of the instances. "keep" needs the sequential test, at least `least` seeds,
    an interval above 0 (simplify: above -gain), half the gain without the best instance, and no instance more than 2
    points worse."""
    low, high = (-gain, 0.0) if simplify else (0.0, gain)
    means = {k: st.fmean(v) for k, v in pairs.items()}
    mean, n = st.fmean(means.values()), len(means)
    spread = st.fmean([st.variance(v) for v in pairs.values() if len(v) > 1] or [math.inf])
    variance = max(spread / (n * passes), 1e-6)  # of the overall mean
    llr = (high - low) * (mean - (low + high) / 2) / variance
    rng, values = random.Random(1), list(means.values())
    boot = sorted(st.fmean(rng.choices(values, k=n)) for _ in range(samples))
    interval = (boot[samples // 40], boot[-1 - samples // 40])
    worst = min(means, key=means.get)
    result = {
        "mean": mean,
        "interval": interval,
        "worst": (worst, means[worst]),
        "llr": llr,
        "passes": passes,
        "verdict": "not sure",
        "why": "",
    }

    if llr <= -LIMIT:
        result.update(verdict="drop", why="no gain" if mean > -gain / 2 else "worse")
    elif means[worst] < -2.0 and passes >= least:
        result.update(verdict="drop", why=f"{worst} loses more than 2 points")
    elif llr >= LIMIT and passes >= least:
        rest = st.fmean(sorted(values)[:-1]) if n > 1 else mean

        if interval[0] > (-gain if simplify else 0.0) and rest >= (low + high) / 2:
            result.update(verdict="keep")
        else:
            result.update(why="the gain comes from a few instances only")
    elif last:
        result.update(why="the gain is not proven")

    return result


def compare(
    runner,
    a,
    b,
    instances,
    work,
    cpu,
    max_seeds,
    first_seed,
    shift,
    quick,
    simplify,
    gain,
    full_length,
    say=print,
):
    names = [i["name"] for i in instances]
    pairs, rows, lost, verdict = {n: [] for n in names}, {"a": [], "b": []}, [], None
    both = []

    for k in range(max_seeds):
        seed = first_seed + k
        futures = {}

        for j, n in enumerate(names):  # old and new alternate, and so does who is first
            order = [("a", a, seed), ("b", b, seed + shift)]

            for side, engine, s in order if (j + k) % 2 else order[::-1]:
                futures[(side, n)] = runner.pool.submit(runner.budgeted, engine, n, s, work, cpu)

        for n in names:
            ra, rb = futures[("a", n)].result(), futures[("b", n)].result()
            rows["a"].append(ra)
            rows["b"].append(rb)

            if (
                not ra["layout"] and not rb["layout"]
            ):  # neither engine gave a layout: says nothing about the change
                both.append(
                    f"{n} seed {seed}: no layout from A nor from B, left out of the comparison"
                )
                continue

            pairs[n].append(rb["filled"] - ra["filled"])

            if not rb["valid"]:
                also = "" if ra["valid"] else ", nor with A"
                lost.append(
                    f"{n} seed {rb['seed']} is not valid with B{also} ({', '.join(rb['violations'])}, short by {rb.get('shortfall', 0):.2g})"
                )
            elif ra["complete"] and not rb["complete"]:
                lost.append(f"{n} seed {rb['seed']}: parts left out with B only")

        if not any(pairs.values()):
            raise SystemExit("no layout from either engine")

        verdict = judge(
            {n: v for n, v in pairs.items() if v},
            k + 1,
            gain,
            simplify,
            2 if simplify and same(rows) else 5,
            k + 1 == max_seeds,
        )
        say(
            f"pass {k + 1}: mean {verdict['mean']:+.2f} points, evidence {verdict['llr']:+.1f} (keep at +2.9, drop at -2.9)",
            flush=True,
        )

        if lost:
            verdict.update(verdict="drop", why=lost[0])
        elif same(rows) and not shift:
            verdict.update(
                verdict="keep" if simplify and k else "drop" if k else "not sure",
                why="every layout is the same",
            )

        if verdict["verdict"] != "not sure" and not full_length:
            break

    if quick and verdict["verdict"] == "keep":
        verdict.update(verdict="not sure", why="looks better; only the full test can say keep")

    report(a, b, names, pairs, rows, verdict, lost + both, say)

    return verdict


def same(rows):
    return all(x["layout"] == y["layout"] and x["layout"] for x, y in zip(rows["a"], rows["b"]))


def report(a, b, names, pairs, rows, v, lost, say=print):
    def by(side, n, key):
        return st.fmean([r[key] for r in rows[side] if r["instance"] == n])

    say(
        f"\n{'instance':20s} {'filled A':>8s} {'filled B':>8s} {'B - A':>7s} {'sheets A/B':>11s} {'CPU A':>7s} {'CPU B':>7s}"
    )

    for n in names:
        say(
            f"{n:20s} {by('a', n, 'filled'):8.2f} {by('b', n, 'filled'):8.2f} {st.fmean(pairs[n] or [0.0]):+7.2f} "
            f"{by('a', n, 'sheets'):5.1f}/{by('b', n, 'sheets'):<5.1f} {by('a', n, 'cpu'):6.1f}s {by('b', n, 'cpu'):6.1f}s"
        )

    def count(side, key):
        return sum(not r[key] for r in rows[side])

    cpu = {s: sum(r["cpu"] for r in rows[s]) for s in rows}
    equal = sum(
        x["layout"] == y["layout"] and bool(x["layout"]) for x, y in zip(rows["a"], rows["b"])
    )
    ratios = [math.log(max(by("b", n, "cpu"), 1e-3) / max(by("a", n, "cpu"), 1e-3)) for n in names]
    say(
        f"\nA = {a.label}, B = {b.label}, {a.solver}, {len(names)} instances x {v['passes']} seeds, budget {rows['a'][0]['budget']}, "
        f"load of the computer {os.getloadavg()[0] if hasattr(os, 'getloadavg') else 0:.0f}"
    )
    say(
        f"mean difference   {v['mean']:+.2f} points of filled material (95 % interval {v['interval'][0]:+.2f} to {v['interval'][1]:+.2f})"
    )
    say(f"worst instance    {v['worst'][0]} {v['worst'][1]:+.2f}")
    say(
        f"invalid layouts   A {count('a', 'valid')}, B {count('b', 'valid')} of {len(rows['a'])};  parts left out in A {count('a', 'complete')}, B {count('b', 'complete')}"
    )
    say(
        f"processor time    A {cpu['a']:.0f} s, B {cpu['b']:.0f} s, B/A per instance {math.exp(st.fmean(ratios)):.3f};  same layout {equal} of {len(rows['a'])}"
    )
    few_table(rows["a"] + rows["b"], say)

    for text in lost[:8]:
        say("  " + text)

    say(f"verdict           {v['verdict']}" + (f" ({v['why']})" if v["why"] else ""))


# ------------------------------------------------------------------------------------------------- sparrow
def sparrow(runner, binary, instances, seeds, cpus, tol):
    """One worker of sparrow on one core. The time given to it is wall time; its processor time is what is reported."""
    import resource

    for i in instances:
        if i["source"] != "sparrow" or i["kind"] != "strip":
            continue

        job = bench_jobs.build(runner.data, i)
        source = bench_jobs.file_of(runner.data, i).resolve()
        scale = bench_jobs.HEIGHT / json.loads(source.read_text())["strip_height"]

        for cpu in cpus:
            for seed in seeds:
                key = ("sparrow", i["name"], seed, f"{cpu:g} s")

                if key in runner.rows:
                    continue

                work = ROOT / "build" / "bench" / f"sparrow_{os.getpid()}"
                work.mkdir(parents=True, exist_ok=True)
                core, before = runner.cores.take(), resource.getrusage(resource.RUSAGE_CHILDREN)
                env = {"PATH": os.environ.get("PATH", "")}

                if runner.preload:
                    env |= {"LD_PRELOAD": runner.preload, "BENCH_CPU_CLOCK": "1"}

                p = subprocess.run(
                    [
                        "taskset",
                        "-c",
                        str(core),
                        str(Path(binary).resolve()),
                        "-i",
                        str(source),
                        "-t",
                        str(int(cpu)),
                        "-s",
                        str(seed),
                        "--workers",
                        "1",
                    ],
                    cwd=work,
                    env=env,
                    capture_output=True,
                    text=True,
                )
                runner.cores.give_back(core)
                after = resource.getrusage(resource.RUSAGE_CHILDREN)
                spent = after.ru_utime + after.ru_stime - before.ru_utime - before.ru_stime
                placements, seen = [], {}

                for svg in work.glob("output/final_*.svg"):
                    for use in re.findall(r"<use [^>]*>", svg.read_text()):
                        h = re.search(r'href="#item_(?:\d+_)?(\d+)"', use)
                        m = re.search(
                            r"translate\(([-0-9.e]+)[ ,]+([-0-9.e]+)\),? ?rotate\(([-0-9.e]+)\)",
                            use,
                        )

                        if h and m:
                            k = int(h[1])
                            seen[k] = seen.get(k, -1) + 1
                            placements.append(
                                {
                                    "part": k,
                                    "copy": seen[k],
                                    "sheet": 0,
                                    "tx": float(m[1]) * scale,
                                    "ty": float(m[2]) * scale,
                                    "angle": math.radians(float(m[3])),
                                }
                            )

                shutil.rmtree(work)
                row = {
                    "engine": "sparrow",
                    "label": "sparrow",
                    "solver": "sparrow",
                    "instance": i["name"],
                    "seed": seed,
                    "budget": f"{cpu:g} s",
                    "work": 0,
                    **measure(job, placements, tol),
                    "cpu": round(spent, 2),
                    "layout": fingerprint(placements),
                    "info": {"exit": p.returncode},
                }
                runner.store(row)
                print_row(row)


def few_table(rows, say=print):
    """Jobs of a few parts a sheet: sheets used, how many above the lower bound, share of the seeds with the best known number.
    A layout that is not valid or leaves parts out never counts as reached. Not part of the verdict."""
    rows = [r for r in rows if "bound" in r]

    if not rows:
        return

    known = {
        i["name"]: i["best"] for i in bench_jobs.sets()["instances"] if "best" in i
    }  # may be smaller than when the rows were made

    def good(r):
        return r["valid"] and r["complete"]

    say(
        f"\n{'few parts a sheet':22s} {'engine':14s} {'budget':>8s} {'sheets':>7s} {'bound':>5s} {'above':>6s} {'best':>4s} {'reached':>8s}"
    )

    for key in sorted(
        {(r["instance"], r["label"], r["budget"]) for r in rows},
        key=lambda k: (k[0], k[1], float(k[2].split()[0])),
    ):
        g = [r for r in rows if (r["instance"], r["label"], r["budget"]) == key]
        best = min(
            [known.get(key[0], g[0]["best"])]
            + [r["sheets"] for r in rows if r["instance"] == key[0] and good(r)]
        )
        whole = [r["sheets"] for r in g if good(r)]
        mean = st.fmean(whole) if whole else math.nan
        say(
            f"{key[0]:22s} {key[1]:14s} {key[2]:>8s} {mean:7.2f} {g[0]['bound']:5d} {mean - g[0]['bound']:+6.2f} {best:4d} "
            f"{sum(n == best for n in whole):4d}/{len(g)}"
            + (f"  {len(g) - len(whole)} not valid or incomplete" if len(whole) < len(g) else "")
        )


def print_row(r):
    print(
        f"{r['label']:14s} {r['solver']:12s} {r['instance']:20s} {r['budget']:>8s} seed {r['seed']:<3d} {r['filled']:6.2f} %  sheets {r['sheets']}  "
        f"{r['placed']}/{r['parts']}  "
        + (f"bound {r['bound']} best {r['best']}  " if "bound" in r else "")
        + f"CPU {r['cpu']:.1f} s  {'ok' if r['valid'] else 'NOT VALID ' + ', '.join(r['violations'])}"
        f"{' ' + r['info']['error'] if 'error' in r['info'] else ''}",
        flush=True,
    )


def table(files):
    """Mean of the seeds (worst to best) per instance; one column per engine and budget. The last line is the mean of the instances."""
    rows = {}

    for f in files:
        for line in Path(f).read_text().splitlines():
            r = json.loads(line)

            if r["seed"] != 9999:
                rows[(r["engine"], r["instance"], r["seed"], r["budget"])] = r

    rows = list(rows.values())
    columns = sorted(
        {(r["label"], r["solver"], r["budget"]) for r in rows},
        key=lambda c: (c[0], c[1], float(c[2].split()[0])),
    )
    order = [i["name"] for i in bench_jobs.sets()["instances"]]
    names = sorted({r["instance"] for r in rows}, key=order.index)
    print(
        "| instance | "
        + " | ".join(
            f"{s} {b}" + (f" ({heading})" if heading != s else "") for heading, s, b in columns
        )
        + " |\n|---|"
        + "---|" * len(columns)
    )
    means = {c: [] for c in columns}

    for n in names:
        cells = []

        for c in columns:
            g = [
                r
                for r in rows
                if r["instance"] == n and (r["label"], r["solver"], r["budget"]) == c
            ]
            v = [r["filled"] for r in g]
            means[c] += [st.fmean(v)] if g else []
            bad, left = (
                sum(not r["valid"] for r in g),
                sum(r["valid"] and not r["complete"] for r in g),
            )
            cells.append(
                f"{st.fmean(v):.1f} ({min(v):.1f}-{max(v):.1f}) {st.fmean([r['cpu'] for r in g]):.0f} s"
                + (f" **{bad} invalid**" if bad else "")
                + (f" {left} incomplete" if left else "")
                if g
                else "-"
            )

        print(f"| {n} | " + " | ".join(cells) + " |")

    print(
        "| **mean** | "
        + " | ".join(
            f"**{st.fmean(means[c]):.2f}** ({len(means[c])})" if means[c] else "-" for c in columns
        )
        + " |"
    )
    few_table([r for r in rows if "bound" in r])


# ---------------------------------------------------------------------------------------------------- main
def numbers(text):
    out = []

    for t in text.split(","):
        a, _, b = t.partition("-")
        out += range(int(a), int(b or a) + 1)

    return out


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    def command(name, text, out=False):
        s = sub.add_parser(name, help=text, description=text)
        s.add_argument(
            "--data",
            default=DATA,
            help="folder of the instances (default OPENNEST_BENCH_DATA, else build/bench_data)",
        )
        s.add_argument(
            "--instances",
            help="dev, strips, sheets, held, slow, quick, few, few_held, or names (default dev)",
        )
        s.add_argument(
            "--jobs", type=int, default=2, help="solves at the same time, one core each (default 2)"
        )
        s.add_argument(
            "--max-wall",
            type=float,
            default=900,
            help="seconds after which a solve counts as failed",
        )
        s.add_argument(
            "--out", required=out, help="file for the rows; runs that are in it are not repeated"
        )
        s.add_argument("--keep", help="folder for the layouts")

        return s

    command("list", "the fixed instances")
    command("fetch", "downloads the instances")
    c = command("compare", "old against new: same instance, same seed, alternating")
    c.add_argument("--a", required=True, help="build folder of the old engine")
    c.add_argument("--b", required=True, help="build folder of the new engine")
    c.add_argument("--solver", choices=gh_solvers.SOLVERS, required=True)
    c.add_argument(
        "--work",
        type=int,
        help="generations of OpenNest2, rounds of Collision, restarts of Constructive",
    )
    c.add_argument("--cpu", type=float, help="seconds of processor time instead of --work")

    for side in "ab":
        c.add_argument(
            f"--{side}-set",
            action="append",
            default=[],
            metavar="KEY=VALUE",
            help=f"setting of the solver for {side.upper()}",
        )
        c.add_argument(
            f"--{side}-env",
            action="append",
            default=[],
            metavar="KEY=VALUE",
            help=f"environment variable for {side.upper()}",
        )

    c.add_argument("--seeds", type=int, help="most passes (default 6; quick 2)")
    c.add_argument("--first-seed", type=int, default=1)
    c.add_argument(
        "--quick",
        action="store_true",
        help="6 instances, little work: about a minute; never says keep",
    )
    c.add_argument(
        "--simplify", action="store_true", help="for clean-ups and speed: keep when not worse"
    )
    c.add_argument("--gain", type=float, default=0.5, help="points that are worth it (default 0.5)")
    c.add_argument("--all-seeds", action="store_true", help="do not stop early")
    c.add_argument(
        "--shift",
        type=int,
        default=0,
        help="B gets seed + SHIFT: for testing the test with A against A",
    )
    r = command("run", "one engine, one or more budgets", True)
    r.add_argument("--lib", required=True, help="build folder")
    r.add_argument(
        "--solver", required=True, help="one or more of " + ", ".join(gh_solvers.SOLVERS)
    )
    r.add_argument("--label", default="")
    r.add_argument("--set", action="append", default=[], metavar="KEY=VALUE")
    r.add_argument("--env", action="append", default=[], metavar="KEY=VALUE")
    r.add_argument("--work", type=int)
    r.add_argument("--cpu", help="seconds, for example 5,20,60")
    r.add_argument("--seeds", default="1-5")
    s = command("sparrow", "the reference program on the strips", True)
    s.add_argument("--bin", required=True)
    s.add_argument("--cpu", default="20")
    s.add_argument("--seeds", default="1-5")
    s.add_argument(
        "--tol",
        type=float,
        default=1e-6,
        help="share of the strip height; sparrow writes rounded positions",
    )
    t = sub.add_parser("table", help="a Markdown table of rows")
    t.add_argument("files", nargs="+")
    a = ap.parse_args()

    if a.cmd == "table":
        return table(a.files)

    if a.cmd == "list":
        for i in bench_jobs.sets()["instances"]:
            print(f"{i['set']:5s} {i['kind']:7s} {i['name']:20s} {i['source']}/{i['file']}")

        return 0

    instances = bench_jobs.select(
        a.instances
        or ("dev,held" if a.cmd == "fetch" else "quick" if getattr(a, "quick", False) else "dev")
    )
    bench_jobs.fetch(a.data, instances)

    if a.cmd == "fetch":
        return print(f"{len(instances)} instances in {a.data}")

    runner = Runner(a.out, a.data, a.jobs, a.max_wall, a.keep)

    if a.cmd == "compare":
        if a.quick and not a.cpu:
            a.work = a.work or QUICK_WORK.get(a.solver)
            a.cpu = None if a.work else 3.0

        if bool(a.work) == bool(a.cpu):
            raise SystemExit("give --work or --cpu")

        engines = [
            Engine(heading, f, a.solver, s, e)
            for heading, f, s, e in (("A", a.a, a.a_set, a.a_env), ("B", a.b, a.b_set, a.b_env))
        ]
        compare(
            runner,
            *engines,
            instances,
            a.work,
            a.cpu,
            a.seeds or (2 if a.quick else 6),
            a.first_seed,
            a.shift,
            a.quick,
            a.simplify,
            a.gain,
            a.all_seeds,
        )
    elif a.cmd == "run":
        if bool(a.work) == bool(a.cpu):
            raise SystemExit("give --work or --cpu")

        engines = [Engine(a.label or s, a.lib, s, a.set, a.env) for s in a.solver.split(",")]
        todo = [
            (e, i["name"], seed, a.work, cpu)
            for cpu in ([float(x) for x in a.cpu.split(",")] if a.cpu else [None])
            for seed in numbers(a.seeds)
            for i in instances
            for e in engines
        ]
        rows = []

        for row in runner.pool.map(lambda x: runner.budgeted(*x), todo):
            print_row(row)
            rows.append(row)

        few_table(rows)
    else:
        sparrow(
            runner, a.bin, instances, numbers(a.seeds), [float(x) for x in a.cpu.split(",")], a.tol
        )

    return 0


if __name__ == "__main__":
    if sys.argv[1:2] == ["_one"]:
        one(json.loads(sys.argv[2]))
    else:
        sys.exit(main())
