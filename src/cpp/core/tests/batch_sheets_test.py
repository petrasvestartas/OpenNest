"""Several batches on one set of sheets: python batch_sheets_test.py nfp_nest.so nest_physics.so nest_constructive.so [--quick] [--part 1/4]

Further batches get copies of the last set, moved to the side. Every part has to lie inside the sheet it is given, the margin
included, and no sheet may hold parts of two batches. OpenNest2 runs its attempts on copies of the job. With the strict order
the numbers of the sheets follow the order of the parts, also when they are added in another one.
"""

import argparse
import ctypes as C
import itertools
import math
import os
import random
import shutil
import sys
import tempfile

from shares import mine
from solve_test import Job
from solve_test import load
from solve_test import options
from solve_test import rectangle

NAMES = "OpenNest2", "Collision", "Constructive"
EPS = 1e-4
COPIES = 2  # of each of the 8 parts of a batch; with these sheets a batch needs two or more
# The least work with which the attempts still find different layouts: the test is about where they
# end up, not how good they are.
LITTLE_WORK = dict(rounds=100, restarts=1, generations=2, population=2)
os.environ["NC_LS_MOVES"] = (
    # of the layout search of Constructive, enough to change most layouts; without it 100 per part
    "300"
)


def shapes(seed, count):
    """Uneven parts, so that another attempt than the first one is often the best."""
    r = random.Random(seed)

    for _ in range(count):
        turns = sorted(r.uniform(0, 2 * math.pi) for _ in range(6))
        ring = [(80 * math.cos(t), 60 * math.sin(t)) for t in turns]
        yield ring + ring[:1]


def fault(lib, solver, seed, batches, sheets, rows, margin, spacing, order=0, **changed):
    """What is wrong with the layout, or an empty text."""
    job = Job(lib)

    for w, h, own in sheets:
        assert job.drawn_sheet(rectangle(w, h), copies=0 if order else 3, set=own) >= 0, job.error()

    # (batch, place in the order) of every part; the order is not the one they are added in
    lib.on_nest_batch_rows(job.job, rows)
    parts = []

    for b in range(batches):
        ranks = list(range(8))
        random.Random(seed + b).shuffle(ranks)

        for ring, rank in zip(shapes(100 * seed + b, 8), ranks):
            assert job.drawn_part(ring, copies=COPIES, batch=b, rank=rank) >= 0, job.error()
            parts.append((b, rank))

    if (
        job.solve(
            options(
                lib,
                solver,
                seed=seed,
                margin=margin,
                spacing=spacing,
                order=order,
                **LITTLE_WORK,
                **changed,
            )
        )
        < 0
    ):
        return job.error()

    placed, result, _ = job.drawn_result()
    placed = [p for p in placed if p[2] >= 0]

    if not placed:
        return "no part placed"

    batch_on, most = {}, 0.0
    edge_gap = spacing if margin < 0 else margin

    for part, _, sheet, ring in placed:
        if batch_on.setdefault(sheet, parts[part][0]) != parts[part][0]:
            return "a sheet with parts of two batches"

        edge = result[sheet][0][0]

        for k in (0, 1):
            low, high = min(p[k] for p in edge) + edge_gap, max(p[k] for p in edge) - edge_gap
            most = max(most, low - min(p[k] for p in ring), max(p[k] for p in ring) - high)

    if most > EPS:
        return f"a part {most:.4f} outside its sheet"

    if order == 2:  # no part on a sheet before that of an earlier part
        for b in range(batches):
            last = -1

            for rank in range(8):
                on = [sheet for part, _, sheet, _ in placed if parts[part] == (b, rank)]

                if on and min(on) < last:
                    return f"batch {b}: part {rank} on sheet {min(on)}, an earlier one on {last}"

                last = max([last, *on])

    return ""


def arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("libraries", nargs=3)
    parser.add_argument("--quick", action="store_true")

    return parser.parse_args()


def main():
    given = arguments()
    quick = given.quick
    failed = 0

    with tempfile.TemporaryDirectory() as folder:
        lib = load([shutil.copy(f, folder) for f in given.libraries][0])
        lib.on_nest_batch_rows.argtypes = [C.c_void_p, C.c_int]
        kinds = {
            "equal sheets": [(480, 330, 0)],
            "sheets of different size": [(480, 330, 0), (360, 250, 0), (250, 400, 0)],
            "two sets": [(480, 330, 0), (400, 290, 1), (330, 360, 1)],
        }

        def row(name, solver, batches, kind, cases):
            nonlocal failed
            cases = [case for case in cases if mine()]
            bad = [
                (c, f)
                for c in cases
                for f in [fault(lib, solver, batches=batches, sheets=kinds[kind], **c)]
                if f
            ]
            failed += bool(bad)
            print(
                "FAIL" if bad else "ok  ",
                f"{NAMES[solver]}, {batches} batches, {kind}, {name}: {len(cases) - len(bad)} of {len(cases)} right",
                flush=True,
            )

            for case, text in bad[:3]:
                print("        " + ", ".join(f"{k} {v}" for k, v in case.items()) + ": " + text)

        for solver, batches, kind in itertools.product(range(3), (1, 2, 4), kinds):
            if (
                kind == "two sets"
                and batches == 1
                or quick
                and (batches, kind) not in ((2, "equal sheets"), (4, "two sets"))
            ):
                continue

            below = (int(batches == 4),) if quick else (0, 1) if batches > 1 else (0,)
            tries = (1,) if solver != 0 else (3,) if quick else (1, 3)
            row(
                "any order",
                solver,
                batches,
                kind,
                (
                    dict(
                        seed=seed,
                        rows=rows,
                        margin=margin,
                        spacing=spacing,
                        attempts=attempts,
                        fewer_sheets=few,
                        layout_search=int(not quick or margin == 10),
                    )
                    for (margin, spacing), rows in itertools.product(
                        ((10, 0), (-1, 8)) if quick else ((0, 4), (10, 0), (10, 4), (-1, 8)), below
                    )
                    for attempts in tries
                    for seed in range(1, 2 if attempts == 1 else 3 if quick else 5)
                    for few in ((0,) if quick or seed > 1 else (0, 1))
                ),
            )

            if solver != 1:  # Collision has no order
                row(
                    "strict order",
                    solver,
                    batches,
                    kind,
                    (
                        dict(
                            seed=seed,
                            rows=0,
                            margin=10,
                            spacing=4,
                            attempts=attempts,
                            order=2,
                            fewer_sheets=0,
                        )
                        for attempts in tries
                        for seed in range(1, 3 if quick else 5)
                    ),
                )

    print("FAILED" if failed else "passed")

    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
