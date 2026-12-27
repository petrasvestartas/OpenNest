"""Random jobs with kerf, grain, spacing, holes and slanted edges, checked from the outlines where they lie with Shapely.

    python src/cpp/core/tests/random_jobs_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE [--quick]     # tool_path_run beside NFP_NEST
        --seed N               only this job
        --only-before OLD      nothing but plain jobs: without kerf and grain the same layouts, bit for bit, as the library OLD

Every third job has slanted edges. Its parts are nested with the outline of tool_room, and the tool is followed height by height.
"""

import itertools
import math
import random
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import check_test as checks
import grain_test as G
import kerf_test as K
import numpy as np
import tool_path_test as real
from cut_sim import Part
from cut_sim import sweep
from shapely.geometry import LinearRing
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.ops import unary_union

QUICK = "--quick" in sys.argv
JOBS, PLAIN = (24, 9) if QUICK else (300, 72)
HEIGHTS = (0.0, 0.35, 0.7, 1.0)


def outline(rng):
    """A simple polygon of 60 to 200: a rectangle, an L, a wedge or a star, turned by any angle."""
    w, h = rng.uniform(60, 200), rng.uniform(60, 140)
    ring = {
        "rectangle": [(0, 0), (w, 0), (w, h), (0, h)],
        "L": [(0, 0), (w, 0), (w, 0.4 * h), (0.45 * w, 0.4 * h), (0.45 * w, h), (0, h)],
        "wedge": [(0, 0), (w, 0), (0.7 * w, h), (0.1 * w, 0.8 * h)],
        "star": [
            (0.5 * r * math.cos(k * math.pi / 5), 0.5 * r * math.sin(k * math.pi / 5))
            for k in range(10)
            for r in [rng.uniform(70, 160)]
        ],
    }[rng.choice(("rectangle", "L", "wedge", "star"))]

    return G.turned(ring, rng.choice((0, 0, rng.uniform(0, 360))))


def hole(rng, ring):
    """A round or square hole in the widest place of the ring, or None."""
    shape = Polygon(ring)
    at = shape.buffer(-20).representative_point() if not shape.buffer(-20).is_empty else None

    if at is None:
        return None

    r = rng.uniform(5, shape.exterior.distance(at) - 6)
    n = rng.choice((4, 24))

    return [
        (at.x + r * math.cos(2 * math.pi * k / n), at.y + r * math.sin(2 * math.pi * k / n))
        for k in range(n)
    ]


def slanted(rng, ring, thickness):
    """The upper face: every edge moved by its own lean of up to 35 degrees. None when an edge would turn round."""
    n, lines = len(ring), []

    for i in range(n):
        (ax, ay), (bx, by) = ring[i], ring[(i + 1) % n]
        size, by_far = (
            math.dist((ax, ay), (bx, by)),
            thickness * math.tan(math.radians(rng.choice((0, rng.uniform(-35, 35))))),
        )
        ux, uy = (bx - ax) / size, (by - ay) / size
        lines.append((ax + uy * by_far, ay - ux * by_far, ux, uy))

    out = []

    for (ax, ay, ux, uy), (bx, by, vx, vy) in zip([lines[-1], *lines[:-1]], lines):
        t = ((bx - ax) * vy - (by - ay) * vx) / (ux * vy - uy * vx)
        out.append((ax + t * ux, ay + t * uy))

    edges = [
        (
            (ring[(i + 1) % n][0] - ring[i][0]) * (out[(i + 1) % n][0] - out[i][0])
            + (ring[(i + 1) % n][1] - ring[i][1]) * (out[(i + 1) % n][1] - out[i][1])
        )
        for i in range(n)
    ]

    return out if min(edges) > 0 and Polygon(out).is_valid else None


class Drawn:
    """A part of a job. nested: the rings the solver gets; low, high: both faces of a slanted one."""

    def __init__(self, rng, tool, thickness):
        self.low = self.high = self.way = None

        while True:
            ring = outline(rng)
            high = slanted(rng, ring, thickness) if thickness else None

            if not thickness or high:
                break

        cut = hole(rng, ring) if not thickness and rng.random() < 0.5 else None
        self.nested = [ring, *([cut] if cut else [])]

        if thickness:
            self.low, self.high, self.way = (
                [ring],
                [high],
                real.way([ring], [high], thickness=thickness, d=tool),
            )
            self.nested = [[tuple(p) for p in self.way.room[0][1]]]

        self.copies = rng.randint(1, 5)
        self.rotations = rng.choice((0, 0, 1, 2, 4))
        self.grain = (
            None
            if rng.random() < 0.5
            else (rng.choice((0, 90, rng.uniform(0, 360))), rng.randint(0, 1))
        )

        if self.grain:
            self.rotations = 0


def make(lib, seed):
    rng = random.Random(seed)
    solver, kerf = seed % 3, rng.choice((0.2, 2.0, rng.uniform(0.1, 8)))
    thickness = rng.uniform(10, 30) if seed // 3 % 3 == 0 else 0.0

    if thickness:
        kerf = rng.choice((6.0, 8.0, 12.0))

    spacing, margin = (
        rng.choice((0, 0, rng.uniform(0, 12))),
        rng.choice((-1, 0, rng.uniform(0, 12))),
    )

    if thickness:  # the outline of tool_room asks for one diameter
        spacing, margin = max(spacing, kerf), max(margin, kerf)

    job, sheet = K.solve.Job(lib), [K.solve.rectangle(700, 500)]

    if rng.random() < 0.4:
        sheet.append(K.solve.rectangle(60, 40, 320, 230))

    first = rng.choice((0, 0, 90, 30))
    along = [
        first,
        first + rng.choice((0, 90, 180)),
    ]  # one sheet of its own, then as many as needed
    job.drawn_sheet(K.solve.rectangle(500, 600, 900, 0), copies=1)
    job.drawn_sheet(*sheet, copies=0)
    parts = [Drawn(rng, kerf, thickness) for _ in range(rng.randint(2, 4))]

    # refused otherwise: a part without a grain has to be free to turn as far as the sheets differ
    for p in parts:
        if p.rotations and (along[1] - along[0]) % (360 / p.rotations):
            p.rotations = 4

    for p in parts:
        job.drawn_part(*map(K.closed, p.nested), copies=p.copies, rotations=p.rotations)

    grain = {i: p.grain for i, p in enumerate(parts) if p.grain}
    G.grain(lib, job, grain, dict(enumerate(along)) if grain else {})
    changed = {
        "order": rng.choice((0, 0, 1, 2)) if solver != 1 else 0,
        "mirror": int(solver == 2 and not thickness and rng.random() < 0.5),
        "exact_fit": rng.randint(0, 1),
        "fewer_sheets": int(rng.random() < 0.1),
    }
    left = job.solve(
        K.options(
            lib,
            solver,
            seed=seed,
            kerf=kerf,
            spacing=spacing,
            margin=margin,
            rotations=rng.choice((0, 4)),
            rounds=300,
            **changed,
        )
    )
    room = max(spacing, kerf), margin if margin >= 0 else max(spacing, kerf / 2)

    return job, parts, left, kerf, thickness, (room[0], max(room[1], kerf / 2)), along


def placements(lib, job):
    n = job.copies
    part, copy, sheet, at = (
        K.ints([0] * n),
        K.ints([0] * n),
        K.ints([0] * n),
        (K.solve.Placement * n)(),
    )
    assert lib.on_nest_result_drawn(job.job, n, part, copy, sheet, at) == n

    return [(part[i], sheet[i], at[i]) for i in range(n) if sheet[i] >= 0]


def wrong_angle(p, m, along):
    """How far a part is from the nearest angle it may have, in degrees."""

    if p.grain:
        x, y = math.cos(math.radians(p.grain[0])), math.sin(math.radians(p.grain[0]))
        lies = math.degrees(math.atan2(m.m10 * x + m.m11 * y, m.m00 * x + m.m01 * y))

        return G.away(lies - along, 360 if p.grain[1] else 180)

    return (
        G.away(math.degrees(math.atan2(-m.m01, m.m11)), 360 / p.rotations) if p.rotations else 0.0
    )  # of the y axis: a mirrored part keeps it


def grain_of(along, sheet):
    return along[min(sheet, 1)]


def damage(parts, placed, kerf, thickness):
    """The deepest cut of a leaning tool into a neighbour, height by height, without the check of the core."""
    worst = 0.0
    bodies = [
        (
            s,
            Part(
                k,
                [np.array(checks.put(parts[p].low, m)[0])],
                [np.array(checks.put(parts[p].high, m)[0])],
            ),
            p,
            m,
        )
        for k, (p, s, m) in enumerate(placed)
    ]

    for s, body, p, m in bodies:
        turn = np.array([[m.m00, m.m01, 0], [m.m10, m.m11, 0], [0, 0, 1]])
        poses = [move.poses() for move in parts[p].way.as_moves()]

        for f in HEIGHTS:
            tool = unary_union(
                [
                    piece
                    for P, A in poses
                    for piece in sweep(
                        P @ turn.T + (m.tx, m.ty, 0), A @ turn.T, f * thickness, kerf / 2
                    )
                ]
            )

            for t, other, _, _ in bodies:
                if t != s or other is body:
                    continue

                hit = tool.intersection(other.section(f))

                if hit.area > 1e-6:
                    worst = max(
                        worst,
                        max(
                            other.section(f).exterior.distance(Point(q))
                            for g in getattr(hit, "geoms", [hit])
                            if g.geom_type == "Polygon"
                            for q in g.exterior.coords
                        ),
                    )

    return worst


def said(parts, placed, sheets, kerf, thickness, along):
    """What the check before cutting says about neighbours, sheets and grain."""
    c = checks.Check(kerf)

    for s, (rings, _) in enumerate(sheets):
        c.sheet(*rings, grain=grain_of(along, s))

    for p in parts:
        grain = {"grain": p.grain[0], "one_way": bool(p.grain[1])} if p.grain else {}
        c.part(
            *(p.low or p.nested),
            copies=0,
            **({"above": p.high, "thickness": thickness} if p.low else {}),
            **grain,
        )

    for p, s, m in placed:
        c.place(p, s, checks.Placement(*(getattr(m, n) for n, _ in m._fields_)))

    return [
        f.text for f in c.run() if f.kind in (checks.NEAR, checks.SLANT, checks.SHEET, checks.GRAIN)
    ]


def one(lib, seed):
    """[fault] of one job, and what it had: copies placed, slanted, a grain."""
    job, parts, left, kerf, thickness, (spacing, margin), along = make(lib, seed)

    if left < 0:
        return [f"refused: {job.error()}"], (0, False, False)

    placed, sheets, faults = placements(lib, job), job.drawn_result()[1], []
    shapes = [
        (s, Polygon(r[0], r[1:])) for p, s, m in placed for r in [checks.put(parts[p].nested, m)]
    ]
    gap = min(
        (a.distance(b) for (s, a), (t, b) in itertools.combinations(shapes, 2) if s == t),
        default=9e9,
    )

    if gap < spacing - 2e-3:
        faults.append(f"gap {gap} instead of {spacing}")

    for s, shape in shapes:
        rings = sheets[s][0]
        free = min(LinearRing(r).distance(shape) for r in rings)

        if free < margin - 2e-3 or not Polygon(rings[0], rings[1:]).contains(shape):
            faults.append(f"margin {free} instead of {margin}")

    angle = max((wrong_angle(parts[p], m, grain_of(along, s)) for p, s, m in placed), default=0.0)

    if angle > 1e-6:
        faults.append(f"{angle} degrees beside the angles allowed")

    if not thickness:
        away = {
            s: K.removed([K.closed(p) for _, _, t, _, p in K.cuts_of(lib, job) if t == s], kerf)
            for s, _ in shapes
        }
        lost = max(
            (p.buffer(-0.006 * kerf - 1e-3).intersection(away[s]).area for s, p in shapes),
            default=0.0,
        )

        if lost > 0:
            faults.append(f"the cut takes {lost} of a part")
    else:
        deep = damage(parts, placed, kerf, thickness)

        if deep > 0.01 * kerf:
            faults.append(f"the leaning tool cuts {deep} into a neighbour")

    faults += said(parts, placed, sheets, kerf, thickness, along)

    return faults, (len(placed), thickness > 0, any(p.grain for p in parts))


def jobs(lib, seeds):
    placed = slants = grains = 0

    with ThreadPoolExecutor(2) as pool:
        for seed, (faults, (count, slant, grain)) in zip(
            seeds, pool.map(lambda s: one(lib, s), seeds)
        ):
            placed, slants, grains = placed + count, slants + slant, grains + grain

            if faults or len(seeds) == 1:
                K.check(f"job {seed}", not faults, "; ".join(faults))

    print(
        f"      {len(seeds)} jobs, {slants} with slanted edges, {grains} with grain, {placed} copies placed"
    )
    K.check(
        "random jobs: spacing, kerf, margin and angles are kept, no cut through a neighbour",
        not K.failed and placed > 2 * len(seeds),
    )


def as_before(lib, old):
    """Plain jobs: a kerf of 0 and no grain give the layout of a library that knows neither."""

    for seed in range(PLAIN):
        results = []

        for library, options in ((lib, K.options), (old, K.solve.options)):
            rng, job = random.Random(seed), K.solve.Job(library)
            job.drawn_sheet(
                K.solve.rectangle(rng.uniform(400, 900), rng.uniform(300, 600)),
                copies=rng.randint(0, 2),
            )

            for _ in range(rng.randint(1, 5)):
                ring = outline(rng)
                cut = hole(rng, ring) if rng.random() < 0.4 else None
                job.drawn_part(
                    K.closed(ring),
                    *([K.closed(cut)] if cut else []),
                    copies=rng.randint(1, 8),
                    rotations=rng.choice((0, 0, 1, 2, 4)),
                )

            work = {
                "seed": seed,
                "spacing": rng.choice((0, 2, 7.5)),
                "margin": rng.choice((-1, 0, 5)),
                "rotations": rng.choice((0, 2, 4)),
                "exact_fit": rng.randint(0, 1),
                "fewer_sheets": int(seed % 4 == 0),
                "rounds": 300,
            }
            left = job.solve(options(library, seed % 3, **work))
            results.append(
                (
                    left,
                    [(p, s, bytes(m)) for p, s, m in placements(library, job)],
                    job.drawn_result()[1:],
                )
            )

        same = results[0] == results[1]
        K.check(
            f"{K.SOLVERS[seed % 3]}, plain job {seed}: as before",
            same and results[0][0] >= 0,
            (results[0][0], results[1][0]),
        )


def after(name):
    """The value behind an option of the command line, or None."""
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else None


def main():
    files = sys.argv[1:4]
    real.RUN = str(
        Path(files[0]).parent / ("tool_path_run" + (".exe" if sys.platform == "win32" else ""))
    )
    checks.load(files[0])

    with tempfile.TemporaryDirectory() as new, tempfile.TemporaryDirectory() as old:
        lib = G.load(new, files)

        if after("--only-before"):
            as_before(lib, G.load(old, [after("--only-before"), *files[1:]]))
        else:
            jobs(lib, [int(after("--seed"))] if after("--seed") else range(JOBS))

    print("passed" if not K.failed else f"{K.failed} failed")

    return K.failed != 0


if __name__ == "__main__":
    sys.exit(main())
