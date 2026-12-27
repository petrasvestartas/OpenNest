"""Sheets of different sizes: a sheet that takes no part must not stop the parts from using the next ones.

    python mixed_sheets_test.py path/to/nfp_nest.so

The solver used to stop at the first sheet that took no part. Forum topics 174474 and 123926.

Also states the numbering the hosts rely on: a sheet id is the index of the sheet as supplied, empty ones counted.
Checked in all three modes, with Input Order off and on, and for sheets with holes:
- a small sheet first, between, several in a row, and several kinds of small sheet;
- a part that fits no sheet is left out, the others are placed;
- a skipped sheet does not change the layout or its fitness, and the number of sheets counts the used ones;
- thousands of copies of a sheet that takes nothing are decided once.
"""

import ctypes as C
import os
import sys

from part_rotations_test import RECT
from part_rotations_test import TRI
from part_rotations_test import L
from part_rotations_test import Params

sys.path.append(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "core", "tests")
)
from fair_time import Clock  # noqa: E402

SMALL, BIG = (15, 15), (300, 200)
HUGE = [(0, 0), (500, 0), (500, 400), (0, 400)]  # fits no sheet here
HOLE = [(100, 60), (100, 140), (200, 140), (200, 60)]
WINDOW = [(1, 1), (1, 199), (299, 199), (299, 1)]  # a sheet that is nearly all hole


class Options(C.Structure):
    _fields_ = [("structSize", C.c_int), ("inputOrder", C.c_int)]


def rect(size):
    return [(0, 0), (size[0], 0), (size[0], size[1]), (0, size[1])]


def solve(lib, parts, qty, sheets, holes=None, mode=1, order=0, seconds=0.0):
    """sheets: sizes. holes: per sheet, a list of outlines. Returns (sheet id per copy, sheets, fitness, places)."""

    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbl(v):
        return (C.c_double * max(1, len(v)))(*v)

    n, s = sum(qty), len(sheets)
    holes = holes or [[] for _ in sheets]
    p = Params(
        placementType=1,
        rotations=4,
        mutationRate=10,
        populationSize=6,
        seed=1,
        curveTolerance=0.72,
        clipperScale=1e5,
        rotationLimit=360,
        useHoles=1,
        clipByRects=1,
        mode=mode,
        generations=3,
        numSeeds=2,
        useParallel=1,
        timeBudgetSecs=seconds,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=1,
        stagnationGens=-1,
        smartRotations=1,
    )
    o = Options(C.sizeof(Options), order)
    tx, ty, ang = (dbl([0.0] * n) for _ in range(3))
    sid, idx, ns, fit = ints([0] * n), ints([0] * n), C.c_int(), C.c_double()
    rc = lib.nfp_nest_ex(
        len(parts),
        ints([len(q) for q in parts]),
        dbl([c for q in parts for pt in q for c in pt]),
        ints(qty),
        ints([0] * len(parts)),
        ints([0] * len(parts)),
        ints([]),
        dbl([]),
        s,
        ints([4] * s),
        dbl([c for size in sheets for pt in rect(size) for c in pt]),
        ints([len(h) for h in holes]),
        ints([len(r) for h in holes for r in h]),
        dbl([c for h in holes for r in h for pt in r for c in pt]),
        C.byref(p),
        C.byref(o),
        tx,
        ty,
        ang,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    assert rc >= 0, rc
    assert rc == sum(i >= 0 for i in sid), "the return value is the number of placed copies"

    return list(sid), ns.value, fit.value, [(tx[k], ty[k], ang[k]) for k in range(n)]


def main():
    lib = C.CDLL(sys.argv[1])
    lib.nfp_nest_ex.restype = C.c_int
    bad = 0

    def check(ok, *text):
        nonlocal bad
        bad += not ok

        if not ok:
            print("FAIL", *text)

        return ok

    for mode in (0, 1, 2):
        for order in (0, 1):
            where = f"mode {mode}, input order {order}:"
            wrong = bad

            for kind, parts in (("rectangles", [RECT]), ("shapes", [L, TRI])):
                qty = [4] * len(parts)

                for name, sheets, allowed in (
                    ("small first", [SMALL, BIG, BIG], {1}),
                    ("small between", [BIG, SMALL, BIG], {0}),
                    ("two small first", [SMALL, SMALL, BIG], {2}),
                    ("three kinds of small", [SMALL, (20, 10), SMALL, (10, 20), BIG], {4}),
                ):
                    ids, used, _, _ = solve(lib, parts, qty, sheets, mode=mode, order=order)
                    check(
                        set(ids) <= allowed and used == 1,
                        where,
                        kind,
                        "/",
                        name,
                        "sheet ids",
                        sorted(ids),
                        "sheets",
                        used,
                    )

                ids, used, _, _ = solve(
                    lib,
                    parts,
                    [40 // len(parts)] * len(parts),
                    [BIG, SMALL, BIG, BIG],
                    mode=mode,
                    order=order,
                )
                check(
                    set(ids) == {0, 2} and used == 2,
                    where,
                    kind,
                    "/ more than one sheet, small second:",
                    {i: ids.count(i) for i in set(ids)},
                    "sheets",
                    used,
                )
                # a part that fits no sheet, first in the list: left out, and the others are placed
                ids, used, _, _ = solve(
                    lib, [HUGE] + parts, [1] + qty, [SMALL, BIG], mode=mode, order=order
                )
                check(
                    ids[0] == -1 and set(ids[1:]) == {1} and used == 1,
                    where,
                    kind,
                    "/ part too large for every sheet:",
                    ids,
                )
                # the time limit ends the search, not the walk through the sheets
                ids, used, _, _ = solve(
                    lib, parts, qty, [SMALL] * 50 + [BIG], mode=mode, order=order, seconds=0.5
                )
                check(
                    set(ids) == {50} and used == 1,
                    where,
                    kind,
                    "/ time limit, 50 small sheets first:",
                    sorted(ids),
                )

            # sheets with holes: a small one before a holed one, and a sheet that is nearly all hole
            for name, sheets, holes, allowed in (
                ("small, then one with a hole", [SMALL, BIG], [[], [HOLE]], {1}),
                ("nearly all hole, then a whole one", [BIG, BIG], [[WINDOW], []], {1}),
                ("all hole between", [BIG, BIG, BIG], [[WINDOW], [WINDOW], []], {2}),
            ):
                ids, used, _, _ = solve(
                    lib, [L, TRI], [4, 4], sheets, holes, mode=mode, order=order
                )
                check(
                    set(ids) == allowed and used == 1,
                    where,
                    "holes /",
                    name,
                    "sheet ids",
                    sorted(ids),
                    "sheets",
                    used,
                )

            # a skipped sheet costs nothing: the same places and the same fitness as without it
            _, _, fit, places = solve(lib, [L, TRI], [4, 4], [BIG, BIG], mode=mode, order=order)

            for name, sheets in (
                ("one small first", [SMALL, BIG, BIG]),
                ("small ones around", [SMALL, (20, 10), BIG, SMALL, BIG]),
            ):
                _, _, fit2, places2 = solve(lib, [L, TRI], [4, 4], sheets, mode=mode, order=order)
                same = all(
                    abs(u - v) < 1e-9 for p, q in zip(places, places2) for u, v in zip(p, q)
                )  # sheets lie elsewhere
                check(
                    same and fit2 == fit,
                    where,
                    "skipped sheets change the result /",
                    name,
                    "fitness",
                    fit,
                    fit2,
                )

            # thousands of sheets that take nothing: decided once for the shape, not sheet by sheet
            clock = Clock()
            ids, used, _, _ = solve(
                lib,
                [L, TRI],
                [4, 4],
                [SMALL] * 1500 + [BIG] + [SMALL] * 1500,
                mode=mode,
                order=order,
            )
            seconds = clock.work()
            check(
                set(ids) == {1500} and used == 1 and seconds < 2.0,
                where,
                f"3000 small sheets: {seconds:.1f} s, sheet ids",
                set(ids),
            )
            ids, used, _, _ = solve(lib, [HUGE, L], [1, 4], [BIG] * 3000, mode=mode, order=order)
            check(
                ids == [-1, 0, 0, 0, 0] and used == 1,
                where,
                "3000 equal sheets, one part too large:",
                ids,
            )
            print(
                "ok  " if bad == wrong else "FAIL",
                where,
                "small sheets, holes, a part too large, fitness, 3000 sheets",
            )

    sys.exit(bad > 0)


if __name__ == "__main__":
    main()
