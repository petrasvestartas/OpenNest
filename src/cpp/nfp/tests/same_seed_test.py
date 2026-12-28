"""The same input, seed and settings must give the same layout, bit by bit, whatever the threads do.

    python same_seed_test.py path/to/nfp_nest.so [--part 1/4]

The job makes the candidates of one generation meet in the shared caches: small parts with holes, sheets with a
hole, all rotations. A result that depends on thread timing shows up in some of the runs only, so each seed is
solved many times, with 1, 2 and 8 threads.
"""

import ctypes as C
import math
import os
import random
import subprocess
import sys

sys.path.append(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "core", "tests")
)
from part_rotations_test import Params  # noqa: E402
from shares import mine  # noqa: E402

RUNS = 20
SEEDS = (1, 2, 3, 4, 5, 6)


def rect(w, h, x=0, y=0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def blob(size, points=60):
    rnd = random.Random(1)
    a, b = rnd.uniform(0.1, 0.3), rnd.uniform(0, 6)
    turn = [2 * math.pi * i / points for i in range(points)]

    return [
        (
            size * (1 + a * math.sin(3 * t + b)) * math.cos(t),
            size * (1 + a * math.sin(3 * t + b)) * math.sin(t),
        )
        for t in turn
    ]


PARTS = [
    ([(0, 0), (40, 0), (40, 12), (12, 12), (12, 30), (0, 30)], [], 4),
    ([(300, -50), (330, -46), (308, -24)], [], 4),
    (rect(36, 36), [rect(22, 22, 7, 7)], 2),
    (rect(9, 6), [], 4),
    (blob(10), [], 2),
]
SHEETS = [(rect(150, 110, x, 20), [rect(20, 14, x + 60, 60)]) for x in (500, 700)]


class Options(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in "structSize inputOrder simplifiedSearch extendedSearch skipHoles tidy blocks thinOutlines exactFit workLimit".split()
    ]


def solve(lib, seed, work=0):
    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbl(v):
        return (C.c_double * max(1, len(v)))(*v)

    def size(rings):
        return ints([len(r) for r in rings])

    def xy(rings):
        return dbl([c for r in rings for p in r for c in p])

    n = sum(q for *_, q in PARTS)
    p = Params(
        placementType=1,
        rotations=8,
        mutationRate=10,
        populationSize=10,
        seed=seed,
        curveTolerance=0.3,
        clipperScale=1e5,
        rotationLimit=360,
        useHoles=1,
        clipByRects=1,
        mode=1,
        generations=3,
        numSeeds=4,
        useParallel=1,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=1,
        stagnationGens=30,
    )
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([0] * n), ints([0] * n), C.c_int(), C.c_double()
    outer, holes = [o for o, *_ in PARTS], [h for _, hs, _ in PARTS for h in hs]
    souter, sholes = [o for o, _ in SHEETS], [h for _, hs in SHEETS for h in hs]
    options = Options(
        structSize=C.sizeof(Options), workLimit=work, blocks=work > 0, exactFit=work > 0
    )

    if work:  # so many generations that only the work ends them; the clock would after a minute
        p.generations, p.stagnationGens, p.timeBudgetSecs = 100000, -1, 60

    rc = lib.nfp_nest_ex(
        len(PARTS),
        size(outer),
        xy(outer),
        ints([q for *_, q in PARTS]),
        ints([0] * len(PARTS)),
        ints([len(h) for _, h, _ in PARTS]),
        size(holes),
        xy(holes),
        len(SHEETS),
        size(souter),
        xy(souter),
        ints([len(h) for _, h in SHEETS]),
        size(sholes),
        xy(sholes),
        C.byref(p),
        C.byref(options),
        tx,
        ty,
        ang,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    assert rc >= 0, rc
    assert min(sid) >= 0, "a part was left out"

    return repr([(idx[k], sid[k], tx[k], ty[k], ang[k]) for k in range(n)])


def frames(lib, work):
    """Frames with small parts for their holes: the search for every hole has no limit of its own."""
    ints, dbl = lambda v: (C.c_int * len(v))(*v), lambda v: (C.c_double * len(v))(*v)
    parts = [
        rect(300, 200),
        [(0, 0), (120, 0), (0, 90)],
        [(0, 0), (100, 0), (100, 30), (30, 30), (30, 120), (0, 120)],
        rect(180, 25),
    ]
    copies, hole, sheet = [4, 14, 9, 3], rect(200, 120, 50, 40), rect(620, 210)
    n = sum(copies)
    p = Params(
        placementType=1,
        rotations=4,
        mutationRate=10,
        populationSize=10,
        seed=7,
        curveTolerance=0.3,
        clipperScale=1e5,
        rotationLimit=360,
        useHoles=1,
        clipByRects=1,
        mode=1,
        generations=5,
        numSeeds=4,
        useParallel=1,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=1,
        stagnationGens=30,
        timeBudgetSecs=60,
    )
    options = Options(structSize=C.sizeof(Options), workLimit=work, blocks=1, exactFit=1)
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([-1] * n), ints([0] * n), C.c_int(), C.c_double()
    rc = lib.nfp_nest_ex(
        len(parts),
        ints([len(o) for o in parts]),
        dbl([c for o in parts for q in o for c in q]),
        ints(copies),
        ints([0] * 4),
        ints([1, 0, 0, 0]),
        ints([4]),
        dbl([c for q in hole for c in q]),
        3,
        ints([4] * 3),
        dbl([c for _ in range(3) for q in sheet for c in q]),
        ints([0] * 3),
        ints([0]),
        dbl([0]),
        C.byref(p),
        C.byref(options),
        tx,
        ty,
        ang,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    assert rc >= 0, rc

    return repr([(idx[k], sid[k], tx[k], ty[k], ang[k]) for k in range(n)])


def many(lib, points, copies, work, seconds):
    """240 different parts, or few in many copies: (layout, whether the clock ended the search)."""
    parts = [blob(4 + k % 7, points + k) for k in range(240 // copies)]
    n = len(parts) * copies

    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbl(v):
        return (C.c_double * max(1, len(v)))(*v)

    p = Params(
        placementType=1,
        rotations=4,
        mutationRate=10,
        populationSize=10,
        seed=1,
        curveTolerance=0.3,
        clipperScale=1e5,
        rotationLimit=360,
        useHoles=1,
        clipByRects=1,
        mode=1,
        generations=100000,
        numSeeds=4,
        useParallel=1,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=1,
        stagnationGens=-1,
        timeBudgetSecs=seconds,
    )
    options = Options(structSize=C.sizeof(Options), workLimit=work, exactFit=1)
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([-1] * n), ints([0] * n), C.c_int(), C.c_double()
    sheet = rect(120, 100)
    rc = lib.nfp_nest_ex(
        len(parts),
        ints([len(o) for o in parts]),
        dbl([c for o in parts for q in o for c in q]),
        ints([copies] * len(parts)),
        ints([0] * len(parts)),
        ints([0] * len(parts)),
        ints([]),
        dbl([]),
        4,
        ints([4] * 4),
        dbl([c for _ in range(4) for q in sheet for c in q]),
        ints([0] * 4),
        ints([]),
        dbl([]),
        C.byref(p),
        C.byref(options),
        tx,
        ty,
        ang,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    assert rc >= 0, rc

    return repr([(idx[k], sid[k], tx[k], ty[k], ang[k]) for k in range(n)]), lib.nfp_clock_ended()


# Large jobs, where one generation takes far more than the limit: the pairs of many different parts,
# the layouts of many copies.
LARGE = {
    "many different parts": (100, 1, 500),
    "many copies": (30, 20, 3000),
}  # points, copies, limit


def child(what, threads, **variables):
    """The output of this file for one thread count."""
    return subprocess.run(
        [sys.executable, __file__, sys.argv[1], what],
        stdout=subprocess.PIPE,
        text=True,
        check=True,
        env={**os.environ, "NFP_THREADS": str(threads), **variables},
    ).stdout


def small_jobs(name, extended, work):
    first, bad = {}, 0

    for threads in (1, 2, 8):
        lines = child(
            "child", threads, NFP_X_EXTENDEDSEARCH=str(extended), WORK=str(work)
        ).splitlines()
        different = 0

        for seed, line in zip(SEEDS, lines, strict=True):
            count, layout = line.split(" ", 1)
            different += count != "1" or first.setdefault(seed, layout) != layout

        bad += different
        print(
            f"{'FAIL' if different else 'ok  '} {name} search, {threads} threads: "
            f"{different} of {len(SEEDS)} seeds not repeatable"
        )

    return bad


def large_jobs():
    first, bad = {}, 0

    for threads in (1, 2, 8):
        *lines, told = child("large", threads).splitlines()

        for name, line in zip(LARGE, lines, strict=True):
            count, clock, layout = line.split(" ", 2)
            fine = count == "1" and clock == "0" and first.setdefault(name, layout) == layout
            bad += not fine
            print(
                f"{'ok  ' if fine else 'FAIL'} limited search, {name}, {threads} threads: {count} layouts in 5 runs, ended by the clock {clock} times"
            )

        bad += told != "1"
        print(
            f"{'ok  ' if told == '1' else 'FAIL'} nfp_clock_ended tells it when the time was too short, {threads} threads"
        )

    return bad


def holes():
    found = [child("frames", threads) for threads in (1, 2, 8)]
    fine = found[0].startswith("1 ") and len(set(found)) == 1
    print(
        f"{'ok  ' if fine else 'FAIL'} limited search with holes in parts: the same as first solve of a process, later, after jobs with other limits "
        "and without a limit; 1, 2 and 8 threads"
    )

    return not fine


def main():
    if len(sys.argv) > 2:  # one thread count: the library reads it once
        lib = C.CDLL(sys.argv[1])

        if (
            sys.argv[2] == "frames"
        ):  # the first solve of the process, later ones, and after other jobs with other limits
            found = [frames(lib, 16000), frames(lib, 16000)]
            others = [
                lambda: solve(lib, 1, 100),
                lambda: many(lib, 100, 1, 100000, 0.2),
                lambda: many(lib, 30, 20, 700, 60),
                lambda: many(lib, 30, 20, 0, 0.3),
                lambda: solve(lib, 2),
                lambda: frames(lib, 30),
            ]

            for other in others:
                other()
                found.append(frames(lib, 16000))

            found.append(frames(lib, 0))  # so large a limit changes nothing
            print(len(set(found)), found[0])

            return 0

        if sys.argv[2] == "large":
            for job in LARGE.values():
                found = [many(lib, *job, 8 if job[1] == 1 else 60) for _ in range(5)]
                print(
                    len({layout for layout, _ in found}),
                    sum(clock for _, clock in found),
                    found[0][0],
                )

            print(many(lib, 100, 1, 100000, 0.2)[1])

            return 0

        for seed in SEEDS:
            found = {
                solve(lib, seed, int(os.environ["WORK"]))
                for _ in range(RUNS if os.environ["NFP_THREADS"] != "1" else 2)
            }
            print(len(found), min(found))

        return 0

    # the classic search, NfpOptions.extendedSearch, and a search that NfpOptions.workLimit ends
    pieces = [
        lambda options=options: small_jobs(*options)
        for options in (("classic", 0, 0), ("extended", 1, 0), ("limited", 0, 100))
    ]
    bad = sum(piece() for piece in (*pieces, large_jobs, holes) if mine())

    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
