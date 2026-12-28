"""Tests of offcuts: the rest of a sheet, and a job that starts on the rests of the job before, with all three solvers.

    python offcuts_test.py path/to/nfp_nest.so path/to/nest_constructive.so path/to/nest_physics.so [--quick]

The rest is compared with the four straight cuts made by Shapely. For the solvers: offcuts are filled before a full sheet
is opened, a job that fits on the offcuts opens none, and every part lies on its sheet without touching another. The order of
parts, loose and strict, also holds from the offcuts to the full sheets.
"""

import math
import random
import sys

from shapely import affinity
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import unary_union

sys.dont_write_bytecode = True
import constructive_job_test as nc  # noqa: E402
import tidy_test as t  # noqa: E402
from tidy_test import C  # noqa: E402
from tidy_test import P  # noqa: E402
from tidy_test import check  # noqa: E402
from tidy_test import dbls  # noqa: E402
from tidy_test import ints  # noqa: E402
from tidy_test import lib  # noqa: E402
from tidy_test import rect  # noqa: E402

QUICK = "--quick" in sys.argv
physics = C.CDLL(sys.argv[3])


def arrays(polygons):
    counts, sizes, xy = [], [], []

    for p in polygons:
        rings = [p.exterior, *p.interiors]
        counts.append(len(rings))

        for r in rings:
            sizes.append(len(r.coords) - 1)
            xy += [v for q in r.coords[:-1] for v in q]

    return ints(counts), ints(sizes), dbls(xy)


def rests(parts, sheets, smallest=0.0, gap=0.0, on=None):
    sizes = ints([0] * len(sheets))
    args = (
        len(parts),
        *arrays(parts),
        None if on is None else ints(on),
        len(sheets),
        *arrays(sheets),
        C.c_double(smallest),
        C.c_double(gap),
    )
    n = -lib.on_sheet_rest(*args, 0, sizes, None)
    xy = dbls([0.0] * (2 * n))
    assert lib.on_sheet_rest(*args, n, sizes, xy) == n
    out, at = [], 0

    for size in list(sizes)[: len(sheets)]:
        out.append(
            Polygon([(xy[2 * k], xy[2 * k + 1]) for k in range(at, at + size)]) if size else None
        )
        at += size

    return out


def by_shapely(parts, sheet, smallest, gap):
    x0, y0, x1, y1 = sheet.bounds
    a, b, c, d = unary_union([*parts, *[Polygon(h) for h in sheet.interiors]]).bounds
    best = 0

    for half in (
        box(c + gap, y0, x1, y1),
        box(x0, d + gap, x1, y1),
        box(x0, y0, a - gap, y1),
        box(x0, y0, x1, b - gap),
    ):
        if (
            half.bounds[0] >= half.bounds[2]
            or half.bounds[1] >= half.bounds[3]
            or c + gap >= x1
            and half.bounds[0] > x1
        ):
            continue

        cut = Polygon(sheet.exterior).intersection(half)
        pieces = [
            p for p in getattr(cut, "geoms", [cut]) if p.geom_type == "Polygon" and p.area > 0
        ]

        if not pieces:
            continue

        piece = max(pieces, key=lambda p: p.area)
        w, h = piece.bounds[2] - piece.bounds[0], piece.bounds[3] - piece.bounds[1]

        if min(w, h, piece.area / max(w, h)) >= smallest:
            best = max(best, piece.area)

    return best


def random_sheet(rnd):
    w, h = rnd.uniform(600, 2500), rnd.uniform(500, 1500)
    kind = rnd.randrange(5)

    if kind == 0:
        p = box(0, 0, w, h)
    elif kind == 1:
        p = Polygon([(0, 0), (w, 0), (w, h * 0.4), (w * 0.35, h * 0.4), (w * 0.35, h), (0, h)])
    elif kind == 2:  # a comb: a cut gives several pieces
        teeth = [(w, 0)]

        for k in range(5, 0, -1):
            teeth += [
                (w * k / 5, h * rnd.uniform(0.5, 1)),
                (w * (k - 0.5) / 5, h * rnd.uniform(0.5, 1)),
                (w * (k - 0.5) / 5, h * 0.3),
                (w * (k - 1) / 5, h * 0.3),
            ]

        p = Polygon([(0, 0), *teeth])
    elif kind == 3:
        p = Polygon(
            [
                (
                    w / 2 + w / 2 * rnd.uniform(0.5, 1) * math.cos(k * math.pi / 5),
                    h / 2 + h / 2 * rnd.uniform(0.5, 1) * math.sin(k * math.pi / 5),
                )
                for k in range(10)
            ]
        )
    else:
        p = box(0, 0, w, h).difference(box(w * 0.1, h * 0.1, w * 0.3, h * 0.4))

    return affinity.rotate(p, rnd.choice([0, 90, 180, 270]), origin=(0, 0))


def cuts():
    rnd, wrong, kept, count = random.Random(4), [], 0, 60 if QUICK else 600

    for k in range(count):
        u = rnd.choice([1, 0.001])
        sheet = random_sheet(rnd)

        if not sheet.is_valid:
            continue

        x0, y0, x1, y1 = sheet.bounds
        parts = []

        for _ in range(rnd.randint(1, 5)):
            w, h = rnd.uniform(30, 250), rnd.uniform(30, 250)
            x, y = rnd.uniform(x0, x0 + (x1 - x0) * 0.6), rnd.uniform(y0, y0 + (y1 - y0) * 0.6)

            if sheet.contains(box(x, y, x + w, y + h)):
                parts.append(box(x, y, x + w, y + h))

        if not parts:
            continue

        smallest, gap = rnd.choice([0, 50, 200]), rnd.choice([0, 0, 7])

        def small(p):
            return affinity.scale(p, u, u, origin=(0, 0))

        rest = rests(
            [small(p) for p in parts], [small(sheet)], smallest * u, gap * u, on=[0] * len(parts)
        )[0]
        want = by_shapely(parts, sheet, smallest or 0.1 * min(x1 - x0, y1 - y0), gap) * u * u
        kept += rest is not None

        if rest is None:
            ok = want == 0
        else:
            ok = (
                rest.is_valid
                and rest.exterior.is_ccw
                and abs(rest.area - want) <= 1e-6 * sheet.area * u * u
                and rest.difference(small(sheet).buffer(1e-6 * u)).area < 1e-9 * u * u
                and all(rest.intersection(small(p)).area < 1e-9 * u * u for p in parts)
            )

        if not ok:
            wrong.append((k, None if rest is None else rest.area, want))

    check(
        not wrong and kept > count / 4,
        f"the rest is the best of four straight cuts, {kept} sheets with a rest {wrong[:3]}",
    )

    sheet = box(0, 0, 1000, 500)
    r = rests([box(0, 0, 400, 500)], [sheet])[0]
    check(
        r.equals(box(400, 0, 1000, 500)) and len(r.exterior.coords) == 5,
        "a rectangle behind the last part, four corners",
    )
    check(
        rests([box(0, 0, 400, 500)], [sheet], gap=5)[0].equals(box(405, 0, 1000, 500)),
        "the cut keeps its distance",
    )
    check(
        rests([box(0, 0, 960, 500)], [sheet])[0] is None
        and rests([box(0, 0, 960, 500)], [sheet], 40)[0].area == 20000
        and rests([box(0, 0, 960, 500)], [sheet], 41)[0] is None,
        "narrower than the smallest width is waste",
    )
    check(
        rests([box(0, 0, 100, 100)], [sheet, affinity.translate(sheet, 1100)])[1] is None,
        "an empty sheet has no rest",
    )
    holed = Polygon(sheet.exterior, [box(600, 100, 700, 200).exterior])
    check(
        rests([box(0, 0, 100, 500)], [holed])[0].equals(box(700, 0, 1000, 500)),
        "a hole of the sheet is never in the rest",
    )
    check(rests([], [sheet]) == [None] and rests([], []) == [], "no parts, no sheets")


# ---- the solvers ---------------------------------------------------------------------------------


def exact_fit(job, order=0):
    """What the interfaces call after the other two solvers."""
    s = t.Nfp(C.sizeof(t.Nfp), 4, 1, 3, 10, 10, 20, 1, 1, 1, 1, 0, order, 2, 0.0, 0.0, 360.0)
    taken = lib.on_nest_exact_fit(job.p, 0, C.byref(s), C.c_double(1.0))
    assert taken >= 0, lib.on_nest_error(job.p)

    return taken


def constructive(job, copies, seconds=0.5, order=0, only_first=False):
    """All runs of one batch as the interfaces make them. Returns the number of runs."""
    runs, f, settings = 0, nc.Batch(), nc.Settings(24, 4, 0, 1, 1, order)

    while True:
        n = lib.on_nest_constructive_run(job.p, 0, C.byref(settings), C.byref(f))
        assert n >= 0, lib.on_nest_error(job.p)

        if n == 0:
            return runs

        runs += 1
        assert f.reserved2 >= 1
        p = nc.Params(
            64,
            f.sheet_limit,
            8,
            4,
            32,
            1000000,
            1,
            100,
            4,
            32768 | 8192 | 16384 | ((0, 131072, 262144)[order] or (512 if f.reserved2 > 1 else 0)),
            seconds / f.reserved2,
            f.scan_step,
            f.scale,
        )
        out, stats = (nc.Copy * n)(), nc.Stats(48)
        code = nc.engine.nc_solve(
            P(f.xy),
            f.points,
            P(f.ring_starts),
            P(f.ring_sizes),
            P(f.ring_groups),
            P(f.ring_holes),
            f.rings,
            P(f.quantities),
            P(f.mirrors),
            f.groups,
            P(f.angles),
            P(f.angle_starts),
            P(f.angle_counts),
            f.angle_count,
            C.c_double(f.width),
            C.c_double(f.height),
            C.byref(p),
            out,
            n,
            C.byref(stats),
        )
        assert code >= 0, nc.engine.nc_last_error()
        columns = [dbls([getattr(c, k) for c in out]) for k in ("tx", "ty", "angle")]
        where, flipped = (
            ints([-1 if only_first and runs > 1 else c.sheet for c in out]),
            ints([c.mirrored for c in out]),
        )
        shown = lib.on_nest_place_mirrored(
            job.p, 0, *columns, where, flipped, copies, ints([0] * copies), (t.Placement * copies)()
        )
        left = lib.on_nest_set_run(job.p, 0, *columns, where, flipped)
        assert left >= 0 and (order == 2 or shown == copies - left), (left, shown, copies)


def nest(solver, sheets, parts, order=0, copies_too=False):
    """sheets: polygons, parts: (polygon, copies). Returns {sheet or -1: [placed polygon]}."""

    def loops(p):
        return [list(r.coords)[:-1] for r in (p.exterior, *p.interiors)]

    job, copies = (
        t.Job([loops(s) for s in sheets], [(loops(p), n, 0) for p, n in parts]),
        sum(n for _, n in parts),
    )

    if solver == "OpenNest2":
        assert job.solve(generations=8, input_order=order) >= 0
    elif solver == "Collision":
        flat = t.Flat()
        assert lib.on_nest_flatten(job.p, 0, C.byref(flat)) >= 0
        settings = t.NpParams(
            num_rotations=4,
            seed=3,
            iter_mode=1,
            iter_budget=2000,
            max_sheets=flat.sheet_count,
            n_starts=1,
            part_holes_mode=1,
            pole_max=48,
            n_threads=2,
        )
        columns, where, used = [dbls([0] * copies) for _ in range(3)], ints([0] * copies), C.c_int()
        arrays_ = [P(getattr(flat, k)) for k in ("part_sizes", "part_xy", "part_rotations")]
        stock = [
            P(getattr(flat, k))
            for k in (
                "sheet_sizes",
                "sheet_xy",
                "sheet_hole_counts",
                "sheet_hole_sizes",
                "sheet_hole_xy",
                "part_hole_counts",
                "part_hole_sizes",
                "part_hole_xy",
            )
        ]
        assert (
            physics.np_nest(
                copies,
                *arrays_,
                flat.sheet_count,
                *stock,
                C.byref(settings),
                *columns,
                where,
                C.byref(used),
            )
            == 0
        )
        lib.on_nest_set_result(job.p, 0, *columns, where, used.value)
        exact_fit(job)
        lib.on_nest_assemble(job.p)
    else:
        constructive(job, copies, order=order)
        exact_fit(job, order)
        lib.on_nest_assemble(job.p)

    refs = ints([0] * 400)
    index = [refs[2 * k + 1] for k in range(lib.on_nest_result_sheets(job.p, 200, refs))]
    out = {}

    if copies_too:
        return [(g, index[s] if s >= 0 else -1, polygon) for g, s, polygon, _ in job.polygons()]

    for _, s, polygon, _ in job.polygons():
        out.setdefault(index[s] if s >= 0 else -1, []).append(polygon)

    return out


def fault(sheets, parts, layout, slack):
    if sum(map(len, layout.values())) != sum(n for _, n in parts):
        return "copies"

    if -1 in layout:
        return f"{len(layout[-1])} left out"

    for s, placed in layout.items():
        for i, p in enumerate(placed):
            if p.difference(sheets[s].buffer(slack)).area > 0:
                return f"part outside sheet {s}"

            if any(p.intersection(q).area > slack * p.length for q in placed[:i]):
                return f"overlap on sheet {s}"

    return ""


def circle(solver, u):
    def small(p):
        return affinity.scale(p, u, u, origin=(0, 0))

    full = [small(box(1300 * k, 0, 1300 * k + 1200, 800)) for k in range(5)]
    shapes = [
        Polygon(r)
        for r in (
            rect(300, 200),
            rect(150, 90),
            [(0, 0), (220, 0), (0, 160)],
            [(0, 0), (240, 0), (240, 70), (80, 70), (80, 200), (0, 200)],
        )
    ]
    parts = [(small(p), 4) for p in shapes]
    first = nest(solver, full, parts)
    wrong = fault(full, parts, first, 0.05 * u)
    rest = [r for r in rests([p for s in first.values() for p in s], full) if r is not None]
    check(
        not wrong and len(first) == 1 and len(rest) == 1,
        f"{solver}, unit {u}: job 1 on one sheet, one rest {wrong}",
    )

    if len(rest) != 1:
        return

    # The rest comes first. A small job fits on it, a larger one also opens full sheets.
    sheets = [rest[0], *[affinity.translate(s, 7000 * u) for s in full]]
    few = nest(solver, sheets, [(small(shapes[1]), 4)])
    check(
        set(few) == {0} and not fault(sheets, [(small(shapes[1]), 4)], few, 0.05 * u),
        f"{solver}, unit {u}: a small job 2 opens no full sheet",
    )
    many = nest(solver, sheets, parts)
    fill = sum(p.area for p in many.get(0, [])) / rest[0].area
    check(
        not fault(sheets, parts, many, 0.05 * u) and set(many) <= {0, 1} and fill > 0.5,
        f"{solver}, unit {u}: job 2 starts on the rest ({fill:.0%} full), sheets {sorted(many)} {fault(sheets, parts, many, 0.05 * u)}",
    )


def odd_offcuts(solver):
    corner = Polygon([(0, 0), (1000, 0), (1000, 250), (400, 250), (400, 600), (0, 600)])
    bent = Polygon([(1300, 0), (2000, 0), (2060, 300), (1800, 520), (1550, 360), (1300, 420)])
    window = Polygon(rect(900, 600, 2300), [rect(200, 200, 2600, 200)])
    full = [box(3500 + 1300 * k, 0, 4700 + 1300 * k, 800) for k in range(5)]
    sheets = [corner, bent, window, *full]
    parts = [
        (Polygon(r), n)
        for r, n in ((rect(300, 200), 14), (rect(150, 90), 14), ([(0, 0), (220, 0), (0, 160)], 14))
    ]
    layout = nest(solver, sheets, parts)
    wrong = fault(sheets, parts, layout, 0.05)
    check(
        not wrong and {0, 1, 2} <= set(layout) and max(layout) <= 4,
        f"{solver}: three odd offcuts first, sheets {sorted(layout)} {wrong}",
    )
    big = [(box(0, 0, 1100, 700), 2), (box(0, 0, 150, 90), 6)]
    layout = nest(solver, sheets, big)
    wrong = fault(sheets, big, layout, 0.05)
    check(
        not wrong and max(layout) <= 4 and min(layout) < 3,
        f"{solver}: large parts pass over the offcuts, small ones use them, sheets {sorted(layout)} {wrong}",
    )


def ordered(solver):
    """Strict: the sheets never go back, a part is passed over only when no later sheet can take it. Loose: gaps may be filled."""
    rnd = random.Random(9)

    for k in range(2 if QUICK else 8):
        offcuts = [box(0, 0, rnd.uniform(350, 900), rnd.uniform(350, 700)) for _ in range(3)]
        offcuts[1] = Polygon([(0, 0), (800, 0), (800, 250), (300, 250), (300, 600), (0, 600)])
        stock = [
            affinity.translate(s, 1300 * i)
            for i, s in enumerate(offcuts + [box(0, 0, 1200, 800)] * 5)
        ]
        parts = [
            (box(0, 0, rnd.uniform(60, 600), rnd.uniform(60, 400)), rnd.randint(1, 3))
            for _ in range(9)
        ]
        parts[rnd.randrange(9)] = (box(0, 0, 1500, 900), 1)  # fits on no sheet

        for order in (1, 2):
            copies = nest(solver, stock, parts, order, True)
            on = [s for _, s, _ in copies if s >= 0]
            missing = [g for g, s, _ in copies if s < 0]
            layout = {s: [p for _, q, p in copies if q == s] for s in on}
            wrong = fault(stock, [(None, len(on))], layout, 0.05)
            check(
                not wrong
                and [parts[g][0].bounds[2] for g in missing] == [1500]
                and (order == 1 or on == sorted(on)),
                f"{solver}, job {k}, {('', 'loose', 'strict')[order]}: sheets {on} left out {missing} {wrong}",
            )


def main():
    cuts()

    for solver in ("OpenNest2", "Collision", "Constructive"):
        for u in (1,) if QUICK else (1, 0.001):
            circle(solver, u)

        odd_offcuts(solver)

        if solver != "Collision":
            ordered(solver)

    # Equal sheets are one run.
    job = t.Job([[rect(1200, 800, 1300 * k)] for k in range(5)], [([rect(300, 200)], 30, 0)])
    check(constructive(job, 30, 0.5) == 1, "equal sheets are solved in one go")
    # Two runs whose second one places nothing: the search of OpenNest2 takes over all parts, also
    # those of the first run.
    sheets = [box(0, 0, 700, 800), *[box(1300 * k, 0, 1300 * k + 1200, 800) for k in range(1, 5)]]
    job = t.Job(
        [[list(s.exterior.coords)[:-1]] for s in sheets],
        [([rect(300, 200)], 12, 0), ([rect(150, 90)], 20, 0)],
    )
    constructive(job, 32, 0.5, only_first=True)
    taken = exact_fit(job)
    lib.on_nest_assemble(job.p)
    copies = job.polygons()
    check(
        taken == 1 and len(copies) == 32 and all(s >= 0 for _, s, _, _ in copies),
        "on_nest_exact_fit after several runs keeps every part",
    )
    print("all passed" if not t.bad else f"{t.bad} failed")

    return t.bad


if __name__ == "__main__":
    sys.exit(main() != 0)
