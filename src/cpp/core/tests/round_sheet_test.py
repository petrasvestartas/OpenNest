"""Sheets that are no upright rectangle, with holes, a margin and a spacing, for the three solvers as the interfaces call them.

    python round_sheet_test.py <nfp_nest library> <nest_constructive library> <nest_physics library> [--quick] [--part 1/4]

The engines of Collision and Constructive pack into the box of a sheet; what the outline leaves of the box reaches them as
keep-outs (on_frame_keepouts). The layouts are checked against the outlines as given, with shapely: no part outside the sheet
less its margin, none nearer to a hole than the margin, none nearer to another part than the spacing.
"""

import ctypes as C
import math
import os
import random
import sys
import threading
import time

from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.ops import unary_union
from shares import mine

core, constructive, physics = (C.CDLL(p) for p in sys.argv[1:4])
D, I, P = C.c_double, C.c_int, C.c_void_p  # noqa: E741
core.on_nest_create.restype = P
core.on_nest_error.restype = C.c_char_p
constructive.nc_last_error.restype = C.c_char_p
QUICK = "--quick" in sys.argv
SOLVERS = ("OpenNest2", "Collision", "Constructive")
TOLERANCE = 2e-3  # mm, on sheets of about a metre


def fields(kind, names):
    return [(n, kind) for n in names.split()]


class Placement(C.Structure):
    _fields_ = fields(D, "m00 m01 m10 m11 tx ty tz")


class NfpSettings(C.Structure):
    _fields_ = fields(
        I,
        "struct_size rotations placement seed mutation population generations attempts all_rotations exact_nfp "
        "use_holes simplify input_order tidy",
    ) + fields(D, "spacing curve_tolerance rotation_limit")


class Flat(C.Structure):
    _fields_ = fields(I, "part_count sheet_count") + fields(
        P,
        "part_sizes part_xy part_rotations sheet_sizes sheet_xy "
        "sheet_hole_counts sheet_hole_sizes sheet_hole_xy part_hole_counts part_hole_sizes part_hole_xy",
    )


class NpParams(C.Structure):
    _fields_ = (
        fields(I, "num_rotations")
        + fields(D, "spacing simplify_tolerance")
        + fields(I, "seed")
        + fields(D, "time_budget_secs")
        + fields(C.c_longlong, "iter_budget")
        + fields(
            I,
            "iter_mode max_sheets n_starts part_holes_mode pole_max final_compact fit_mode n_threads",
        )
    )


class NcSettings(C.Structure):
    _fields_ = fields(I, "struct_size rotations mirror use_holes extra_angles input_order")


class NcRun(C.Structure):
    _fields_ = (
        fields(I, "point_count ring_count group_count angle_count sheet_limit reserved")
        + fields(D, "width height")
        + fields(
            P,
            "xy ring_starts ring_sizes ring_groups ring_holes quantities mirrors angles angle_starts angle_counts",
        )
        + fields(I, "copy_count reserved2")
        + fields(D, "scan_step scale")
    )


class NcParams(C.Structure):
    _fields_ = fields(
        I,
        "struct_size max_sheets beam_width branch_parts position_limit restarts workers seed rotations flags",
    ) + fields(D, "time_limit scan_step scale")


class NcPlacement(C.Structure):
    _fields_ = fields(I, "part copy sheet mirrored") + fields(D, "tx ty angle")


class NcStats(C.Structure):
    _fields_ = (
        fields(I, "struct_size placed requested sheets iterations cancelled")
        + fields(C.c_int64, "nfp_hits nfp_misses")
        + fields(D, "elapsed")
    )


class Tidy(C.Structure):
    _fields_ = fields(I, "struct_size passes pairs reserved") + fields(
        D, "gap edge_gap tolerance work"
    )


def ints(v):
    return (I * max(1, len(v)))(*v)


def dbls(v):
    return (D * max(1, len(v)))(*v)


def circle(x, y, r, n=256, turn=0.0):
    return [
        (x + r * math.cos(2 * math.pi * k / n + turn), y + r * math.sin(2 * math.pi * k / n + turn))
        for k in range(n)
    ]


def rect(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def offset(ring, distance, shrink, part):
    """As the interfaces do it: parts get round corners, sheets sharp ones. An empty list: nothing is left."""

    if abs(distance) < 1e-12:
        return list(ring)

    most = 8 * len(ring) + 256
    out, xy = dbls([0.0] * (2 * most)), dbls([v for q in ring for v in q])
    n = (
        core.on_clearance_ring(len(ring), xy, D(distance), int(shrink), D(0.0), most, out)
        if part
        else core.on_sheet_ring(len(ring), xy, D(distance), int(not shrink), most, out)
    )
    assert n >= 0, n

    return [(out[2 * k], out[2 * k + 1]) for k in range(n)]


def need(job, code):
    assert code > -2000000000, core.on_nest_error(job).decode()
    return code


def rings(outline):
    closed = [list(r) + [r[0]] for r in outline]
    return (
        len(closed),
        ints([len(r) for r in closed]),
        dbls([c for r in closed for x, y in r for c in (x, y, 0.0)]),
    )


def nest(solver, sheets, parts, margin=0.0, spacing=0.0, work=None, tolerance=TOLERANCE):
    """sheets: [[outline, hole, ...]], parts: [([outline, hole, ...], copies)]. Returns [(part, sheet or -1, polygon)]."""
    job = P(core.on_nest_create())

    for sheet in sheets:
        shrunk = [offset(sheet[0], margin - spacing / 2, True, False)] + [
            offset(h, margin - spacing / 2, False, False) for h in sheet[1:]
        ]
        assert len(shrunk[0]) >= 3, "the margin leaves nothing of a sheet"
        need(job, core.on_nest_add_sheet(job, 0, *rings(shrunk)))

    for rank, (outline, copies) in enumerate(parts):
        grown = [offset(outline[0], spacing / 2, False, True)] + [
            r for r in (offset(h, spacing / 2, True, True) for h in outline[1:]) if r
        ]
        need(job, core.on_nest_add_group(job, 0, *rings(grown), copies, 0, rank))

    total, turns = sum(copies for _, copies in parts), 4

    if solver == "OpenNest2":
        s = NfpSettings(
            C.sizeof(NfpSettings), 4, 1, 1, 10, 10, work or 2, 1, 1, 1, 1, 0, 0, 3, 0.0, 1.0, 0.0
        )
        need(job, core.on_nest_solve_nfp(job, C.byref(s)))
    elif solver == "Collision":
        f = Flat()
        need(job, core.on_nest_flatten(job, 0, C.byref(f)))
        s = NpParams(
            num_rotations=8,
            seed=1,
            iter_mode=1,
            iter_budget=work or 60,
            n_starts=1,
            part_holes_mode=1,
            pole_max=16,
            final_compact=1,
            fit_mode=0,
            max_sheets=f.sheet_count,
            n_threads=1,
        )
        n = f.part_count
        tx, ty, angle, sheet, used = (
            dbls([0.0] * n),
            dbls([0.0] * n),
            dbls([0.0] * n),
            ints([-1] * n),
            I(),
        )
        code = physics.np_nest(
            n,
            P(f.part_sizes),
            P(f.part_xy),
            P(f.part_rotations),
            f.sheet_count,
            P(f.sheet_sizes),
            P(f.sheet_xy),
            P(f.sheet_hole_counts),
            P(f.sheet_hole_sizes),
            P(f.sheet_hole_xy),
            P(f.part_hole_counts),
            P(f.part_hole_sizes),
            P(f.part_hole_xy),
            C.byref(s),
            tx,
            ty,
            angle,
            sheet,
            C.byref(used),
        )
        assert code == 0, f"np_nest: {code}"
        need(job, core.on_nest_set_result(job, 0, tx, ty, angle, sheet, used))
        turns = 0
    else:
        own, run = NcSettings(C.sizeof(NcSettings), 4, 0, 1, 1, 0), NcRun()

        while need(job, core.on_nest_constructive_run(job, 0, C.byref(own), C.byref(run))) > 0:
            flags = 32768 | 8192 | 16384 | (512 if run.reserved > 1 else 0)
            s = NcParams(
                C.sizeof(NcParams),
                run.sheet_limit,
                8,
                4,
                32,
                work or 1,
                1,
                1,
                4,
                flags,
                0.0,
                run.scan_step,
                run.scale,
            )
            n = run.copy_count
            out, stats = (NcPlacement * n)(), NcStats(struct_size=C.sizeof(NcStats))
            code = constructive.nc_solve(
                P(run.xy),
                run.point_count,
                P(run.ring_starts),
                P(run.ring_sizes),
                P(run.ring_groups),
                P(run.ring_holes),
                run.ring_count,
                P(run.quantities),
                P(run.mirrors),
                run.group_count,
                P(run.angles),
                P(run.angle_starts),
                P(run.angle_counts),
                run.angle_count,
                D(run.width),
                D(run.height),
                C.byref(s),
                out,
                n,
                C.byref(stats),
            )
            assert code >= 0, constructive.nc_last_error().decode()
            need(
                job,
                core.on_nest_set_run(
                    job,
                    0,
                    dbls([o.tx for o in out]),
                    dbls([o.ty for o in out]),
                    dbls([o.angle for o in out]),
                    ints([o.sheet for o in out]),
                    ints([o.mirrored for o in out]),
                ),
            )

    if solver != "OpenNest2":
        need(job, core.on_nest_assemble(job))
        need(
            job,
            core.on_nest_tidy(
                job, C.byref(Tidy(C.sizeof(Tidy), 0, 1, 0, 0.0, 0.0, 0.0, 0.0)), turns, None
            ),
        )

    group, sheet, at, pairs = (
        ints([0] * total),
        ints([0] * total),
        (Placement * total)(),
        ints([0] * (2 * len(sheets) + 2)),
    )
    assert need(job, core.on_nest_result(job, total, group, sheet, at)) == total
    need(job, core.on_nest_result_sheets(job, len(sheets) + 1, pairs))
    placed = []

    for g, s, m in zip(group, sheet, at):

        def move(r):
            return [(m.m00 * x + m.m01 * y + m.tx, m.m10 * x + m.m11 * y + m.ty) for x, y in r]

        placed.append(
            (
                g,
                pairs[2 * s + 1] if s >= 0 else -1,
                Polygon(move(parts[g][0][0]), [move(h) for h in parts[g][0][1:]]),
            )
        )

    core.on_nest_destroy(job)
    check(placed, sheets, margin, spacing, tolerance)

    return placed


class EngineParams(C.Structure):
    _fields_ = (
        fields(I, "placementType rotations mutationRate populationSize seed")
        + fields(D, "curveTolerance clipperScale spacing sheetSpacing rotationLimit")
        + fields(
            I,
            "useHoles exploreConcave clipByHull clipByRects simplify mode generations numSeeds useParallel",
        )
        + fields(D, "timeBudgetSecs")
        + fields(
            I,
            "maxSheets edgeSamples compactionPasses tryAllRotations exactNfp stagnationGens exactVoids smartRotations",
        )
        + fields(D, "rotationTiltDeg")
    )


def nest_by_engine(sheets, parts, margin, spacing, tolerance):
    """The NFP engine alone, which gets the outlines as drawn and makes room for spacing and margin itself."""
    low = [
        (min(p[0] for p in s[0]), min(p[1] for p in s[0])) for s in sheets
    ]  # it wants them at the origin
    sheets = [[[(x - u, y - v) for x, y in ring] for ring in s] for s, (u, v) in zip(sheets, low)]
    outer, holes = (
        [ring for (ring,), copies in parts for _ in range(copies)],
        [h for s in sheets for h in s[1:]],
    )
    n, flat, size = (
        len(outer),
        lambda rings: dbls([v for r in rings for q in r for v in q]),
        lambda rings: ints([len(r) for r in rings]),
    )
    p = EngineParams(
        placementType=1,
        rotations=4,
        mutationRate=10,
        populationSize=10,
        seed=1,
        clipperScale=1e5,
        spacing=spacing,
        sheetSpacing=margin,
        rotationLimit=360,
        clipByRects=1,
        mode=1,
        generations=2,
        useParallel=1,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=1,
        stagnationGens=30,
    )
    tx, ty, angle, sheet, index, used, fitness = (
        dbls([0.0] * n),
        dbls([0.0] * n),
        dbls([0.0] * n),
        ints([0] * n),
        ints([0] * n),
        I(),
        D(),
    )
    code = core.nfp_nest(
        n,
        size(outer),
        flat(outer),
        ints([1] * n),
        ints([0] * n),
        ints([0] * n),
        ints([]),
        dbls([]),
        len(sheets),
        size([s[0] for s in sheets]),
        flat([s[0] for s in sheets]),
        ints([len(s) - 1 for s in sheets]),
        size(holes),
        flat(holes),
        C.byref(p),
        tx,
        ty,
        angle,
        sheet,
        index,
        C.byref(used),
        C.byref(fitness),
    )
    assert code >= 0, code
    placed = []

    for k in range(n):
        c, s = math.cos(math.radians(angle[k])), math.sin(math.radians(angle[k]))
        placed.append(
            (
                index[k],
                sheet[k],
                Polygon(
                    [(c * x - s * y + tx[k], s * x + c * y + ty[k]) for x, y in outer[index[k]]]
                ),
            )
        )

    check(placed, sheets, margin, spacing, tolerance)

    return placed


def check(placed, sheets, margin, spacing, tolerance):
    """Against the outlines as given. A sheet less its margin is taken with round corners, which asks for less than the
    sharp corners the solvers get, never for more."""
    room = [
        Polygon(s[0])
        .buffer(-margin, 64)
        .difference(unary_union([Polygon(h).buffer(margin, 64) for h in s[1:]]))
        for s in sheets
    ]

    for i, (_, s, shape) in enumerate(placed):
        if s < 0:
            continue

        assert shape.is_valid
        assert shape.difference(room[s].buffer(tolerance)).area < 1e-9, (
            f"a part is nearer than {margin} to the edge of its sheet or to a hole"
        )

        for _, other_sheet, other in placed[:i]:
            if other_sheet != s:
                continue

            assert shape.intersection(other).area < 1e-2, "two parts overlap"

            if spacing > 0:
                assert shape.distance(other) > spacing - tolerance, (
                    f"two parts are {shape.distance(other)} apart, not {spacing}"
                )


def on_sheets(placed):
    return sum(1 for p in placed if p[1] >= 0)


def keepouts(outline):
    n = len(outline)
    counts, xy = ints([0] * (8 * n + 100)), dbls([0.0] * (8 * (8 * n + 100)))
    m = core.on_frame_keepouts(n, dbls([v for p in outline for v in p]), 8 * n + 100, counts, xy)
    assert m >= 0, m

    return [
        [(xy[8 * i + 2 * k], xy[8 * i + 2 * k + 1]) for k in range(counts[i])] for i in range(m)
    ]


TILTED = [
    (x * math.cos(0.3) - y * math.sin(0.3), x * math.sin(0.3) + y * math.cos(0.3))
    for x, y in rect(800, 500)
]
ELL = [(0, 0), (800, 0), (800, 300), (300, 300), (300, 800), (0, 800)]
SHAPES = {
    "hexagon": circle(0, 0, 400, 6),
    "tilted": TILTED,
    "ell": ELL,
    "ellipse": [(x, 0.5 * y) for x, y in circle(0, 0, 480, 200)],
}
BLOCKS = [([rect(60, 40)], 6)]


def test_keepouts():
    """The pieces cover what the outline leaves of its box, and none is a strip across the box that the solvers cannot take:
    an offset leaves the two sides of a circle a few grid units apart in height."""
    outlines = dict(SHAPES)

    for turn in (0.0, 1e-9, 1e-8, 1e-7, 1e-6, 1e-5, 1e-4, 1e-3):
        outlines[f"circle turned by {turn}"] = circle(0, 0, 480, 256, turn)

    for margin in (120, 150.3):
        outlines[f"circle with margin {margin}"] = offset(circle(0, 0, 600), margin, True, False)

    outlines["small circle with margin"] = offset(circle(0, 0, 6, 64), 1.3, True, False)

    for name, outline in outlines.items():
        xs, ys = [p[0] for p in outline], [p[1] for p in outline]
        size = max(max(xs) - min(xs), max(ys) - min(ys))
        pieces = keepouts(outline)
        assert pieces, name

        for piece in pieces:
            height = max(p[1] for p in piece) - min(p[1] for p in piece)
            assert height > 0.99e-6 * size, f"{name}: a keep-out {height} high on a sheet of {size}"

        box = Polygon(
            [(min(xs), min(ys)), (max(xs), min(ys)), (max(xs), max(ys)), (min(xs), max(ys))]
        )
        covered = unary_union([Polygon(p) for p in pieces])
        assert sum(Polygon(p).area for p in pieces) - covered.area < 1e-6 * size * size, (
            f"{name}: keep-outs overlap"
        )
        assert (
            covered.symmetric_difference(box.difference(Polygon(outline))).area < 1e-5 * size * size
        ), name
        # The safe side: where a piece borders the sheet, it never lies outside the outline as
        # given. Then no part comes nearer to that outline than the pieces of the exact outline
        # would let it. (The outlines here are convex, or have no heights to merge.)
        inside = Polygon(outline).buffer(1e-9 * size)
        left, right = min(p[0] for q in pieces for p in q), max(p[0] for q in pieces for p in q)

        for piece in pieces:
            for x, y in piece:
                assert x in (left, right) or inside.contains(Point(x, y)), (
                    f"{name}: a keep-out ends {inside.exterior.distance(Point(x, y))} outside the sheet"
                )


def test_turned_circles():
    """Turned by 1e-7 Constructive stopped with "degenerate integer polygon outer ring", by 1e-6 Collision took minutes."""

    for turn in (0.0, 1e-7, 1e-6, 1e-5):
        for solver in SOLVERS:
            placed = nest(solver, [[circle(0, 0, 480, 256, turn)]], BLOCKS)
            assert on_sheets(placed) == 6, (solver, turn, on_sheets(placed))


def test_round_sheet_with_holes():
    """A round sheet with two round holes, rings, bars and discs; with a margin, with a spacing, with both."""
    parts = [
        ([circle(0, 0, 70, 64), circle(0, 0, 45, 64)], 3),
        ([rect(110, 45)], 5),
        ([circle(0, 0, 30, 64)], 4),
    ]

    for margin, spacing in ((120, 4), (120, 0), (0, 30)):
        for solver in SOLVERS:
            if QUICK and solver == "Constructive" and spacing != 4 or not mine():
                continue

            # turned a little, as a circle from Rhino is: its points do not lie mirrored
            sheet = [
                circle(0, 0, 600, 256, 3e-7),
                circle(-150, 60, 60, 256, 3e-7),
                circle(230, -120, 25, 256, 3e-7),
            ]
            placed = nest(solver, [sheet], parts, margin, spacing)
            assert on_sheets(placed) == 12, (solver, margin, spacing, on_sheets(placed))


def star(rng, x, y, r, n, low):
    """n points around x, y: with a small `low` a jagged outline with inward corners."""
    return [
        (x + d * math.cos(2 * math.pi * k / n), y + d * math.sin(2 * math.pi * k / n))
        for k in range(n)
        for d in [r * rng.uniform(low, 1)]
    ]


def small_margin_job(seed):
    """A straight or curved sheet with corners inward and outward, holes of all kinds, and parts of which some must touch them."""
    rng = random.Random(seed)
    waves, low = rng.choice([(2, 0.12), (3, 0.1), (5, 0.06)]), rng.uniform(0, 7)
    n = rng.choice([48, 64, 256])
    outline = rng.choice(
        [
            rect(700, 520, -350, -260),
            [(x - 400, y - 400) for x, y in ELL],
            star(rng, 0, 0, 430, rng.choice([7, 11]), 0.6),
            circle(0, 0, 380, n, 0.1),
            [
                (
                    x * (1 + waves[1] * math.sin(waves[0] * math.atan2(y, x) + low)),
                    y * (1 + waves[1] * math.sin(waves[0] * math.atan2(y, x) + low)),
                )
                for x, y in circle(0, 0, 370, n, 0.1)
            ],
        ]
    )
    x, y, r = rng.uniform(-180, -120), rng.uniform(-150, -100), rng.uniform(15, 60)
    neck = [
        (-r, -r),
        (-r / 3, -r),
        (-r / 3, -2),
        (r / 3, -2),
        (r / 3, -r),
        (r, -r),
        (r, r),
        (r / 3, r),
        (r / 3, 2),
        (-r / 3, 2),
        (-r / 3, r),
        (-r, r),
    ]
    hole = rng.choice(
        [
            rect(2 * r, r, x, y),
            circle(x, y, r, rng.choice([5, 12, 64, 256]), rng.random()),
            star(rng, x, y, r, 9, 0.4),
            [(x + u, y + v) for u, v in neck],
            rect(2 * r, 3, x, y),
        ]
    )
    inside = Polygon(outline).buffer(-1)
    holes = [hole] if inside.contains(Polygon(hole)) and rng.random() < 0.85 else []
    parts = []

    for _ in range(rng.randint(3, 5)):
        q = rng.uniform(25, 90)
        parts.append(
            (
                [
                    rng.choice(
                        [
                            rect(2 * q, q),
                            [(0, 0), (1.8 * q, 0), (0.6 * q, 1.5 * q)],
                            star(rng, 0, 0, q, 8, 0.5),
                            circle(0, 0, q, 32),
                            [
                                (0, 0),
                                (2 * q, 0),
                                (2 * q, q / 2),
                                (q / 2, q / 2),
                                (q / 2, 1.6 * q),
                                (0, 1.6 * q),
                            ],
                        ]
                    )
                ],
                rng.randint(2, 6),
            )
        )

    return [[outline] + holes], parts, rng.choice([4, 10, 30])


def test_small_margins():
    """A margin below half the spacing: the sheet grows and its holes shrink before the solvers get them. Parts ended up to 0.4 of
    the difference beyond the corners of a hole and the inward corners of an outline, with all solvers."""
    first, last = (
        int(v) for v in os.environ.get("SMALL_MARGIN_SEEDS", "0-4" if QUICK else "0-14").split("-")
    )
    os.environ["NC_LS_MOVES"] = (
        "20"  # the layout search of Constructive, which takes most of the time
    )

    for seed in range(first, last):
        if not mine():
            continue

        sheets, parts, spacing = small_margin_job(seed)

        for share in (0, 0.25, 0.5):
            for solver in (
                SOLVERS if seed < first + 4 or "SMALL_MARGIN_SEEDS" in os.environ else SOLVERS[:2]
            ):
                try:
                    assert (
                        on_sheets(
                            nest(solver, sheets, parts, share * spacing, spacing, tolerance=1e-3)
                        )
                        > 0
                    )

                    if solver == "OpenNest2":
                        assert (
                            on_sheets(nest_by_engine(sheets, parts, share * spacing, spacing, 1e-3))
                            > 0
                        ), "the engine alone"
                except AssertionError as e:
                    raise AssertionError(
                        f"seed {seed}, {solver}, margin {share} of the spacing {spacing}: {e}"
                    ) from None

    del os.environ["NC_LS_MOVES"]


def test_other_shapes():
    for name, outline in SHAPES.items():
        for solver in SOLVERS:
            placed = nest(solver, [[outline]], BLOCKS, margin=13.7)
            assert on_sheets(placed) == 6, (name, solver, on_sheets(placed))


def test_no_room():
    """A margin that leaves a sheet too small for any part: the solvers end and leave the parts out, or put them on the next sheet."""

    for solver in SOLVERS:
        placed = nest(solver, [[circle(0, 0, 100)]], BLOCKS, margin=99)
        assert on_sheets(placed) == 0, (solver, on_sheets(placed))
        placed = nest(solver, [[circle(0, 0, 100)], [circle(0, 0, 400)]], BLOCKS, margin=99)
        assert [p[1] for p in placed] == [1] * 6, (solver, [p[1] for p in placed])


def test_tiny_holes():
    """A sheet hole far below what a solver can tell apart is no reason to stop: Constructive ended with "degenerate integer
    polygon outer ring" when a hole had no area on its grid."""

    for sheet in ([circle(0, 0, 400)], [rect(800, 800)]):
        for radius in (1e-7, 1e-4, 1e-2):
            for solver in SOLVERS:
                placed = nest(solver, [sheet + [circle(10, 300, radius, 16)]], BLOCKS)
                assert on_sheets(placed) == 6, (solver, radius, on_sheets(placed))


if __name__ == "__main__":
    # A solver that does not end is a failure, not a test run that hangs.
    watchdog = threading.Timer(
        900, lambda: (print("FAIL: not ended after 900 s", flush=True), os._exit(1))
    )
    watchdog.daemon = True
    watchdog.start()

    for name, test in sorted((k, v) for k, v in globals().items() if k.startswith("test_")):
        if (
            test not in (test_round_sheet_with_holes, test_small_margins) and not mine()
        ):  # those two share their jobs
            continue

        start = time.monotonic()
        test()
        print(f"ok {name} {time.monotonic() - start:.1f} s", flush=True)
