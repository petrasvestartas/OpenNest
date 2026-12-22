"""Validity sweep in exact mode on generated grid-aligned jobs (spacing 0, quarter turns): equal edge lengths
and flush fits are what exposed the deep-overlap NFP defect (111 of 300 runs overlapped before the fix, 0 after).

    python exact_mode_sweep.py nfp_nest.so 150 1,2        (needs shapely; one thread: NFP_THREADS=1)
"""
import ctypes as C, math, random, sys, json
from shapely.geometry import Polygon
from shapely import affinity
F = ("placementType:i rotations:i mutationRate:i populationSize:i seed:i curveTolerance:d clipperScale:d spacing:d "
     "sheetSpacing:d rotationLimit:d useHoles:i exploreConcave:i clipByHull:i clipByRects:i simplify:i mode:i "
     "generations:i numSeeds:i useParallel:i timeBudgetSecs:d maxSheets:i edgeSamples:i compactionPasses:i "
     "tryAllRotations:i exactNfp:i stagnationGens:i exactVoids:i smartRotations:i rotationTiltDeg:d").split()
class P(C.Structure): _fields_ = [(n, C.c_int if t == "i" else C.c_double) for n, t in (s.split(":") for s in F)]
def shapes(rng, u):
    out = []
    for _ in range(rng.randint(10, 18)):
        k = rng.random(); w, h = rng.randint(2, 9), rng.randint(2, 9)
        if k < 0.35: p = [(0, 0), (w, 0), (w, h), (0, h)]
        elif k < 0.55: a = rng.randint(1, h - 1); p = [(0, 0), (w, a), (w, h), (0, h)]          # trapezoid
        elif k < 0.7: p = [(0, 0), (w, 0), (rng.randint(0, w), h)]                             # triangle
        elif k < 0.85: a, b = rng.randint(1, w - 1), rng.randint(1, h - 1); p = [(0, 0), (w, 0), (w, b), (a, b), (a, h), (0, h)]   # L
        else: a = rng.randint(1, max(1, w // 2)); b = rng.randint(1, h - 1); p = [(0, 0), (w, 0), (w, h), (w - a, h), (w - a, b), (a, b), (a, h), (0, h)] if w - a > a else [(0, 0), (w, 0), (w, h), (0, h)]
        out.append([(x * u, y * u) for x, y in p])
    return out
lib = C.CDLL(sys.argv[1]); n_inst = int(sys.argv[2]); seeds = [int(s) for s in sys.argv[3].split(",")]
ints = lambda v: (C.c_int * max(1, len(v)))(*v); dbl = lambda v: (C.c_double * max(1, len(v)))(*v)
runs = bad = 0; badlist = []
for inst in range(n_inst):
    rng = random.Random(1000 + inst); u = rng.choice([10.0, 26.31315815786842, 7.3])
    parts = shapes(rng, u); H = 24 * u; L = 400 * u; n = len(parts)
    for seed in seeds:
        p = P(placementType=1, rotations=4, mutationRate=10, populationSize=10, seed=seed, curveTolerance=0.72, clipperScale=1e5,
              rotationLimit=360, clipByRects=1, mode=1, generations=3, edgeSamples=-1, compactionPasses=-1 if inst % 2 else 0,
              tryAllRotations=1, exactNfp=1, stagnationGens=-1, useParallel=inst % 3 == 0)
        tx, ty, ang = dbl([0.0] * n), dbl([0.0] * n), dbl([0.0] * n); sid, idx, ns, fit = ints([-1] * n), ints([0] * n), C.c_int(), C.c_double()
        rc = lib.nfp_nest(n, ints([len(q) for q in parts]), dbl([c for q in parts for pt in q for c in pt]), ints([1] * n), ints([4] * n), ints([0] * n), None, None,
                          1, ints([4]), dbl([0, 0, L, 0, L, H, 0, H]), ints([0]), None, None, C.byref(p), tx, ty, ang, sid, idx, C.byref(ns), C.byref(fit))
        placed = [affinity.translate(affinity.rotate(Polygon(parts[i]), ang[i], origin=(0, 0)), tx[i], ty[i]) for i in range(n) if sid[i] >= 0]
        worst = max((placed[a].intersection(placed[b]).area for a in range(len(placed)) for b in range(a + 1, len(placed))), default=0)
        out = any(q.bounds[0] < -1e-3 or q.bounds[1] < -1e-3 or q.bounds[2] > L + 1e-3 or q.bounds[3] > H + 1e-3 for q in placed)
        runs += 1
        if worst > 1e-2 * u * u or out or rc != n: bad += 1; badlist.append((inst, seed, round(worst / (u * u), 2), out, rc, n))
print(json.dumps({"lib": sys.argv[1], "runs": runs, "invalid": bad, "cases": badlist[:40]}))
