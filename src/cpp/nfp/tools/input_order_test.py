"""Tests NfpOptions.inputOrder (nfp_nest_ex) on synthetic parts. Standard library only.

    python input_order_test.py NEW_LIB [--base OLD_LIB] [--validator layout_validator.py] [--quality] [--quick]

1. sequence   Solving only the first k copies must give those copies the same places as solving all of them:
              true only if no part's place depends on a later part. (population 1, no compaction, so the
              solve is one greedy pass.) Covers quantities, several sheets, holes and an oversized part.
2. trace      With a real GA run (modes 0, 1, 2), every candidate the engine evaluates places its parts in
              input order on every sheet (NFP_VERIFY_PLACE trace).
3. repeat     Same seed, same result; index mapping and part counts are unchanged.
4. off        nfp_nest, nfp_nest_ex(NULL) and nfp_nest_ex(inputOrder = 0) equal --base: bit for bit on one
              thread, and to 1e-9 with threads (there the engine without the option already varies in the
              last bit from run to run, with the timing of its threads).
5. validator  Layouts with the option on pass the independent layout validator (needs numpy).
6. quality    --quality: what the option costs, option off against on.

--quick uses one seed instead of three (two in 3 and 5); the cases, modes and settings stay the same.
Limit the threads from outside, e.g. `taskset -c 0,1`. Each library runs in its own process; one-thread jobs are
shared out over two of them.
"""

import argparse
import ctypes as C
import json
import math
import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SEEDS = (1, 30, 77)  # --quick keeps the first


class Params(C.Structure):
    _fields_ = (
        [(n, C.c_int) for n in "placementType rotations mutationRate populationSize seed".split()]
        + [
            (n, C.c_double)
            for n in "curveTolerance clipperScale spacing sheetSpacing rotationLimit".split()
        ]
        + [
            (n, C.c_int)
            for n in (
                "useHoles exploreConcave clipByHull clipByRects simplify mode generations numSeeds useParallel"
            ).split()
        ]
        + [("timeBudgetSecs", C.c_double)]
        + [
            (n, C.c_int)
            for n in (
                "maxSheets edgeSamples compactionPasses tryAllRotations exactNfp stagnationGens exactVoids smartRotations"
            ).split()
        ]
        + [("rotationTiltDeg", C.c_double)]
    )


class Options(C.Structure):
    _fields_ = [("structSize", C.c_int), ("inputOrder", C.c_int)]


assert C.sizeof(Params) == 152
# As rhino_example_cpp.cs calls the engine.
DEFAULTS = dict(
    placementType=1,
    rotations=4,
    mutationRate=10,
    populationSize=10,
    seed=30,
    curveTolerance=0.72,
    clipperScale=1e5,
    rotationLimit=360,
    clipByRects=1,
    mode=1,
    generations=10,
    useParallel=1,
    edgeSamples=-1,
    tryAllRotations=1,
    exactNfp=1,
    stagnationGens=30,
    smartRotations=1,
)


# ------------------------------------------------------------------------------------------------- cases
def ngon(rng, n, r):
    a = sorted(rng.uniform(0, 2 * math.pi) for _ in range(n))

    if max((a[(i + 1) % n] - a[i]) % (2 * math.pi) for i in range(n)) > 2.6:
        return ngon(rng, n, r)

    q = rng.uniform(0.7, 1)

    return [[r * math.cos(t), r * q * math.sin(t)] for t in a]


def ell(w, h, t):
    return [[0, 0], [w, 0], [w, t], [t, t], [t, h], [0, h]]


def rect(w, h):
    return [[0, 0], [w, 0], [w, h], [0, h]]


def mixed(rng, kinds, qmax):
    parts = []

    for _ in range(kinds):
        k = rng.random()

        if k < 0.4:
            o = ngon(rng, rng.randint(5, 9), rng.uniform(40, 150))
        elif k < 0.7:
            o = ell(rng.uniform(90, 260), rng.uniform(90, 260), rng.uniform(25, 60))
        else:
            o = rect(rng.uniform(40, 350), rng.uniform(30, 160))

        parts.append(dict(outer=o, qty=rng.randint(1, qmax)))

    return parts


def cases(big=False):
    k = 2 if big else 1
    r = random.Random(5)
    out = {
        "mixed": dict(parts=mixed(r, 9 * k, 3), sheets=[dict(outer=rect(700, 500), count=6 * k)])
    }
    r = random.Random(6)
    parts = mixed(r, 8 * k, 2)
    parts.insert(2, dict(outer=rect(1500, 30), qty=2))  # fits no sheet
    out["oversized"] = dict(parts=parts, sheets=[dict(outer=rect(700, 500), count=5 * k)])
    r = random.Random(7)
    parts = mixed(r, 6 * k, 3)
    ring = dict(outer=rect(320, 300), holes=[[[50, 50], [50, 250], [270, 250], [270, 50]]], qty=2)
    parts.insert(0, ring)
    parts.insert(4, dict(outer=rect(60, 60), qty=4))
    void = [[300, 200], [300, 300], [420, 320], [420, 200]]
    out["holes"] = dict(parts=parts, sheets=[dict(outer=rect(800, 500), holes=[void], count=5 * k)])
    # the first sheet is too small for every part; the big ones come second
    r = random.Random(8)
    out["small_sheet_first"] = dict(
        parts=[dict(outer=ell(200, 180, 50), qty=3)] + mixed(r, 5 * k, 2)[: 5 * k],
        sheets=[dict(outer=rect(30, 25), count=1), dict(outer=rect(700, 500), count=5 * k)],
    )
    r = random.Random(10)
    out["limited_angles"] = dict(
        parts=[
            dict(q, rotations=n)
            for q, n in zip(mixed(r, 8 * k, 2), [18, 1, 12, 2, 36, 0, 4, 9] * k)
        ],
        sheets=[dict(outer=rect(700, 500), count=6 * k)],
    )
    r = random.Random(9)
    out["rects"] = dict(
        parts=[
            dict(outer=rect(r.randint(60, 420), r.randint(60, 300)), qty=r.randint(1, 3))
            for _ in range(14 * k)
        ],
        sheets=[dict(outer=rect(1000, 700), count=8 * k)],
    )
    parts = [dict(p) for p in out["rects"]["parts"]]
    parts.insert(3, dict(outer=rect(1200, 50), qty=1))
    out["rects_void"] = dict(
        parts=parts,
        sheets=[
            dict(outer=rect(50, 50), count=1),
            dict(
                outer=rect(1000, 700),
                holes=[[[400, 300], [400, 400], [500, 400], [500, 300]]],
                count=8 * k,
            ),
        ],
    )

    return out


def prefix(case, k):
    parts = []

    for p in case["parts"]:
        if k <= 0:
            break

        parts.append(dict(p, qty=min(k, p["qty"])))
        k -= p["qty"]

    return dict(case, parts=parts)


# ------------------------------------------------------------------------------------------------ solving
def solve(lib, case, order, **over):
    """order: None = nfp_nest, 'null' = nfp_nest_ex(NULL), 0 / 1 = nfp_nest_ex(inputOrder)."""

    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbls(v):
        return (C.c_double * max(1, len(v)))(*v)

    def flat(rings):
        return [c for r in rings for p in r for c in p]

    P = case["parts"]
    S = [s for s in case["sheets"] for _ in range(s["count"])]
    ph, sh = [h for p in P for h in p.get("holes", [])], [h for s in S for h in s.get("holes", [])]
    n = sum(p["qty"] for p in P)
    par = Params(**{**DEFAULTS, **over})
    tx, ty, an = ((C.c_double * n)() for _ in range(3))
    sid, idx = (C.c_int * n)(), (C.c_int * n)()
    ns, fit = C.c_int(), C.c_double()
    a = [
        len(P),
        ints([len(p["outer"]) for p in P]),
        dbls(flat(p["outer"] for p in P)),
        ints([p["qty"] for p in P]),
        ints([p.get("rotations", 0) for p in P]),
        ints([len(p.get("holes", [])) for p in P]),
        ints([len(h) for h in ph]),
        dbls(flat(ph)),
        len(S),
        ints([len(s["outer"]) for s in S]),
        dbls(flat(s["outer"] for s in S)),
        ints([len(s.get("holes", [])) for s in S]),
        ints([len(h) for h in sh]),
        dbls(flat(sh)),
        C.byref(par),
    ]
    b = [tx, ty, an, sid, idx, C.byref(ns), C.byref(fit)]

    if order is None:
        rc = lib.nfp_nest(*a, *b)
    else:
        rc = lib.nfp_nest_ex(
            *a, None if order == "null" else C.byref(Options(C.sizeof(Options), order)), *b
        )

    return dict(
        rc=rc,
        n_sheets=ns.value,
        fitness=fit.value.hex(),
        idx=list(idx),
        sheet=list(sid),
        tx=[v.hex() for v in tx],
        ty=[v.hex() for v in ty],
        angle=[v.hex() for v in an],
    )


def worker():
    lib = C.CDLL(sys.argv[2])

    for line in sys.stdin:
        case, order, over = json.loads(line)
        print(json.dumps(solve(lib, case, order, **over)), flush=True)


def run(lib, jobs, trace=False, serial=False):
    """Solve jobs in fresh processes that load only `lib`. Returns (results, stderr)."""
    env = dict(os.environ)

    if trace or serial:
        # NFP_FORCE_SERIAL alone leaves some of the engine's threads, thousands of short ones per
        # solve.
        env.update(NFP_FORCE_SERIAL="1", NFP_THREADS="1")

    if trace:
        env.update(NFP_VERIFY_PLACE="1")

    def solve_in_one_process(share):
        p = subprocess.run(
            [sys.executable, __file__, "--worker", str(Path(lib).resolve())],
            env=env,
            text=True,
            input="".join(json.dumps(j) + "\n" for j in share),
            capture_output=True,
        )

        if p.returncode:
            raise SystemExit(f"worker for {lib} failed ({p.returncode}): {p.stderr[-2000:]}")

        return [json.loads(x) for x in p.stdout.splitlines()], p.stderr

    if not serial or len(jobs) < 2:
        return solve_in_one_process(jobs)

    results = [None] * len(jobs)

    with ThreadPoolExecutor(2) as pool:
        halves = list(pool.map(solve_in_one_process, (jobs[0::2], jobs[1::2])))

    results[0::2], results[1::2] = halves[0][0], halves[1][0]

    return results, halves[0][1] + halves[1][1]


# ------------------------------------------------------------------------------------------------- checks
FAILS = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what, flush=True)

    if not ok:
        FAILS.append(what)


def places(r, k):
    return [(r["sheet"][i], r["tx"][i], r["ty"][i], r["angle"][i]) for i in range(k)]


def summary(r):
    return f"{sum(s >= 0 for s in r['sheet'])}/{len(r['sheet'])} placed on {r['n_sheets']} sheet(s)"


def test_sequence(lib):
    for name, case in cases().items():
        n = sum(p["qty"] for p in case["parts"])
        # rectangles: rotation off, because with rotation the fast path keeps the better of two
        # passes
        over = dict(
            populationSize=1,
            generations=1,
            **({"rotations": 1} if name.startswith("rects") else {}),
        )

        for seed in SEEDS:
            ks = [
                k
                for k in range(2, n + 1)
                if name.startswith("rects")  # rectangles alone: the fast path
                or any(len(p["outer"]) != 4 or "holes" in p for p in prefix(case, k)["parts"])
            ]
            jobs = [(prefix(case, k), 1, dict(over, seed=seed)) for k in ks]
            res, _ = run(lib, jobs, serial=True)
            full = res[-1]
            bad = [k for k, r in zip(ks, res) if places(r, k) != places(full, k)]
            check(
                not bad,
                f"sequence {name} seed {seed}: {len(ks)} prefixes, {summary(full)}"
                + (f"; prefixes that differ: {bad}" if bad else ""),
            )

        off, _ = run(lib, [(prefix(case, k), 0, over) for k in (n // 2, n)])
        check(
            places(off[0], n // 2) != places(off[1], n // 2),
            f"sequence {name}: the check does fail with the option off",
        )


def test_trace(lib):
    pat = re.compile(r"\[NFP_VERIFY_PLACE\] (first|place) id=(\d+)")

    for name, case in cases().items():
        if name.startswith("rects"):
            continue  # the rectangle fast path has no GA and no trace

        for mode in (0, 1, 2):
            over = dict(mode=mode, generations=4, numSeeds=1, useParallel=0)

            for order in (1, 0):
                _, err = run(lib, [(case, order, over)], trace=True)
                sheets = []

                for kind, i in pat.findall(err):
                    if kind == "first":
                        sheets.append([])

                    sheets[-1].append(int(i))

                wrong = sum(s != sorted(s) for s in sheets)

                if order:
                    check(
                        sheets and not wrong,
                        f"trace {name} mode {mode}: {len(sheets)} filled sheets, {wrong} out of order",
                    )
                else:
                    check(
                        wrong > 0,
                        f"trace {name} mode {mode}: option off does reorder ({wrong} of {len(sheets)})",
                    )


def test_repeat(lib):
    for name, case in cases().items():
        want = [i for i, p in enumerate(case["parts"]) for _ in range(p["qty"])]
        jobs = [(case, 1, dict(seed=s, mode=m, numSeeds=2)) for m in (0, 1, 2) for s in SEEDS[:2]]
        a, _ = run(lib, jobs)
        b, _ = run(lib, jobs)
        check(a == b, f"repeat {name}: {len(jobs)} runs identical")
        check(
            all(r["idx"] == want and r["rc"] == sum(s >= 0 for s in r["sheet"]) for r in a),
            f"repeat {name}: index mapping",
        )
        grid = [case["parts"][i].get("rotations", 0) for i in want]
        off = [
            abs(v * n / 360 - round(v * n / 360))
            for r in a
            for v, n in zip(map(float.fromhex, r["angle"]), grid)
            if n
        ]
        check(max(off, default=0) < 1e-4, f"repeat {name}: per-part angle limits hold")


def close(a, b):
    f = float.fromhex
    return (
        a["sheet"] == b["sheet"]
        and a["idx"] == b["idx"]
        and a["rc"] == b["rc"]
        and all(abs(f(x) - f(y)) < 1e-9 for k in ("tx", "ty", "angle") for x, y in zip(a[k], b[k]))
    )


def skipped_sheet(old, new):
    """A base from before the skipped sheet stopped counting: every part on the large sheets, and no higher fitness
    than the base where that one placed the parts too (in mode 0 it stopped at the small sheet)."""
    f = float.fromhex

    return all(s >= 1 for s in new["sheet"]) and (
        old["rc"] == 0 or (old["rc"] == new["rc"] and f(new["fitness"]) <= f(old["fitness"]))
    )


def filled_holes(old, new):
    """A job whose parts have holes: parts are put into the holes as blocks since, so a layout may differ from a base
    from before. Then no part fewer and no sheet more."""

    def used(r):
        return len({s for s in r["sheet"] if s >= 0})

    def same(a, b):
        return a == b or close(a, b)

    return all(
        same(a, b) or b["rc"] > a["rc"] or (b["rc"] == a["rc"] and used(b) <= used(a))
        for a, b in zip(old, new)
    )


def test_off(lib, base):
    """Without mode 0: its no-fit polygons are built in another way since 2.110."""
    total = 0

    for name, case in cases().items():
        overs = [
            dict(seed=s, mode=m, numSeeds=2, generations=5, **x)
            for m in (1, 2)
            for s in SEEDS
            for x in (
                {},
                dict(compactionPasses=-1, exactNfp=0, spacing=2.0, placementType=2),
                dict(
                    tryAllRotations=0,
                    smartRotations=0,
                    rotations=8,
                    sheetSpacing=3.0,
                    placementType=0,
                ),
            )
        ]
        old, _ = run(base, [(case, None, o) for o in overs], serial=True)

        for how in (None, "null", 0):
            new, _ = run(lib, [(case, how, o) for o in overs], serial=True)
            holes = any(p.get("holes") for p in case["parts"])
            check(
                new == old
                or (name == "small_sheet_first" and all(map(skipped_sheet, old, new)))
                or (holes and filled_holes(old, new)),
                f"off {name}: {len(overs)} runs identical to base"
                + (
                    f", or with parts in holes not worse ({sum(a != b for a, b in zip(old, new))} differ)"
                    if holes
                    else ""
                )
                + " via "
                + {None: "nfp_nest", "null": "nfp_nest_ex(NULL)", 0: "nfp_nest_ex(0)"}[how],
            )
            total += len(overs)

        old, _ = run(base, [(case, None, o) for o in overs])
        new, _ = run(lib, [(case, None, o) for o in overs])
        check(
            all(map(close, old, new))
            or (name == "small_sheet_first" and all(map(skipped_sheet, old, new)))
            or (any(p.get("holes") for p in case["parts"]) and filled_holes(old, new)),
            f"off {name}: {len(overs)} threaded runs equal to 1e-9",
        )
        total += len(overs)

    print(f"      {total} solves compared")


def job_docs(case, r):
    job = dict(
        schema="opennest.job/1",
        spacing=0,
        margin=0,
        sheets=case["sheets"],
        parts=[dict(p, id=i) for i, p in enumerate(case["parts"])],
    )
    rows, copy = [], {}
    f = float.fromhex

    for i, part in enumerate(r["idx"]):
        c = copy[part] = copy.get(part, -1) + 1
        rows.append(
            dict(
                part=part,
                copy=c,
                sheet=r["sheet"][i],
                tx=f(r["tx"][i]),
                ty=f(r["ty"][i]),
                angle=math.radians(f(r["angle"][i])),
            )
        )

    return job, dict(schema="opennest.result/1", placements=rows)


def test_validator(lib, validator):
    for name, case in cases().items():
        overs = [
            dict(seed=s, mode=m, numSeeds=2, spacing=sp)
            for m, sp in ((0, 0), (1, 0), (1, 4), (2, 0))
            for s in SEEDS[:2]
        ]
        res, _ = run(lib, [(case, 1, o) for o in overs])
        bad, codes = [], []

        for o, r in zip(overs, res):
            job, doc = job_docs(case, r)
            job["spacing"] = o["spacing"]

            with tempfile.TemporaryDirectory() as d:
                (Path(d) / "j").write_text(json.dumps(job))
                (Path(d) / "r").write_text(json.dumps(doc))
                p = subprocess.run(
                    [sys.executable, "-B", "-I", validator, d + "/j", d + "/r", "--tol", "1e-3"],
                    capture_output=True,
                    text=True,
                )

            codes.append(p.returncode)

            if p.returncode not in (0, 3):
                bad.append((o, p.stdout[-400:] + p.stderr[-400:]))

        incomplete = name in ("oversized", "rects_void")
        check(
            not bad and all(c == (3 if incomplete else 0) for c in codes),
            f"validator {name}: exit codes {codes}" + (f" {bad[0]}" if bad else ""),
        )


def measure(case, r):
    """(placed, sheets, used length summed over sheets) from the placed outlines."""
    right = {}

    for i, part in enumerate(r["idx"]):
        s = r["sheet"][i]

        if s < 0:
            continue

        a = math.radians(float.fromhex(r["angle"][i]))
        x = max(
            p[0] * math.cos(a) - p[1] * math.sin(a) for p in case["parts"][part]["outer"]
        ) + float.fromhex(r["tx"][i])
        right[s] = max(right.get(s, 0), x)

    return sum(s >= 0 for s in r["sheet"]), r["n_sheets"], sum(right.values())


def quality(lib):
    seeds = (1, 30, 77)
    print("\nquality: mean over 3 seeds, 20 generations, population 10, Grasshopper defaults")
    print("used length = right edge of the layout, summed over the used sheets")
    print(
        f"{'case':<20}{'order of parts':<18}{'placed':>8}{'sheets off':>12}{'on':>6}{'length off':>12}{'on':>8}{'change':>9}"
    )

    for name, case in cases(big=True).items():
        if name == "small_sheet_first":  # off, the engine places nothing here: no baseline
            continue

        def area(p):
            return abs(
                sum(
                    a[0] * b[1] - b[0] * a[1]
                    for a, b in zip(p["outer"], p["outer"][1:] + p["outer"][:1])
                )
            )

        for label, parts in (
            ("as given", case["parts"]),
            ("largest first", sorted(case["parts"], key=area, reverse=True)),
            ("smallest first", sorted(case["parts"], key=area)),
        ):
            c = dict(case, parts=parts)
            res, _ = run(lib, [(c, o, dict(seed=s, generations=20)) for o in (0, 1) for s in seeds])
            m = [measure(c, r) for r in res]
            off, on = ([sum(x[i] for x in g) / 3 for i in range(3)] for g in (m[:3], m[3:]))
            print(
                f"{name:<20}{label:<18}{on[0]:>8.1f}{off[1]:>12.1f}{on[1]:>6.1f}{off[2]:>12.0f}{on[2]:>8.0f}"
                f"{100 * (on[2] / off[2] - 1):>8.1f}%"
                + ("" if off[0] == on[0] else f"  (placed off {off[0]:.1f})"),
                flush=True,
            )


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("lib")
    ap.add_argument("--base")
    ap.add_argument("--validator")
    ap.add_argument("--quality", action="store_true")
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--only", help="comma-separated test names")
    a = ap.parse_args()

    if a.quick:
        global SEEDS
        SEEDS = SEEDS[:1]

    def on(t):
        return not a.only or t in a.only.split(",")

    if on("sequence"):
        test_sequence(a.lib)

    if on("trace"):
        test_trace(a.lib)

    if on("repeat"):
        test_repeat(a.lib)

    if a.base and on("off"):
        test_off(a.lib, a.base)

    if a.validator and on("validator"):
        test_validator(a.lib, a.validator)

    if a.quality:
        quality(a.lib)

    print(f"\n{len(FAILS)} failure(s)")

    return 1 if FAILS else 0


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--worker":
        worker()
    else:
        sys.exit(main())
