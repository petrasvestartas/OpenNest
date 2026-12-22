"""Sheets of different sizes: a sheet that takes no part must not stop the parts from using the next ones.

    python mixed_sheets_test.py path/to/nfp_nest.so

The "shapes" cases fail until the end of the sheet loop in NfpWorker.cpp (`else if (!config.inputOrder || aborted())`)
stops only when no other sheet size is left. Forum topics 174474 and 123926.

Also states the numbering the hosts rely on: a sheet id is the index of the sheet as supplied, empty ones counted.
"""
import ctypes as C
import sys

from part_rotations_test import L, RECT, TRI, Params

SMALL, BIG = (15, 15), (300, 200)


def solve(lib, parts, qty, sheets):
    ints = lambda v: (C.c_int * max(1, len(v)))(*v)
    dbl = lambda v: (C.c_double * max(1, len(v)))(*v)
    n, s = sum(qty), len(sheets)
    p = Params(placementType=1, rotations=4, mutationRate=10, populationSize=6, seed=1, curveTolerance=0.72,
               clipperScale=1e5, rotationLimit=360, useHoles=1, clipByRects=1, mode=1, generations=3, useParallel=1,
               edgeSamples=-1, exactNfp=1, stagnationGens=-1, smartRotations=1)
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([0] * n), ints([0] * n), C.c_int(), C.c_double()
    rc = lib.nfp_nest(len(parts), ints([len(q) for q in parts]), dbl([c for q in parts for pt in q for c in pt]),
                      ints(qty), ints([0] * len(parts)), ints([0] * len(parts)), ints([]), dbl([]), s, ints([4] * s),
                      dbl([c for w, h in sheets for c in (0, 0, w, 0, w, h, 0, h)]), ints([0] * s), ints([]), dbl([]),
                      C.byref(p), tx, ty, ang, sid, idx, C.byref(ns), C.byref(fit))
    assert rc >= 0, rc
    return sorted(sid), ns.value


def main():
    lib = C.CDLL(sys.argv[1])
    bad = 0
    for kind, parts in (("rectangles", [RECT]), ("shapes", [L, TRI])):
        for name, sheets, allowed in (("small first", [SMALL, BIG, BIG], {1, 2}), ("small between", [BIG, SMALL, BIG], {0, 2}),
                                      ("two small first", [SMALL, SMALL, BIG], {2})):
            ids, used = solve(lib, parts, [4] * len(parts), sheets)
            ok = set(ids) <= allowed
            bad += not ok
            print("ok  " if ok else "FAIL", kind, "/", name, "sheet ids", ids, "sheets reported", used)
        ids, used = solve(lib, parts, [40 // len(parts)] * len(parts), [BIG, SMALL, BIG, BIG])
        ok = 2 in ids and 1 not in ids
        bad += not ok
        print("ok  " if ok else "FAIL", kind, "/ more than one sheet, small second:", {i: ids.count(i) for i in set(ids)}, "reported", used)
    sys.exit(bad > 0)


if __name__ == "__main__":
    main()
