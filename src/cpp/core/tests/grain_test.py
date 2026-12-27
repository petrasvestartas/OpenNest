"""Grain: every part lies with its grain along the grain of its sheet. Checked from the outlines where they lie.

python src/cpp/core/tests/grain_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE [--quick] [--before NFP_NEST_WITHOUT_GRAIN]
"""

import ctypes as C
import itertools
import math
import sys
import tempfile
import threading
import time

import kerf_test as K
from shapely.geometry import Polygon

solve, check, NAMES = K.solve, K.check, K.SOLVERS
R = solve.rectangle
FLAG = [
    (0, 0),
    (150, 0),
    (150, 40),
    (60, 40),
    (60, 95),
    (0, 80),
    (0, 0),
]  # looks different after every turn and when mirrored
WEDGE = [(500, 700), (590, 720), (560, 790), (500, 700)]
FRAME = (R(130, 90, 40, 40), R(60, 40, 75, 65))


def turned(ring, degrees):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return [(c * x - s * y, s * x + c * y) for x, y in ring]


def grain(lib, job, parts=(), sheets=()):
    """parts: {number: (degrees, one way)}, sheets: {number: degrees}"""

    for p, (degrees, one_way) in dict(parts).items():
        assert lib.on_nest_part_grain(job.job, p, C.c_double(degrees), one_way) == 0, job.error()

    for s, degrees in dict(sheets).items():
        assert lib.on_nest_sheet_grain(job.job, s, C.c_double(degrees)) == 0, job.error()


def away(angle, period):
    """How far an angle in degrees is from the next multiple of the period."""
    return abs(angle - period * round(angle / period))


def turn_of(drawn, placed):
    """(degrees, mirrored) from the first edge and the area with its sign"""

    def area(r):
        return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(r, r[1:]))

    def shift(r):
        return [(x - r[0][0], y - r[0][1]) for x, y in r]

    drawn, placed = shift(drawn), shift(placed)

    return (
        math.degrees(math.atan2(placed[1][1], placed[1][0])),
        area(drawn) * area(placed) < 0,
        math.degrees(math.atan2(drawn[1][1], drawn[1][0])),
    )


def worst_grain(job, placed, parts, sheet_grain):
    """The largest angle between the grain of a part and that of its sheet."""
    worst = 0.0

    for part, _, sheet, outline in placed:
        if part not in parts or sheet < 0:
            continue

        degrees, one_way = parts[part]
        now, mirrored, before = turn_of(job.parts[part][0], outline)
        lies = now - (degrees - before) if mirrored else now + (degrees - before)
        worst = max(worst, away(lies - sheet_grain(sheet), 360 if one_way else 180))

    return worst


def valid(lib, job, spacing=0.0, margin=0.0):
    """Shapes kept, inside the sheets as drawn, apart. The solvers let parts that touch overlap by some 0.00001."""
    sheets = [Polygon(rings[0], rings[1:]) for rings, _ in job.drawn_result()[1]]
    placed = K.placed_rings(lib, job)
    size = all(
        abs(p.area - Polygon(job.parts[k[0]][0], job.parts[k[0]][1:]).area) < 1e-6 * p.area
        for k, (_, p) in placed.items()
    )
    inside = max(
        [p.difference(sheets[s].buffer(1e-3 - margin)).area for s, p in placed.values()], default=0
    )
    near = min(
        [
            a.distance(b) if a.buffer(-1e-4).intersection(b).is_empty else -1
            for (s, a), (t, b) in itertools.combinations(placed.values(), 2)
            if s == t
        ],
        default=9e9,
    )

    return size and inside < 1e-3 and near > spacing - 2e-3, (size, inside, near)


def angles(lib):
    for solver, name in enumerate(NAMES):
        for case, (one_way, along, given, extra) in enumerate(
            (
                (0, 0, (0, 90, 30, 17.3), {}),
                (1, 0, (0, 90, 200, -45), {"exact_fit": 1}),
                (0, 90, (0, 90, 30, 180), {"spacing": 3, "margin": 5}),
                (1, 90, (0, 270, 10, 90), {"mirror": 1}),
                (0, 25, (0, 25, 90, 1e3), {"mirror": 1, "spacing": 2}),
                (1, 180, (0, 180, 1, 2), {"mirror": 1}),
                (0, 0, (0, 90, 45, 0), {"kerf": 1.5}),
                (0, 0, (0, 90, 45, 0), {"order": 2}),
            )
        ):
            if K.QUICK and case not in (3, 6, 7):
                continue

            if "order" in extra and solver == 1:
                continue

            job = solve.Job(lib)
            job.drawn_sheet(R(620, 430, 20, -50), copies=0)

            for ring in (FLAG, WEDGE):
                job.drawn_part(ring, copies=6)

            job.drawn_part(*FRAME, copies=5)
            job.drawn_part(R(50, 30, -900, 0), copies=6)
            job.drawn_part(WEDGE, copies=3, rotations=4)  # no grain, its own limit
            parts = {p: (d, one_way) for p, d in enumerate(given)}
            grain(lib, job, parts, {0: along})
            left = job.solve(K.options(lib, solver, **({"spacing": 0} | extra)))
            placed, _, messages = job.drawn_result()
            title = f"{name}, sheet {along}, parts {given}, {'one way' if one_way else 'either way'}, {extra}"
            worst = worst_grain(job, placed, parts, lambda s: along)
            check(
                f"{title}: along the grain", left == 0 and worst < 1e-6, (left, worst, job.error())
            )
            check(
                f"{title}: apart and inside",
                *valid(
                    lib,
                    job,
                    max(extra.get("spacing", 0), extra.get("kerf", 0)),
                    extra.get("margin", 0),
                ),
            )
            limit = max(
                away(turn_of(WEDGE, o)[0] - turn_of(WEDGE, o)[2], 90)
                for p, _, s, o in placed
                if p == 4
            )
            check(
                f"{title}: another part keeps its own limit",
                limit < 1e-6 or extra.get("mirror") and solver == 2,
                limit,
            )
            check(f"{title}: no message", not [m for m in messages if m[0] == 9], messages)


def sheets_that_differ(lib):
    for solver, name in enumerate(NAMES):
        for one_way, along in (
            (0, (0, 90, 90)),
            (1, (90, 0, 180)),
            (1, (30, 120, -60)),
            (0, (10, 190, 100)),
        )[1 if K.QUICK else 0 : 2 if K.QUICK else 4]:
            job = solve.Job(lib)
            shapes = [
                R(430, 300),
                R(300, 500, 600, 40),
                [
                    (1000, 0),
                    (1500, 0),
                    (1500, 200),
                    (1300, 200),
                    (1300, 350),
                    (1000, 350),
                    (1000, 0),
                ],
            ]

            for ring in shapes:
                job.drawn_sheet(ring, copies=1)

            job.drawn_part(FLAG, copies=12)
            job.drawn_part(WEDGE, copies=8)
            job.drawn_part(R(80, 25), copies=10)
            parts = {0: (0, one_way), 1: (40, one_way)}
            grain(lib, job, parts, dict(enumerate(along)))
            left = job.solve(K.options(lib, solver, spacing=2, exact_fit=1, rotations=4))
            placed, sheets, messages = job.drawn_result()
            title = f"{name}, sheets with grain {along}, {'one way' if one_way else 'either way'}"
            on = {s for _, _, s, _ in placed if s >= 0}
            check(
                f"{title}: along the grain",
                left >= 0
                and worst_grain(job, placed, parts, lambda s: along[s]) < 1e-6
                and len(on) > 1,
                (left, worst_grain(job, placed, parts, lambda s: along[s]), on, job.error()),
            )
            check(f"{title}: apart and inside", *valid(lib, job, 2, 2))
            check(
                f"{title}: the sheets stay as drawn",
                all(
                    max(math.dist(a, b) for a, b in zip(r[0][0], ring)) == 0
                    for r, ring in zip(sheets, shapes)
                ),
            )
            free = max(
                away(turn_of(job.parts[2][0], o)[0], 90)
                for p, _, s, o in placed
                if p == 2 and s >= 0
            )
            check(f"{title}: a part without grain keeps the general limit", free < 1e-6, free)

    # Batches on copies of the last sheets, which are turned for the solver
    for solver, name in enumerate(NAMES):
        job = solve.Job(lib)
        job.drawn_sheet(R(400, 300), copies=1)
        job.drawn_sheet(R(300, 420, 500, 0), copies=1)

        for batch in range(3):
            job.drawn_part(FLAG, copies=9, batch=batch)

        parts = {p: (20 * p, 0) for p in range(3)}
        grain(lib, job, parts, {0: 0, 1: 90})
        left = job.solve(K.options(lib, solver, spacing=1))
        placed, sheets, _ = job.drawn_result()
        wide = [Polygon(r[0]).bounds for r, _ in sheets]
        worst = worst_grain(
            job, placed, parts, lambda s: 0 if wide[s][2] - wide[s][0] > 350 else 90
        )
        check(
            f"{name}, three batches: along the grain",
            left >= 0 and worst < 1e-6 and len(sheets) > 2,
            (left, worst, len(sheets)),
        )
        check(f"{name}, three batches: apart and inside", *valid(lib, job, 1, 1))
        check(
            f"{name}, three batches: the copies of the sheets do not overlap",
            all(
                Polygon(a[0]).intersection(Polygon(b[0])).area == 0
                for (a, _), (b, _) in itertools.combinations(sheets, 2)
            ),
        )


def few_parts(lib):
    """The search over which parts share a sheet, which turns parts edge against edge."""

    for solver, name in enumerate(NAMES):
        for one_way in (0, 1):
            job = K.few_job(lib)
            parts = {
                0: (0, one_way),
                1: (90, one_way),
                2: (0, one_way),
                3: (35, one_way),
            }  # the last one has none
            grain(lib, job, parts, {0: 90})
            left = job.solve(K.options(lib, solver, spacing=2, rotations=0, fewer_sheets=1))
            placed, sheets, _ = job.drawn_result()
            title = f"{name}, few parts a sheet, {'one way' if one_way else 'either way'}"
            worst = worst_grain(job, placed, parts, lambda s: 90)
            check(f"{title}: along the grain", left == 0 and worst < 1e-6, (left, worst))
            check(f"{title}: apart and inside", *valid(lib, job, 2, 2))


def given_groups(lib):
    """Groups that are not as drawn, as Grasshopper gives them. The placements turn the outlines as given. In Collision the rotations
    of the options are then only the angles in which a part without a number of its own starts, with a grain in the job or without."""

    def at(m, r):
        return [(m[2] * x + m[3] * y + m[6], m[4] * x + m[5] * y + m[7]) for x, y in r]

    for solver, name in enumerate(NAMES):
        for one_way, along, set2 in ((0, (0, 90), 0), (1, (90, 90), 0), (1, (30, 210), 1)):
            job = solve.Job(lib)
            shapes, sheets = [FLAG, WEDGE, R(80, 25)], [R(620, 430, 20, -50), R(500, 520, 900, 0)]

            for s, ring in enumerate(sheets):
                job.sheet(ring, set=s * set2)

            for p, ring in enumerate(shapes):
                job.part(ring, copies=8, batch=set2 * min(p, 1))

            parts = {0: (0, one_way), 1: (40, one_way)}
            grain(lib, job, parts, dict(enumerate(along)))

            for again in range(2):
                left = job.solve(K.options(lib, solver, rotations=4))
                found = job.result()
                worst = max(
                    [
                        away(
                            turn_of(shapes[m[0]], at(m, shapes[m[0]]))[0]
                            - turn_of(shapes[m[0]], shapes[m[0]])[2]
                            + parts[m[0]][0]
                            - along[m[1]],
                            360 if one_way else 180,
                        )
                        for m in found
                        if m[0] in parts and m[1] >= 0
                    ],
                    default=9e9,
                )
                free = max(
                    [
                        away(turn_of(shapes[2], at(m, shapes[2]))[0], 90)
                        for m in found
                        if m[0] == 2 and m[1] >= 0
                    ],
                    default=9e9,
                )
                outside = max(
                    Polygon(at(m, shapes[m[0]])).difference(Polygon(sheets[m[1]]).buffer(1e-3)).area
                    for m in found
                    if m[1] >= 0
                )
                check(
                    f"{name}, groups as given, sheets {along}, {'one way' if one_way else 'either way'}, {'two batches' if set2 else 'one batch'}, solve {again + 1}",
                    left == 0 and worst < 1e-6 and (free < 1e-6 or solver == 1) and outside < 1e-3,
                    (left, worst, free, outside, job.error()),
                )


def limits(lib):
    def job_with(rotations, degrees, one_way=0, sheets=(0,), general=4, plain=0):
        job = solve.Job(lib)

        for i, _ in enumerate(sheets):
            job.drawn_sheet(R(600, 400, 700 * i), copies=1)

        job.drawn_part(FLAG, copies=4, rotations=rotations)
        job.drawn_part(WEDGE, copies=2, rotations=plain)
        grain(lib, job, {0: (degrees, one_way)}, dict(enumerate(sheets)))

        return job, job.solve(K.options(lib, 0, rotations=general))

    job, code = job_with(4, 45)
    check(
        "no angle left is refused",
        code == solve.ERR_INPUT and "no angle" in job.error(),
        (code, job.error()),
    )
    job, code = job_with(1, 180)
    turns = {round(turn_of(FLAG, o)[0]) for p, _, _, o in job.drawn_result()[0] if p == 0}
    check(
        "its own limit of 1 and a grain of 180: not turned",
        code == 0 and turns == {0},
        (code, turns, job.error()),
    )
    job, code = job_with(1, 180, one_way=1)
    check(
        "the same one way is refused",
        code == solve.ERR_INPUT and "no angle" in job.error(),
        (code, job.error()),
    )
    job, code = job_with(2, 180, one_way=1)
    turns = {abs(round(turn_of(FLAG, o)[0])) for p, _, _, o in job.drawn_result()[0] if p == 0}
    check(
        "its own limit of 2, one way, a grain of 180: half a turn",
        code == 0 and turns == {180},
        (code, turns, job.error()),
    )
    job, code = job_with(0, 0, sheets=(0, 45))
    check(
        "sheets at 45 degrees are refused",
        code == solve.ERR_INPUT and "0 or 90" in job.error(),
        (code, job.error()),
    )
    job, code = job_with(0, 0, sheets=(0, 90), plain=1)
    check(
        "a part that may not turn, on sheets that differ, is refused",
        code == solve.ERR_INPUT and "Part 1" in job.error(),
        (code, job.error()),
    )
    job, code = job_with(0, 0, sheets=(0, 90), general=1)
    check(
        "the same with the general limit",
        code == solve.ERR_INPUT and "Part 1" in job.error(),
        (code, job.error()),
    )
    job, code = job_with(0, 0, general=1)
    check(
        "the general limit does not count for a part with a grain", code == 0, (code, job.error())
    )

    for wrong in (
        lambda: lib.on_nest_part_grain(job.job, 2, C.c_double(0), 0),
        lambda: lib.on_nest_part_grain(job.job, 0, C.c_double(math.inf), 0),
        lambda: lib.on_nest_sheet_grain(job.job, 1, C.c_double(0)),
        lambda: lib.on_nest_sheet_grain(job.job, 0, C.c_double(math.nan)),
    ):
        check("a wrong number or angle is refused", wrong() == solve.ERR_INPUT)

    # taken away again: as if it had never been there
    results = []

    for given in (False, True):
        job = K.a_job(lib, "mixed")

        if given:
            grain(lib, job, {0: (30, 1)}, {0: 90})
            grain(lib, job, {0: (math.nan, 0)})

        job.solve(K.options(lib, 0))
        results.append(job.drawn_result())

    check("a grain that is taken away leaves nothing behind", results[0] == results[1])


def lists(lib):
    """Constructive with a list of angles, and with fewer sheets than there are: only for what has no grain, on sheets turned by a quarter."""

    for angles, right in (((0, 90, 180, 270), True), ((0, 180), False)):
        job = solve.Job(lib)
        job.drawn_sheet(R(430, 300), copies=1)
        job.drawn_sheet(R(300, 430, 600, 0), copies=1)
        job.drawn_part(FLAG, copies=10)
        job.drawn_part(R(80, 25), copies=10)
        parts = {0: (30, 0)}
        grain(lib, job, parts, {0: 0, 1: 90})
        given = (C.c_double * len(angles))(*angles)
        left = job.solve(K.options(lib, 2, spacing=2, angle_count=len(angles), angles=given))

        if not right:
            check(
                "a list of angles that a turned sheet does not keep is refused",
                left == solve.ERR_INPUT and "Part 1" in job.error(),
                (left, job.error()),
            )
            continue

        placed, _, _ = job.drawn_result()
        worst, free = (
            worst_grain(job, placed, parts, lambda s: 90 * s),
            max(
                away(turn_of(job.parts[1][0], o)[0], 90)
                for p, _, s, o in placed
                if p == 1 and s >= 0
            ),
        )
        check(
            "a list of angles, sheets that differ: along the grain",
            left >= 0 and worst < 1e-6 and free < 1e-6,
            (left, worst, free, job.error()),
        )
        check("a list of angles, sheets that differ: apart and inside", *valid(lib, job, 2, 2))

    for solver, name in enumerate(NAMES):
        job = solve.Job(lib)
        job.drawn_sheet(R(300, 420), copies=3)
        job.drawn_part(FLAG, copies=20)
        grain(lib, job, {0: (30, 0)}, {s: 90 for s in range(3)})
        left = job.solve(K.options(lib, solver, spacing=2, max_sheets=1))
        placed, _, _ = job.drawn_result()
        check(
            f"{name}, one sheet at most: along the grain",
            left > 0
            and {s for _, _, s, _ in placed} == {-1, 0}
            and worst_grain(job, placed, {0: (30, 0)}, lambda s: 90) < 1e-6,
            (left, {s for _, _, s, _ in placed}),
        )


def preview(lib):
    """In Collision parts also lie beside the sheets while it works, with a grain or without."""
    lib.on_nest_live.argtypes = [C.c_void_p, C.c_int, C.c_void_p, C.c_void_p]

    for solver, name in enumerate(NAMES):
        job = solve.Job(lib)
        job.drawn_sheet(R(620, 430), copies=1)
        job.drawn_sheet(R(430, 620, 800, 0), copies=1)
        job.drawn_part(FLAG, copies=30)
        parts = {0: (30, 1)}
        grain(lib, job, parts, {0: 0, 1: 90})
        n, seen, worst, outside = job.copies, 0, 0.0, 0.0
        run = threading.Thread(
            target=lambda: job.solve(K.options(lib, solver, generations=60, exact_fit=1))
        )
        run.start()
        sheets = [Polygon(R(620, 430)), Polygon(R(430, 620, 800, 0))]
        group, at = (C.c_int * n)(), (solve.Placement * n)()

        while run.is_alive():
            count = lib.on_nest_live(job.job, n, group, at)

            for m in at[: max(0, count)]:
                outline = [
                    (m.m00 * x + m.m01 * y + m.tx, m.m10 * x + m.m11 * y + m.ty) for x, y in FLAG
                ]
                on = 0 if Polygon(outline).centroid.x < 700 else 1
                worst = max(worst, away(turn_of(FLAG, outline)[0] + 30 - 90 * on, 360))
                outside = max(outside, Polygon(outline).difference(sheets[on].buffer(0.05)).area)

            seen += count > 0
            time.sleep(0.01)

        run.join()
        check(
            f"{name}: the live preview follows the grain",
            seen > 0 and worst < 1e-3 and (outside < 1e-3 or solver == 1),
            (seen, worst, outside),
        )


def as_before(lib, old):
    for solver, name in enumerate(NAMES):
        for kind, seed in itertools.product(("rectangles", "mixed"), (1, 2, 3)):
            results = []

            for library in (lib, old):
                job = K.a_job(library, kind)
                left = job.solve(
                    K.options(
                        library, solver, seed=seed, spacing=seed, exact_fit=1, kerf=0.5 * seed
                    )
                )
                n = job.copies
                group, copy, sheet, at = (
                    K.ints([0] * n),
                    K.ints([0] * n),
                    K.ints([0] * n),
                    (solve.Placement * n)(),
                )
                library.on_nest_result_drawn(job.job, n, group, copy, sheet, at)
                results.append((left, bytes(sheet), bytes(at), job.drawn_result()[2]))

            check(
                f"{name}, {kind}, seed {seed}: without a grain as before",
                results[0] == results[1] and results[0][0] >= 0,
            )


def load(folder, files):
    lib = K.load(folder, files)

    if hasattr(lib, "on_nest_part_grain"):
        lib.on_nest_part_grain.argtypes = [C.c_void_p, C.c_int, C.c_double, C.c_int]
        lib.on_nest_sheet_grain.argtypes = [C.c_void_p, C.c_int, C.c_double]

    return lib


def main():
    files = sys.argv[1:4]
    before = sys.argv[sys.argv.index("--before") + 1] if "--before" in sys.argv else None

    with tempfile.TemporaryDirectory() as new, tempfile.TemporaryDirectory() as old:
        lib = load(new, files)
        limits(lib)
        angles(lib)
        sheets_that_differ(lib)
        given_groups(lib)
        few_parts(lib)
        lists(lib)
        preview(lib)

        if before:
            as_before(lib, load(old, [before, *files[1:]]))

    print("passed" if not K.failed else f"{K.failed} failed")

    return K.failed != 0


if __name__ == "__main__":
    sys.exit(main())
