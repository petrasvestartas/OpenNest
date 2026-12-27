"""Tests the regular rows of NfpOptions.blocks: many equal parts, also with parts in their holes. Needs shapely.

    python rows_test.py NFP_LIB

Every layout is sound (no overlap, distance, sheet, rotation limits), the same seed gives the same one, and with blocks
no part more is left out and no more sheet area is needed than without. One job on a single sheet that the search alone does not reach.
"""

import ctypes as C
import math
import random
import sys
import time

from strict_order_test import job
from strict_order_test import placed
from strict_order_test import rect
from strict_order_test import solve
from strict_order_test import unsound

LIB = C.CDLL(sys.argv[1])
FAILS = []
U = [[0, 0], [160, 0], [160, 110], [130, 110], [130, 28], [30, 28], [30, 110], [0, 110]]
L = [[0, 0], [180, 0], [180, 35], [35, 35], [35, 140], [0, 140]]
FRAME = dict(
    outer=[[0, 0], [150, 0], [150, 22], [60, 60], [22, 140], [0, 140]],
    holes=[[[10, 10], [10, 30], [30, 30], [30, 10]]],
)


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what, flush=True)

    if not ok:
        FAILS.append(what)


def run(parts, sheets, blocks=1, order=0, **over):
    return solve(
        LIB,
        parts,
        sheets,
        order,
        dict(thinOutlines=1, exactFit=1, blocks=blocks),
        **{**dict(generations=4, compactionPasses=0), **over},
    )


def reach(part, r):
    """How far the copies of the first part go: sheets before the last one, and the smaller share of its length and height."""
    last = max(r["sheet"])
    ends = [
        placed(part, at).bounds for at, on in zip(r["at"][: part["qty"]], r["sheet"]) if on == last
    ]

    return 100 * (last + min(max(e[2] for e in ends) / 1400, max(e[3] for e in ends) / 900))


def main():
    stock = [dict(outer=rect(1000, 700))] * 8

    def used(r):
        return len({s for s in r["sheet"] if s >= 0})

    r = run([dict(outer=U, qty=45, rotations=2)], stock, spacing=3, sheetSpacing=3)
    check(used(r) == 1 and r["rc"] == 45, f"45 U with half turns on one sheet: {used(r)}")
    r = run([dict(outer=U, qty=45, rotations=2)], stock, 2, spacing=3, sheetSpacing=3)
    check(used(r) == 2 and r["rc"] == 45, f"blocks 2, without the rows: {used(r)}")
    # Parts for the holes of parts in rows: with them the frames need no more of the sheet than
    # alone.
    frame = dict(
        outer=[[0, 0], [260, 0], [60, 200]],
        holes=[[[45, 25], [65, 120], [165, 25]]],
        qty=40,
        rotations=4,
    )
    small, sheet = dict(outer=rect(48, 42), qty=40, rotations=4), [dict(outer=rect(1400, 900))] * 4
    alone, both = (
        run(parts, sheet, spacing=3, sheetSpacing=3) for parts in ([frame], [frame, small])
    )
    check(
        both["rc"] == 80 and reach(frame, both) <= reach(frame, alone) + 1e-6,
        f"40 triangles reach {reach(frame, alone):.0f}, with a small part in each {reach(frame, both):.0f}",
    )
    # A round sheet drawn with 1000 points: the rows stay on it and take no more than some times the
    # work of one with 72.
    work, over = [], dict(spacing=3, sheetSpacing=3, rotations=8)

    for points in (72, 1000):
        turn = [2 * math.pi * i / points for i in range(points)]
        sheets, parts = (
            [dict(outer=[(520 + 520 * math.cos(t), 520 + 520 * math.sin(t)) for t in turn])] * 3,
            [dict(outer=L, qty=40)],
        )
        start = time.process_time()
        r = run(parts, sheets, **over)
        work.append(time.process_time() - start)
        found = unsound(parts, sheets, r, dict(over, seed=0))
        check(
            r["rc"] == 40 and not found,
            f"40 L on a round sheet of {points} points: {used(r)} sheet(s) {found[:2]}",
        )

    check(work[1] < 12 * work[0], f"1000 points take {work[1] / work[0]:.1f} times the work of 72")
    bad = []

    for k in range(60):
        rng = random.Random(f"rows {k}")
        many = rng.choice((dict(outer=U), dict(outer=L), FRAME, *job(rng, "concave")[0][:3]))

        if max(x for x, _ in many["outer"]) > 690:
            continue

        others = [p for p in job(rng, "holes")[0] if max(x for x, _ in p["outer"]) < 690][
            : rng.randint(0, 3)
        ]
        parts = [dict(many, qty=rng.randint(6, 50), rotations=rng.choice((0, 1, 2, 4)))] + others
        rng.shuffle(parts)
        sheets = [
            dict(outer=rect(*rng.choice(((700, 500), (1000, 700), (500, 900))))) for _ in range(12)
        ]

        if k % 2:  # sheets of other shapes, some of them with a hole
            shape = rng.choice(
                (
                    [[0, 0], [1100, 0], [1100, 400], [600, 400], [600, 900], [0, 900]],
                    [[0, 0], [900, 0], [1100, 700], [150, 700]],
                    [
                        [
                            450 + 450 * math.cos(math.pi * i / 24),
                            450 + 450 * math.sin(math.pi * i / 24),
                        ]
                        for i in range(48)
                    ],
                )
            )
            sheets = [dict(outer=shape) for _ in range(12)]

        if rng.random() < 0.4:
            sheets[rng.randrange(3)]["holes"] = [[[300, 200], [300, 280], [390, 280], [390, 200]]]

        gap = rng.choice((0, 0, 4))
        over = dict(
            seed=k,
            spacing=gap,
            sheetSpacing=rng.choice((gap / 2, gap)),
            rotations=rng.choice((1, 4, 8)),
        )
        r, plain = run(parts, sheets, **over), run(parts, sheets, 0, **over)

        def area(r):
            return sum(
                max(x for x, _ in sheets[s]["outer"]) * max(y for _, y in sheets[s]["outer"])
                - 7200 * ("holes" in sheets[s])
                for s in {s for s in r["sheet"] if s >= 0}
            )

        found = unsound(parts, sheets, r, over)

        # fewer sheets with more area are right too: the search for an exact fit ends at the fewest
        # sheets the parts can need
        if r["rc"] < plain["rc"] or (
            r["rc"] == plain["rc"] and area(r) > area(plain) and used(r) >= used(plain)
        ):
            found.append(
                f"{r['rc']} parts on {used(r)} sheets ({area(r)}), without blocks {plain['rc']} on {used(plain)} ({area(plain)})"
            )

        if run(parts, sheets, **over) != r:
            found.append("another layout for the same seed")

        if any(
            run(parts, sheets, 1, order, **over) != run(parts, sheets, 0, order, **over)
            for order in (1, 2)
        ):
            found.append("an order of the parts: no blocks")

        bad += [f"job {k}: {f}" for f in found]

    check(not bad, "random jobs with many equal parts" + "".join("\n        " + b for b in bad[:8]))
    print(f"\n{len(FAILS)} failure(s)")

    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
