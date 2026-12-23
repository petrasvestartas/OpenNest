"""Jobs of the interfaces with the part-by-part engine: sheets and parts in world coordinates, batches, holes,
rotation limits, mirrored copies, parts that fit only tilted.

    python constructive_job_test.py <nfp_nest library> <nest_constructive library>

Checks the world layout against the outlines as given, with shapely.
"""
import ctypes as C
import math
import sys

from shapely.geometry import Polygon

core, engine = C.CDLL(sys.argv[1]), C.CDLL(sys.argv[2])
D, I, P = C.c_double, C.c_int, C.c_void_p
core.on_nest_create.restype = P
core.on_nest_error.restype = C.c_char_p
core.on_nest_batch_shift.restype = D
engine.nc_last_error.restype = C.c_char_p


def fields(kind, names):
    return [(n, kind) for n in names.split()]


class Settings(C.Structure):
    _fields_ = fields(I, "struct_size rotations mirror use_holes extra_angles")


class Batch(C.Structure):
    _fields_ = fields(I, "points rings groups angle_count sheet_limit reserved") + fields(D, "width height") + fields(
        P, "xy ring_starts ring_sizes ring_groups ring_holes quantities mirrors angles angle_starts angle_counts") + fields(
        I, "copies reserved2") + fields(D, "scan_step scale")


class Params(C.Structure):
    _fields_ = fields(I, "struct_size max_sheets beam branch positions restarts workers seed rotations flags") + fields(
        D, "time_limit scan_step scale")


class Copy(C.Structure):
    _fields_ = fields(I, "part copy sheet mirrored") + fields(D, "tx ty angle")


class Stats(C.Structure):
    _fields_ = fields(I, "struct_size placed requested sheets iterations cancelled") + fields(C.c_int64, "hits misses") + \
        fields(D, "elapsed")


class Placement(C.Structure):
    _fields_ = fields(D, "m00 m01 m10 m11 tx ty tz")


def rect(x, y, w, h):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def rings(outline):
    closed = [r + r[:1] for r in outline]
    return len(closed), (I * len(closed))(*map(len, closed)), (D * (3 * sum(map(len, closed))))(
        *[c for r in closed for x, y in r for c in (x, y, 0.0)])


def prepare(sheet_sets, parts, batch=0, rotations=8, mirror=0, holes=1, extra=1):
    """parts: (batch, outline, copies, own rotations)"""
    job = P(core.on_nest_create())
    for s, sheets in enumerate(sheet_sets):
        for sheet in sheets:
            assert core.on_nest_add_sheet(job, s, *rings(sheet)) >= 0
    for i, (b, outline, copies, own) in enumerate(parts):
        assert core.on_nest_add_group(job, b, *rings(outline), copies, own, i) >= 0
    out = Batch()
    code = core.on_nest_constructive_batch(job, batch, C.byref(Settings(20, rotations, mirror, holes, extra)), C.byref(out))
    return job, out, code


def nest(sheet_sets, parts, rotations=8, mirror=0, holes=1, extra=1, seconds=0.0):
    """Returns [(part, sheet or -1, polygon, turn in degrees, mirrored)], the polygons of the sheets used, left out"""
    batches = max(p[0] for p in parts) + 1
    for b in range(batches):
        if b == 0:
            job, f, code = prepare(sheet_sets, parts, 0, rotations, mirror, holes, extra)
        else:
            code = core.on_nest_constructive_batch(job, b, C.byref(Settings(20, rotations, mirror, holes, extra)), C.byref(f))
        assert code >= 0, core.on_nest_error(job)
        p = Params(64, f.sheet_limit, 8, 4, 32, 4, 1, 100, rotations, 32768 | 8192 | (16384 if extra else 0), seconds,
                   f.scan_step, f.scale)
        n, out, stats = f.copies, (Copy * f.copies)(), Stats(48)
        code = engine.nc_solve(P(f.xy), f.points, P(f.ring_starts), P(f.ring_sizes), P(f.ring_groups), P(f.ring_holes),
                               f.rings, P(f.quantities), P(f.mirrors), f.groups, P(f.angles), P(f.angle_starts),
                               P(f.angle_counts), f.angle_count, D(f.width), D(f.height), C.byref(p), out, n, C.byref(stats))
        assert code >= 0, engine.nc_last_error()
        numbers = [(D * n)(*[getattr(c, k) for c in out]) for k in ("tx", "ty", "angle")]
        sheet, flipped = (I * n)(*[c.sheet for c in out]), (I * n)(*[c.mirrored for c in out])
        shown = core.on_nest_place_mirrored(job, b, *numbers, sheet, flipped, n, (I * n)(), (Placement * n)())
        assert shown == stats.placed
        assert core.on_nest_set_mirrored(job, b, *numbers, sheet, flipped, stats.sheets) >= 0
    left_out = core.on_nest_assemble(job)
    total = sum(p[2] for p in parts)
    group, sheet, at = (I * total)(), (I * total)(), (Placement * total)()
    assert core.on_nest_result(job, total, group, sheet, at) == total
    refs, owner = (I * 200)(), (I * 100)()
    count = core.on_nest_result_sheets(job, 100, refs)
    core.on_nest_result_batches(job, 100, owner)
    used = []
    for k in range(count):
        dx, s = core.on_nest_batch_shift(job, owner[k]), sheet_sets[refs[2 * k]][refs[2 * k + 1]]
        used.append(Polygon([(x + dx, y) for x, y in s[0]], [[(x + dx, y) for x, y in r] for r in s[1:]]))
    placed = []
    for g, s, t in zip(group, sheet, at):
        move = lambda r: [(t.m00 * x + t.m01 * y + t.tx, t.m10 * x + t.m11 * y + t.ty) for x, y in r]
        outline = parts[g][1]
        placed.append((g, s, Polygon(move(outline[0]), [move(r) for r in outline[1:]]),
                       math.degrees(math.atan2(-t.m01, t.m11)) % 360, t.m00 * t.m11 - t.m01 * t.m10 < 0))
    core.on_nest_destroy(job)
    check(placed, used)
    assert left_out == sum(1 for p in placed if p[1] < 0)
    return placed, used, left_out


def check(placed, used):
    for i, (_, s, shape, _, _) in enumerate(placed):
        assert shape.is_valid
        if s < 0:
            assert all(shape.intersection(u).area < 1e-3 for u in used), "a left out part lies on a sheet"
            continue
        assert shape.difference(used[s].buffer(1e-3)).area < 1e-9, "a part leaves its sheet"
        assert all(shape.intersection(q[2]).area < 1e-2 for q in placed[:i] if q[1] == s), "two parts overlap"


def on_steps(turn, n):
    return min(abs(turn - 360 * k / n) for k in range(n + 1)) < 1e-6


ELL = [[(5, 5), (35, 5), (35, 15), (15, 15), (15, 40), (5, 40)]]
FRAME = [rect(500, 80, 60, 60), rect(510, 90, 40, 40)[::-1]]


def test_layout():
    stock = [[rect(200 + 130 * i, 50, 100, 80), rect(240 + 130 * i, 80, 10, 10)[::-1]] for i in range(4)]
    parts = [(0, ELL, 6, 0), (0, FRAME, 2, 4), (0, [rect(0, 0, 18, 18)], 4, 0)]
    placed, used, left_out = nest([stock], parts)
    assert left_out == 0 and 1 <= len(used) <= 3
    frames = [p[2] for p in placed if p[0] == 1]
    assert any(Polygon(f.exterior).contains(p[2]) for f in frames for p in placed if p[0] == 2), "no part in a hole"
    placed, _, left_out = nest([[sheet[:1] for sheet in stock]], parts, holes=0)
    frames = [p[2] for p in placed if p[0] == 1]
    assert left_out == 0
    assert not any(Polygon(f.exterior).contains(p[2]) for f in frames for p in placed if p[0] == 2), "holes are off"


def test_limits():
    stock = [[rect(0, 0, 100, 80)]] * 6
    parts = [(0, ELL, 3, 1), (0, ELL, 3, 2), (0, ELL, 3, 4), (0, ELL, 3, 6), (0, ELL, 3, 0)]
    placed, _, left_out = nest([stock], parts)
    assert left_out == 0
    for g, _, _, turn, mirrored in placed:
        assert not mirrored and (parts[g][3] == 0 or on_steps(turn, parts[g][3])), (g, turn)
    assert all(on_steps(p[3], 1) for p in nest([stock], [(0, ELL, 6, 0)], rotations=1)[0]), "1 = not turned"
    slanted = [[(0, 0), (40, 10), (35, 30), (-5, 20)]]
    assert all(on_steps(p[3], 4) for p in nest([stock], [(0, slanted, 6, 0)], rotations=4, extra=0)[0])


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
    assert nest([stock], [(0, strip, 1, 0)], rotations=4, extra=0)[2] == 1, "extra angles off: only 0, 90, 180, 270"
    assert nest([stock], [(0, strip, 1, 0)], rotations=1)[2] == 1, "one rotation: not turned"
    placed, _, left_out = nest([stock], [(0, strip, 2, 36)])
    assert left_out == 0 and all(on_steps(p[3], 36) for p in placed), "own limit of 36 steps: 40 degrees"
    placed, _, left_out = nest([stock], [(0, strip, 2, 4), (0, [rect(0, 0, 200, 100)], 2, 0)])
    assert left_out == 2 and all((p[1] < 0) == (p[0] == 0) for p in placed), "own limit of 4: left out, the others placed"
    tilt = math.radians(17)
    drawn = [[(x * math.cos(tilt) - y * math.sin(tilt), x * math.sin(tilt) + y * math.cos(tilt)) for x, y in strip[0]]]
    assert nest([stock], [(0, drawn, 2, 0)])[2] == 0
    exact = [rect(0, 0, 999.99, 40)]
    exact = [[(x * math.cos(tilt) - y * math.sin(tilt), x * math.sin(tilt) + y * math.cos(tilt)) for x, y in exact[0]]]
    assert nest([[[rect(0, 0, 1000, 50)]]], [(0, exact, 1, 0)])[2] == 0, "drawn tilted, as long as the sheet"


def test_batches():
    sheets = [[[rect(0, 0, 100, 80)]] * 2, [[rect(0, 300, 60, 60)]]]
    parts = [(0, ELL, 3, 0), (1, ELL, 2, 0), (2, ELL, 2, 0)]
    placed, used, left_out = nest(sheets, parts)
    assert left_out == 0 and all(used[s].bounds[1] == (0 if g == 0 else 300) for g, s, *_ in placed)
    assert {s for g, s, *_ in placed if g == 1}.isdisjoint({s for g, s, *_ in placed if g == 2})


def test_refuses():
    for sheets in ([[rect(0, 0, 100, 80)], [rect(200, 0, 100, 81)]], [[[(0, 0), (100, 0), (80, 80), (0, 80)]]],
                   [[rect(0, 0, 100, 80)], [rect(200, 0, 100, 80), rect(210, 10, 5, 5)]]):
        job, _, code = prepare([sheets], [(0, ELL, 1, 0)])
        assert code < 0 and b"same upright rectangle" in core.on_nest_error(job)
        core.on_nest_destroy(job)


if __name__ == "__main__":
    for name, test in list(globals().items()):
        if name.startswith("test_"):
            test()
            print("ok", name[5:])
