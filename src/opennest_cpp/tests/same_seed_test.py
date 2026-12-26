"""The same input, seed and settings must give the same layout, bit by bit, whatever the threads do.

    python same_seed_test.py path/to/nfp_nest.so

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

from part_rotations_test import Params

RUNS = 20
SEEDS = (1, 2, 3, 4, 5, 6)


def rect(w, h, x=0, y=0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def blob(size, points=60):
    rnd = random.Random(1)
    a, b = rnd.uniform(0.1, 0.3), rnd.uniform(0, 6)
    turn = [2 * math.pi * i / points for i in range(points)]
    return [(size * (1 + a * math.sin(3 * t + b)) * math.cos(t), size * (1 + a * math.sin(3 * t + b)) * math.sin(t))
            for t in turn]


PARTS = [([(0, 0), (40, 0), (40, 12), (12, 12), (12, 30), (0, 30)], [], 4),
         ([(300, -50), (330, -46), (308, -24)], [], 4),
         (rect(36, 36), [rect(22, 22, 7, 7)], 2), (rect(9, 6), [], 4), (blob(10), [], 2)]
SHEETS = [(rect(150, 110, x, 20), [rect(20, 14, x + 60, 60)]) for x in (500, 700)]


class Options(C.Structure):
    _fields_ = [(n, C.c_int) for n in "structSize inputOrder simplifiedSearch extendedSearch skipHoles tidy blocks thinOutlines exactFit workLimit".split()]


def solve(lib, seed, work=0):
    ints = lambda v: (C.c_int * max(1, len(v)))(*v)
    dbl = lambda v: (C.c_double * max(1, len(v)))(*v)
    size = lambda rings: ints([len(r) for r in rings])
    xy = lambda rings: dbl([c for r in rings for p in r for c in p])
    n = sum(q for *_, q in PARTS)
    p = Params(placementType=1, rotations=8, mutationRate=10, populationSize=10, seed=seed, curveTolerance=0.3,
               clipperScale=1e5, rotationLimit=360, useHoles=1, clipByRects=1, mode=1, generations=3, numSeeds=4,
               useParallel=1, edgeSamples=-1, tryAllRotations=1, exactNfp=1, stagnationGens=30)
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([0] * n), ints([0] * n), C.c_int(), C.c_double()
    outer, holes = [o for o, *_ in PARTS], [h for _, hs, _ in PARTS for h in hs]
    souter, sholes = [o for o, _ in SHEETS], [h for _, hs in SHEETS for h in hs]
    options = Options(structSize=C.sizeof(Options), workLimit=work, blocks=work > 0, exactFit=work > 0)
    if work:                                    # so many generations that only the work ends them; the clock would after a minute
        p.generations, p.stagnationGens, p.timeBudgetSecs = 100000, -1, 60
    rc = lib.nfp_nest_ex(len(PARTS), size(outer), xy(outer), ints([q for *_, q in PARTS]), ints([0] * len(PARTS)),
                         ints([len(h) for _, h, _ in PARTS]), size(holes), xy(holes), len(SHEETS), size(souter),
                         xy(souter), ints([len(h) for _, h in SHEETS]), size(sholes), xy(sholes), C.byref(p), C.byref(options),
                         tx, ty, ang, sid, idx, C.byref(ns), C.byref(fit))
    assert rc >= 0, rc
    assert min(sid) >= 0, "a part was left out"
    return repr([(idx[k], sid[k], tx[k], ty[k], ang[k]) for k in range(n)])


def main():
    if len(sys.argv) > 2:                       # one thread count: the library reads it once
        lib = C.CDLL(sys.argv[1])
        for seed in SEEDS:
            found = {solve(lib, seed, int(os.environ["WORK"])) for _ in range(RUNS if os.environ["NFP_THREADS"] != "1" else 2)}
            print(len(found), min(found))
        return 0
    bad = 0
    # the classic search, NfpOptions.extendedSearch, and a search that NfpOptions.workLimit ends
    for name, extended, work in (("classic", 0, 0), ("extended", 1, 0), ("limited", 0, 100)):
        first = {}
        for threads in (1, 2, 8):
            run = subprocess.run([sys.executable, __file__, sys.argv[1], "child"], stdout=subprocess.PIPE, text=True, check=True,
                                 env={**os.environ, "NFP_THREADS": str(threads), "NFP_X_EXTENDEDSEARCH": str(extended), "WORK": str(work)})
            different = 0
            for seed, line in zip(SEEDS, run.stdout.splitlines(), strict=True):
                count, layout = line.split(" ", 1)
                different += count != "1" or first.setdefault(seed, layout) != layout
            bad += different
            print(f"{'FAIL' if different else 'ok  '} {name} search, {threads} threads: "
                  f"{different} of {len(SEEDS)} seeds not repeatable")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
