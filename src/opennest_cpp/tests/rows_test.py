"""Tests the regular rows of NfpOptions.blocks: many equal parts. Needs shapely.

    python rows_test.py NFP_LIB

Every layout is sound (no overlap, distance, sheet, rotation limits), the same seed gives the same one, and with blocks
no part more is left out and no more sheet area is needed than without. One job on a single sheet that the search alone does not reach.
"""
import ctypes as C
import random
import sys

from strict_order_test import job, rect, solve, unsound

LIB = C.CDLL(sys.argv[1])
FAILS = []
U = [[0, 0], [160, 0], [160, 110], [130, 110], [130, 28], [30, 28], [30, 110], [0, 110]]
L = [[0, 0], [180, 0], [180, 35], [35, 35], [35, 140], [0, 140]]
FRAME = dict(outer=[[0, 0], [150, 0], [150, 22], [60, 60], [22, 140], [0, 140]], holes=[[[10, 10], [10, 30], [30, 30], [30, 10]]])


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what, flush=True)
    if not ok:
        FAILS.append(what)


def run(parts, sheets, blocks=1, order=0, **over):
    return solve(LIB, parts, sheets, order, dict(thinOutlines=1, exactFit=1, blocks=blocks), **{**dict(generations=4, compactionPasses=0), **over})


def main():
    stock = [dict(outer=rect(1000, 700))] * 8
    used = lambda r: len({s for s in r["sheet"] if s >= 0})
    r = run([dict(outer=U, qty=45, rotations=2)], stock, spacing=3, sheetSpacing=3)
    check(used(r) == 1 and r["rc"] == 45, f"45 U with half turns on one sheet: {used(r)}")
    r = run([dict(outer=U, qty=45, rotations=2)], stock, 2, spacing=3, sheetSpacing=3)
    check(used(r) == 2 and r["rc"] == 45, f"blocks 2, without the rows: {used(r)}")
    bad = []
    for k in range(40):
        rng = random.Random(f"rows {k}")
        many = rng.choice((dict(outer=U), dict(outer=L), FRAME, *job(rng, "concave")[0][:3]))
        if max(x for x, _ in many["outer"]) > 690:
            continue
        others = [p for p in job(rng, "holes")[0] if max(x for x, _ in p["outer"]) < 690][:rng.randint(0, 3)]
        parts = [dict(many, qty=rng.randint(6, 50), rotations=rng.choice((0, 1, 2, 4)))] + others
        rng.shuffle(parts)
        sheets = [dict(outer=rect(*rng.choice(((700, 500), (1000, 700), (500, 900))))) for _ in range(12)]
        if rng.random() < 0.3:
            sheets[rng.randrange(3)]["holes"] = [[[100, 100], [100, 180], [190, 180], [190, 100]]]
        gap = rng.choice((0, 0, 4))
        over = dict(seed=k, spacing=gap, sheetSpacing=rng.choice((gap / 2, gap)), rotations=rng.choice((1, 4, 8)))
        r, plain = run(parts, sheets, **over), run(parts, sheets, 0, **over)
        area = lambda r: sum(max(x for x, _ in sheets[s]["outer"]) * max(y for _, y in sheets[s]["outer"]) - 7200 * ("holes" in sheets[s]) for s in {s for s in r["sheet"] if s >= 0})
        found = unsound(parts, sheets, r, over)
        if (len(r["sheet"]) - r["rc"], area(r)) > (len(r["sheet"]) - plain["rc"], area(plain)):
            found.append(f"{r['rc']} parts on {used(r)} sheets ({area(r)}), without blocks {plain['rc']} on {used(plain)} ({area(plain)})")
        if run(parts, sheets, **over) != r:
            found.append("another layout for the same seed")
        if any(run(parts, sheets, 1, order, **over) != run(parts, sheets, 0, order, **over) for order in (1, 2)):
            found.append("an order of the parts: no blocks")
        bad += [f"job {k}: {f}" for f in found]
    check(not bad, "random jobs with many equal parts" + "".join("\n        " + b for b in bad[:8]))
    print(f"\n{len(FAILS)} failure(s)")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
