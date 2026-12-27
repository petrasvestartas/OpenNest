"""Jobs of the interfaces with the part-by-part engine: sheets and parts in world coordinates, batches, holes,
rotation limits, mirrored copies, parts that fit only tilted.

    python constructive_job_test.py <nfp_nest library> <nest_constructive library>

Checks the world layout against the outlines as given, with shapely.
"""

import ctypes as C
import math
import os
import sys

from shapely import intersection
from shapely.geometry import Polygon

core, engine = C.CDLL(sys.argv[1]), C.CDLL(sys.argv[2])
Double, Int, Pointer = C.c_double, C.c_int, C.c_void_p
core.on_nest_create.restype = Pointer
core.on_nest_error.restype = C.c_char_p
core.on_nest_batch_shift.restype = Double
engine.nc_last_error.restype = C.c_char_p


def fields(kind, names):
    return [(n, kind) for n in names.split()]


class Settings(C.Structure):
    _fields_ = fields(Int, "struct_size rotations mirror use_holes extra_angles input_order")


class NfpSettings(C.Structure):
    _fields_ = fields(
        Int,
        "struct_size rotations placement seed mutation population generations attempts all_rotations exact_nfp use_holes simplify input_order tidy",
    ) + fields(Double, "spacing curve_tolerance rotation_limit")


class Batch(C.Structure):
    _fields_ = (
        fields(Int, "points rings groups angle_count sheet_limit reserved")
        + fields(Double, "width height")
        + fields(
            Pointer,
            "xy ring_starts ring_sizes ring_groups ring_holes quantities mirrors angles angle_starts angle_counts",
        )
        + fields(Int, "copies reserved2")
        + fields(Double, "scan_step scale")
    )


class Params(C.Structure):
    _fields_ = fields(
        Int, "struct_size max_sheets beam branch positions restarts workers seed rotations flags"
    ) + fields(Double, "time_limit scan_step scale")


class Copy(C.Structure):
    _fields_ = fields(Int, "part copy sheet mirrored") + fields(Double, "tx ty angle")


class Stats(C.Structure):
    _fields_ = (
        fields(Int, "struct_size placed requested sheets iterations cancelled")
        + fields(C.c_int64, "hits misses")
        + fields(Double, "elapsed")
    )


class Placement(C.Structure):
    _fields_ = fields(Double, "m00 m01 m10 m11 tx ty tz")


def rect(x, y, w, h):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def rings(outline):
    closed = [r + r[:1] for r in outline]
    return (
        len(closed),
        (Int * len(closed))(*map(len, closed)),
        (Double * (3 * sum(map(len, closed))))(
            *[c for r in closed for x, y in r for c in (x, y, 0.0)]
        ),
    )


def prepare(
    sheet_sets, parts, batch=0, rotations=8, mirror=0, holes=1, extra=1, order=0, ranks=None
):
    """parts: (batch, outline, copies, own rotations)"""
    job = Pointer(core.on_nest_create())

    for s, sheets in enumerate(sheet_sets):
        for sheet in sheets:
            assert core.on_nest_add_sheet(job, s, *rings(sheet)) >= 0

    for i, (b, outline, copies, own) in enumerate(parts):
        assert (
            core.on_nest_add_group(job, b, *rings(outline), copies, own, ranks[i] if ranks else i)
            >= 0
        )

    out = Batch()
    # 20: the settings of a caller from before input_order
    code = core.on_nest_constructive_batch(
        job,
        batch,
        C.byref(Settings(24 if order else 20, rotations, mirror, holes, extra, order)),
        C.byref(out),
    )

    return job, out, code


def nest(
    sheet_sets,
    parts,
    rotations=8,
    mirror=0,
    holes=1,
    extra=1,
    seconds=0.0,
    order=0,
    ranks=None,
    restarts=4,
    fit=None,
):
    """Returns [(part, sheet or -1, polygon, turn in degrees, mirrored)], the polygons of the sheets used, left out"""
    batches = max(p[0] for p in parts) + 1

    for b in range(batches):
        if b == 0:
            job, f, code = prepare(
                sheet_sets, parts, 0, rotations, mirror, holes, extra, order, ranks
            )
        else:
            code = core.on_nest_constructive_batch(
                job, b, C.byref(Settings(24, rotations, mirror, holes, extra, order)), C.byref(f)
            )

        assert code >= 0, core.on_nest_error(job)
        p = Params(
            64,
            f.sheet_limit,
            8,
            4,
            32,
            restarts,
            1,
            100,
            rotations,
            32768 | 8192 | (16384 if extra else 0) | (0, 131072, 262144)[order],
            seconds,
            f.scan_step,
            f.scale,
        )
        n, out, stats = f.copies, (Copy * f.copies)(), Stats(48)
        code = engine.nc_solve(
            Pointer(f.xy),
            f.points,
            Pointer(f.ring_starts),
            Pointer(f.ring_sizes),
            Pointer(f.ring_groups),
            Pointer(f.ring_holes),
            f.rings,
            Pointer(f.quantities),
            Pointer(f.mirrors),
            f.groups,
            Pointer(f.angles),
            Pointer(f.angle_starts),
            Pointer(f.angle_counts),
            f.angle_count,
            Double(f.width),
            Double(f.height),
            C.byref(p),
            out,
            n,
            C.byref(stats),
        )
        assert code >= 0, engine.nc_last_error()
        numbers = [(Double * n)(*[getattr(c, k) for c in out]) for k in ("tx", "ty", "angle")]
        sheet, flipped = (Int * n)(*[c.sheet for c in out]), (Int * n)(*[c.mirrored for c in out])
        shown = core.on_nest_place_mirrored(
            job, b, *numbers, sheet, flipped, n, (Int * n)(), (Placement * n)()
        )
        assert shown == stats.placed
        assert core.on_nest_set_mirrored(job, b, *numbers, sheet, flipped, stats.sheets) >= 0

        if fit is not None:  # on_nest_exact_fit with this order of parts
            assert (
                core.on_nest_exact_fit(
                    job,
                    b,
                    C.byref(
                        NfpSettings(
                            C.sizeof(NfpSettings),
                            4,
                            1,
                            3,
                            10,
                            10,
                            20,
                            1,
                            1,
                            1,
                            1,
                            0,
                            fit,
                            2,
                            0.0,
                            0.0,
                            360.0,
                        )
                    ),
                    Double(0.0),
                )
                >= 0
            )

    left_out = core.on_nest_assemble(job)
    total = sum(p[2] for p in parts)
    group, sheet, at = (Int * total)(), (Int * total)(), (Placement * total)()
    assert core.on_nest_result(job, total, group, sheet, at) == total
    refs, owner = (Int * 200)(), (Int * 100)()
    count = core.on_nest_result_sheets(job, 100, refs)
    core.on_nest_result_batches(job, 100, owner)
    used = []

    for k in range(count):
        dx, s = core.on_nest_batch_shift(job, owner[k]), sheet_sets[refs[2 * k]][refs[2 * k + 1]]
        used.append(
            Polygon([(x + dx, y) for x, y in s[0]], [[(x + dx, y) for x, y in r] for r in s[1:]])
        )

    placed = []

    for g, s, t in zip(group, sheet, at):

        def move(r):
            return [(t.m00 * x + t.m01 * y + t.tx, t.m10 * x + t.m11 * y + t.ty) for x, y in r]

        outline = parts[g][1]
        placed.append(
            (
                g,
                s,
                Polygon(move(outline[0]), [move(r) for r in outline[1:]]),
                math.degrees(math.atan2(-t.m01, t.m11)) % 360,
                t.m00 * t.m11 - t.m01 * t.m10 < 0,
            )
        )

    core.on_nest_destroy(job)
    check(placed, used)
    assert left_out == sum(1 for p in placed if p[1] < 0)

    return placed, used, left_out


def check(placed, used):
    for i, (_, s, shape, _, _) in enumerate(placed):
        assert shape.is_valid

        if s < 0:
            assert all(shape.intersection(u).area < 1e-3 for u in used), (
                "a left out part lies on a sheet"
            )
            continue

        assert shape.difference(used[s].buffer(1e-3)).area < 1e-9, "a part leaves its sheet"
        # on a grid: without one GEOS 3.14 gives the whole area of a part for some pairs that share
        # an edge
        assert all(
            intersection(shape, q[2], grid_size=1e-7).area < 1e-2 for q in placed[:i] if q[1] == s
        ), "two parts overlap"


def on_steps(turn, n):
    return min(abs(turn - 360 * k / n) for k in range(n + 1)) < 1e-6


ELL = [[(5, 5), (35, 5), (35, 15), (15, 15), (15, 40), (5, 40)]]
FRAME = [rect(500, 80, 60, 60), rect(510, 90, 40, 40)[::-1]]


def test_layout():
    stock = [
        [rect(200 + 130 * i, 50, 100, 80), rect(240 + 130 * i, 80, 10, 10)[::-1]] for i in range(4)
    ]
    parts = [(0, ELL, 6, 0), (0, FRAME, 2, 4), (0, [rect(0, 0, 18, 18)], 4, 0)]
    placed, used, left_out = nest([stock], parts)
    assert left_out == 0 and 1 <= len(used) <= 3
    frames = [p[2] for p in placed if p[0] == 1]
    assert any(Polygon(f.exterior).contains(p[2]) for f in frames for p in placed if p[0] == 2), (
        "no part in a hole"
    )
    placed, _, left_out = nest([[sheet[:1] for sheet in stock]], parts, holes=0)
    frames = [p[2] for p in placed if p[0] == 1]
    assert left_out == 0
    assert not any(
        Polygon(f.exterior).contains(p[2]) for f in frames for p in placed if p[0] == 2
    ), "holes are off"


def test_holes_filled():
    """Four frames fill the sheet, so the sixteen squares fit only four to a hole. Also in the order of the parts."""
    stock = [[rect(0, 0, 1000, 1000)]] * 3
    parts = [
        (0, [rect(0, 0, 480, 480), rect(40, 40, 400, 400)[::-1]], 4, 4),
        (0, [rect(0, 0, 180, 180)], 16, 4),
    ]

    for order in (0, 1, 2):
        placed, used, left_out = nest([stock], parts, rotations=4, order=order)
        frames = [p for p in placed if p[0] == 0]
        inside = sum(
            1
            for p in placed
            if p[0] == 1
            and any(f[1] == p[1] and Polygon(f[2].exterior).contains(p[2]) for f in frames)
        )
        assert (left_out, len(used), inside) == (0, 1, 16), (order, left_out, len(used), inside)

    # A frame in a frame, and squares in the inner one.
    parts = [
        (0, [rect(0, 0, 800, 800), rect(50, 50, 700, 700)[::-1]], 1, 4),
        (0, [rect(0, 0, 690, 690), rect(45, 45, 600, 600)[::-1]], 1, 4),
        (0, [rect(0, 0, 290, 290)], 4, 4),
    ]
    placed, used, left_out = nest([[[rect(0, 0, 800, 800)]]], parts, rotations=4)
    assert left_out == 0 and len(used) == 1, (left_out, len(used))


def test_limits():
    stock = [[rect(0, 0, 100, 80)]] * 6
    parts = [(0, ELL, 3, 1), (0, ELL, 3, 2), (0, ELL, 3, 4), (0, ELL, 3, 6), (0, ELL, 3, 0)]
    placed, _, left_out = nest([stock], parts)
    assert left_out == 0

    for g, _, _, turn, mirrored in placed:
        assert not mirrored and (parts[g][3] == 0 or on_steps(turn, parts[g][3])), (g, turn)

    assert all(on_steps(p[3], 1) for p in nest([stock], [(0, ELL, 6, 0)], rotations=1)[0]), (
        "1 = not turned"
    )
    slanted = [[(0, 0), (40, 10), (35, 30), (-5, 20)]]
    assert all(
        on_steps(p[3], 4) for p in nest([stock], [(0, slanted, 6, 0)], rotations=4, extra=0)[0]
    )


def test_mirror():
    stock = [[rect(0, 0, 45, 36)]] * 4
    part = [[(0, 0), (40, 0), (0, 30)]]
    plain, mirrored = nest([stock], [(0, part, 4, 1)]), nest([stock], [(0, part, 4, 1)], mirror=1)
    assert not any(p[4] for p in plain[0])
    assert mirrored[2] == plain[2] == 0


def test_tilted():
    """A strip longer than the sheet that fits at an angle: 1200 x 40 on 1000 x 850."""
    stock, strip = [[rect(0, 0, 1000, 850)]] * 2, [rect(300, 10, 1200, 40)]
    placed, _, left_out = nest([stock], [(0, strip, 2, 0)], rotations=4)
    assert left_out == 0, "free to turn: the angles at which it fits are found"
    assert nest([stock], [(0, strip, 1, 0)], rotations=4, extra=0)[2] == 1, (
        "extra angles off: only 0, 90, 180, 270"
    )
    assert nest([stock], [(0, strip, 1, 0)], rotations=1)[2] == 1, "one rotation: not turned"
    placed, _, left_out = nest([stock], [(0, strip, 2, 36)])
    assert left_out == 0 and all(on_steps(p[3], 36) for p in placed), (
        "own limit of 36 steps: 40 degrees"
    )
    placed, _, left_out = nest([stock], [(0, strip, 2, 4), (0, [rect(0, 0, 200, 100)], 2, 0)])
    assert left_out == 2 and all((p[1] < 0) == (p[0] == 0) for p in placed), (
        "own limit of 4: left out, the others placed"
    )
    tilt = math.radians(17)
    drawn = [
        [
            (x * math.cos(tilt) - y * math.sin(tilt), x * math.sin(tilt) + y * math.cos(tilt))
            for x, y in strip[0]
        ]
    ]
    assert nest([stock], [(0, drawn, 2, 0)])[2] == 0
    exact = [rect(0, 0, 999.99, 40)]
    exact = [
        [
            (x * math.cos(tilt) - y * math.sin(tilt), x * math.sin(tilt) + y * math.cos(tilt))
            for x, y in exact[0]
        ]
    ]
    assert nest([[[rect(0, 0, 1000, 50)]]], [(0, exact, 1, 0)])[2] == 0, (
        "drawn tilted, as long as the sheet"
    )


def test_batches():
    sheets = [[[rect(0, 0, 100, 80)]] * 2, [[rect(0, 300, 60, 60)]]]
    parts = [(0, ELL, 3, 0), (1, ELL, 2, 0), (2, ELL, 2, 0)]
    placed, used, left_out = nest(sheets, parts)
    assert left_out == 0 and all(used[s].bounds[1] == (0 if g == 0 else 300) for g, s, *_ in placed)
    assert {s for g, s, *_ in placed if g == 1}.isdisjoint({s for g, s, *_ in placed if g == 2})


def test_refuses():
    for sheets in (
        [[rect(0, 0, 100, 80)], [rect(200, 0, 100, 81)]],
        [[[(0, 0), (100, 0), (80, 80), (0, 80)]]],
        [[rect(0, 0, 100, 80)], [rect(200, 0, 100, 80), rect(210, 10, 5, 5)]],
    ):
        job, _, code = prepare([sheets], [(0, ELL, 1, 0)])
        assert code < 0 and b"same upright rectangle" in core.on_nest_error(job)
        core.on_nest_destroy(job)


def in_order(placed, ranks):
    """The sheets of the copies in the order of the parts; the result itself is group after group."""
    assert [p[0] for p in placed] == sorted(p[0] for p in placed)

    return [p[1] for p in sorted(placed, key=lambda p: ranks[p[0]])]


def test_order():
    stock = [[rect(300 * i, 0, 100, 100)] for i in range(6)]

    def run(sizes, order, copies=None):
        return in_order(
            nest(
                [stock],
                [
                    (0, [rect(0, 0, w, h)], copies[i] if copies else 1, 0)
                    for i, (w, h) in enumerate(sizes)
                ],
                rotations=4,
                order=order,
                seconds=0.2,
            )[0],
            range(len(sizes)),
        )

    assert run([(90, 90), (80, 80), (8, 8)], 2) == [0, 1, 1], "strict: no later part goes back"
    assert run([(90, 90), (80, 80), (8, 8)], 1) == [0, 1, 0], "loose: the gap is filled"
    assert run([(90, 90), (150, 20), (8, 8)], 2) == [0, -1, 0], "a part for no sheet closes none"
    assert run([(30, 30), (95, 60), (90, 90)], 2, [2, 1, 1]) == [0, 0, 0, 1], (
        "placed anew before the sheet is closed"
    )

    # on_nest_exact_fit sees three sheets where the area asks for two. Told the order it leaves a
    # strict layout alone; without the order it would put the third part back onto the first sheet.
    def fitted(fit):
        return in_order(
            nest(
                [stock],
                [(0, [rect(0, 0, w, h)], 1, 0) for w, h in ((90, 40), (90, 90), (90, 40))],
                rotations=4,
                order=2,
                seconds=0.2,
                fit=fit,
            )[0],
            range(3),
        )

    assert fitted(None) == [0, 1, 2] and fitted(2) == [0, 1, 2], (
        "strict stays strict after on_nest_exact_fit"
    )
    assert len(set(fitted(0))) == 2, "without the order the search of OpenNest2 saves a sheet"


def test_wider_search_only_for_opennest2():
    """NFP_X_POLICYGENE=0 takes one part out of the wider search and means nothing to the classic one. So it changes the
    layouts of on_nest_solve_nfp, and must not change those of on_nest_exact_fit, which runs after the other two solvers."""
    import random

    def settings(seed):
        return C.byref(
            NfpSettings(
                C.sizeof(NfpSettings), 4, 1, seed, 10, 10, 3, 1, 1, 1, 1, 0, 0, 2, 0.0, 0.0, 360.0
            )
        )

    def layout(seed, exact):
        rng = random.Random(seed)
        parts = [
            (0, [[(0, 0), (w, 0), (w, t), (t, t), (0, h)]], 2, 0)
            for w, h, t in (
                (rng.uniform(20, 60), rng.uniform(20, 60), rng.uniform(6, 15)) for _ in range(8)
            )
        ]
        job, batch, code = prepare([[[rect(0, 0, 100, 90)]] * 8], parts)
        assert code >= 0, core.on_nest_error(job)
        n = 16

        if exact:  # all parts are left out, so any layout is better
            zero, flags = (Double * n)(), (Int * n)()
            assert (
                core.on_nest_set_mirrored(job, 0, zero, zero, zero, (Int * n)(*[-1] * n), flags, 0)
                >= 0
            )
            assert core.on_nest_exact_fit(job, 0, settings(seed), Double(0.0)) == 1
            assert core.on_nest_assemble(job) == 0
        else:
            assert core.on_nest_solve_nfp(job, settings(seed)) >= 0, core.on_nest_error(job)

        group, sheet, at = (Int * n)(), (Int * n)(), (Placement * n)()
        assert core.on_nest_result(job, n, group, sheet, at) == n
        core.on_nest_destroy(job)

        return [(g, s, t.m00, t.m01, t.tx, t.ty) for g, s, t in zip(group, sheet, at)]

    def changed(exact):
        plain = [layout(seed, exact) for seed in range(6)]
        os.environ["NFP_X_POLICYGENE"] = "0"

        try:
            return sum(layout(seed, exact) != old for seed, old in enumerate(plain))
        finally:
            del os.environ["NFP_X_POLICYGENE"]

    assert changed(exact=False) > 0, "OpenNest2 has the wider search"
    assert changed(exact=True) == 0, "the search after the other solvers is the classic one"


def test_order_random():
    import random

    sheets = [0, 0, 0]

    for k in range(24):
        rng = random.Random(k)
        size = rng.choice((1.0, 0.001))
        stock = [[rect(0, 0, 100, 80)] + ([rect(40, 30, 12, 10)[::-1]] if k % 3 == 0 else [])] * 14
        parts = []

        for _ in range(rng.randint(5, 11)):
            w, h, t = rng.uniform(10, 60), rng.uniform(10, 60), rng.uniform(4, 9)
            shape = rng.choice(
                (
                    [rect(5, 5, w, h)],
                    [[(0, 0), (w, 0), (w, t), (t, t), (t, h), (0, h)]],
                    [[(0, 0), (w, 0), (0, h)]],
                    [rect(0, 0, w + 12, h + 12), rect(4, 4, w + 4, h + 4)[::-1]],
                )
            )
            parts.append((0, shape, rng.choice((1, 1, 2, 3)), rng.choice((0, 0, 4, 1))))

        if k % 4 == 0:
            parts.insert(2, (0, [rect(0, 0, 200, 5)], 1, 0))

        def big(rings):
            return [[(x * size * 10, y * size * 10) for x, y in r] for r in rings]

        if size < 1:  # drawn in metres
            stock, parts = [big(s) for s in stock], [(b, big(o), c, n) for b, o, c, n in parts]

        ranks = list(range(len(parts)))
        rng.shuffle(ranks)
        unfit = set()

        for order in (0, 1, 2):
            placed, used, left_out = nest(
                [stock], parts, order=order, ranks=ranks, seconds=(0.0, 0.3)[k % 2], restarts=20
            )
            out = {p[0] for p in placed if p[1] < 0}
            assert order == 0 or out == unfit, (
                k,
                order,
                out,
                unfit,
            )  # only parts that fit no empty sheet
            unfit = out
            sheets[order] += len(used)
            line = [s for s in in_order(placed, ranks) if s >= 0]
            assert order != 2 or line == sorted(line), (k, line)
            assert order != 2 or sorted(set(line)) == list(range(len(set(line)))), (
                k,
                line,
                "an empty sheet is passed",
            )

    print(f"   sheets of 24 random jobs: off {sheets[0]}, loose {sheets[1]}, strict {sheets[2]}")


if __name__ == "__main__":
    for name, test in list(globals().items()):
        if name.startswith("test_"):
            test()
            print("ok", name[5:])
