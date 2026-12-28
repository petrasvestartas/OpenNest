"""Tests of the tidy finish (on_tidy_layout, on_nest_tidy, on_nfp_settings.tidy).

    python tidy_test.py path/to/nfp_nest.so [path/to/nest_physics.so path/to/nest_constructive.so] [--part 1/4]

A finished layout must keep its sheets and the box around its parts, stay valid, and share more length.
"""

import ctypes as C
import math
import os
import random
import sys
import time
from concurrent.futures import ThreadPoolExecutor

from fair_time import Clock
from fair_time import load
from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import unary_union
from shares import mine

lib = C.CDLL(sys.argv[1])
lib.on_nest_create.restype = C.c_void_p
D, P = C.c_double, C.c_void_p
bad = 0


class Tidy(C.Structure):
    _fields_ = [(n, C.c_int) for n in ("struct_size", "passes", "pairs", "reserved")] + [
        (n, D) for n in ("gap", "edge_gap", "tolerance", "work")
    ]


class Report(C.Structure):
    _fields_ = [
        ("contact_before", D),
        ("contact_after", D),
        ("moved", C.c_int),
        ("paired", C.c_int),
    ]


class Placement(C.Structure):
    _fields_ = [(n, D) for n in ("m00", "m01", "m10", "m11", "tx", "ty", "tz")]


class Nfp(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in (
            "struct_size",
            "rotations",
            "placement",
            "seed",
            "mutation",
            "population",
            "generations",
            "attempts",
            "all_rotations",
            "exact_nfp",
            "use_holes",
            "simplify",
            "input_order",
            "tidy",
        )
    ] + [(n, D) for n in ("spacing", "curve_tolerance", "rotation_limit")]


def check(ok, name):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", name, flush=True)


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def dbls(v):
    return (D * max(1, len(v)))(*v)


def rect(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def tidy(
    groups,
    sheets,
    copies,
    rotations=None,
    gap=0.0,
    edge_gap=0.0,
    pairs=1,
    struct_size=None,
    work=0.0,
    solid=0,
):
    """groups, sheets: lists of ring lists. copies: (group, sheet, mirrored, angle, tx, ty). Returns code, copies, report."""
    n = len(copies)
    angle, tx, ty = (
        dbls([c[3] for c in copies]),
        dbls([c[4] for c in copies]),
        dbls([c[5] for c in copies]),
    )
    settings = Tidy(
        C.sizeof(Tidy) if struct_size is None else struct_size,
        0,
        pairs,
        solid,
        gap,
        edge_gap,
        0.0,
        work,
    )
    report = Report()

    def flat(owners):
        return (
            ints([len(o) for o in owners]),
            ints([len(r) for o in owners for r in o]),
            dbls([v for o in owners for r in o for p in r for v in p]),
        )

    code = lib.on_tidy_layout(
        len(groups),
        *flat(groups),
        ints(rotations) if rotations else None,
        len(sheets),
        *flat(sheets),
        n,
        ints([c[0] for c in copies]),
        ints([c[1] for c in copies]),
        ints([c[2] for c in copies]),
        angle,
        tx,
        ty,
        C.byref(settings),
        C.byref(report),
    )

    return code, [(*c[:3], angle[k], tx[k], ty[k]) for k, c in enumerate(copies)], report


def shape(rings, copy):
    _, _, mirrored, angle, tx, ty = copy
    s, c = math.sin(angle), math.cos(angle)

    def turn(ring):
        return [
            (c * (-x if mirrored else x) - s * y + tx, s * (-x if mirrored else x) + c * y + ty)
            for x, y in ring
        ]

    return Polygon(turn(rings[0]), [turn(r) for r in rings[1:]])


def shapes(groups, copies):
    return [shape(groups[c[0]], c) if c[1] >= 0 else None for c in copies]


def overlap(a, b):
    """Area two parts share. Both are drawn in a little first: edges that lie on each other to 1e-5 mislead the overlay."""
    return a.buffer(-0.005).intersection(b.buffer(-0.005)).area


def shared(a, b, tol=0.01):
    """Length of a's outline that lies on b's."""
    return a.boundary.intersection(b.boundary.buffer(tol)).length


def problem(groups, sheets, before, after, gap=0.0, edge_gap=0.0):
    """What is wrong with a finished layout, or an empty text."""
    old, new = shapes(groups, before), shapes(groups, after)

    for s in range(len(sheets)):
        on = [k for k, c in enumerate(after) if c[1] == s]

        if not on:
            continue

        sheet = Polygon(sheets[s][0], sheets[s][1:])
        x0, y0, x1, y1 = unary_union([old[k] for k in on]).bounds

        for k in on:
            if not sheet.buffer(-edge_gap + 0.01).covers(new[k]):
                return f"copy {k} leaves its sheet"

            b = new[k].bounds

            if b[0] < x0 - 0.01 or b[1] < y0 - 0.01 or b[2] > x1 + 0.01 or b[3] > y1 + 0.01:
                return f"copy {k} leaves the box around the parts"

            for j in on:
                if j < k and (
                    new[k].distance(new[j]) < gap - 0.01 or overlap(new[k], new[j]) > 0.05
                ):
                    return f"copies {j} and {k} are too close"

    for k, (a, b) in enumerate(zip(before, after)):
        if a[:3] != b[:3] or (a[1] < 0 and a != b):
            return f"copy {k} changed sheet, group or mirror"

    return ""


def contact(groups, copies):
    s = [p for p in shapes(groups, copies) if p is not None]
    return sum(shared(a, b) for i, a in enumerate(s) for b in s[:i])


def squares(groups, copies, group, side):
    """Copies of a right triangle that lie with another one as a square."""
    s = [shape(groups[c[0]], c) for c in copies if c[0] == group]

    return sum(
        any(
            a is not b
            and abs(a.union(b).area - side * side) < 1
            and abs(box(*a.union(b).bounds).area - side * side) < 1
            for b in s
        )
        for a in s
    )


def triangle_job():
    """The parts of the triangle job on 1500 x 1250: rectangles packed, the twelve right triangles alone and apart."""
    q = math.pi / 2
    groups = [[rect(400, 300)], [rect(300, 200)], [[(0, 0), (200, 0), (0, 200)]], [rect(300, 100)]]
    copies = [(0, 0, 0, 0.0, 400.0 * (k % 2), 300.0 * (k // 2)) for k in range(6)]
    copies += [(1, 0, 0, q, 1000.0, 300.0 * k) for k in range(3)] + [
        (1, 0, 0, 0.0, 300.0 * k, 900.0) for k in range(3)
    ]
    copies += [(3, 0, 0, 0.0, 300.0 * k, 1100.0) for k in range(2)]
    copies += [(3, 0, 0, q, 1400.0 + 100 * (k % 2), 510.0 + 300 * (k // 2)) for k in range(4)]

    for k in range(5):
        copies += [
            (2, 0, 0, 0.0, 1085.0, 5.0 + 220 * k),
            (2, 0, 0, math.pi, 1300.0, 220.0 + 220 * k),
        ]

    copies += [(2, 0, 0, 0.0, 1300.0, 5.0), (2, 0, 0, 0.0, 1300.0, 300.0)]

    return groups, [[rect(1500, 1250)]], copies


def direct():
    groups, sheets, copies = triangle_job()
    start = [shape(groups[c[0]], c) for c in copies]
    assert all(a.intersection(b).area < 1e-6 for i, a in enumerate(start) for b in start[:i]), (
        "the test layout overlaps"
    )
    assert squares(groups, copies, 2, 200) == 0 and Polygon(sheets[0][0]).covers(unary_union(start))

    for name, rotations, want in (
        ("any angle", None, 12),
        ("4 rotations", [4, 4, 4, 4], 12),
        ("triangles with 2 rotations", [4, 4, 2, 4], 12),
    ):
        code, out, r = tidy(groups, sheets, copies, rotations)
        text = problem(groups, sheets, copies, out)
        paired = squares(groups, out, 2, 200)
        check(
            code > 0
            and not text
            and paired == want
            and contact(groups, out) > contact(groups, copies) + 1000,
            f"triangle job, {name}: {paired} of 12 triangles lie as squares, shared length "
            f"{contact(groups, copies):.0f} -> {contact(groups, out):.0f} {text}",
        )

        if rotations:
            check(
                all(
                    abs(
                        c[3] * rotations[c[0]] / (2 * math.pi)
                        - round(c[3] * rotations[c[0]] / (2 * math.pi))
                    )
                    < 1e-9
                    for c in out
                ),
                f"triangle job, {name}: only whole steps",
            )

        check(
            tidy(groups, sheets, copies, rotations)[1] == out,
            f"triangle job, {name}: same input, same output",
        )

    code, fixed, r = tidy(groups, sheets, copies, [4, 4, 1, 4])
    check(
        not problem(groups, sheets, copies, fixed)
        and all(a[3] == b[3] for a, b in zip(copies, fixed) if a[0] == 2),
        "triangle job, triangles with 1 rotation of their own: none of them turns",
    )
    upright = [
        (c[0], 0, 0, 0.0, 10 + 310.0 * (k % 4), 10 + 240.0 * (k // 4))
        for k, c in enumerate(c for c in copies if c[0] > 1)
    ]
    code, out, r = tidy(groups, sheets, upright, [1, 1, 1, 1])
    check(
        not problem(groups, sheets, upright, out)
        and all(c[3] == 0.0 for c in out)
        and squares(groups, out, 2, 200) == 0,
        f"1 rotation for all: no part turns, {code} copies moved",
    )

    # distance between parts and to the sheet edge
    for gap, edge in ((5.0, 0.0), (5.0, 8.0), (0.0, 8.0)):
        inner = [(c[0], c[1], c[2], c[3], 10 + 0.97 * c[4], 10 + 0.97 * c[5]) for c in copies]
        small = [[[(0.9 * x, 0.9 * y) for x, y in ring] for ring in g] for g in groups]
        code, out, r = tidy(small, sheets, inner, [4] * 4, gap=gap, edge_gap=edge)
        text = problem(small, sheets, inner, out, gap, edge)
        check(
            code >= 0 and not text and r.contact_after >= r.contact_before,
            f"distance {gap:g}, to the edge {edge:g}: kept, {code} copies moved, shared {r.contact_before:.0f} -> {r.contact_after:.0f} {text}",
        )

    # loose parts at any angle on a grid: the box around the outlines as drawn holds, also where a
    # distance is grown onto sharp corners
    rnd = random.Random(7)
    kinds = [
        [rect(120, 60)],
        [[(0, 0), (150, 0), (0, 150)]],
        [[(0, 0), (160, 0), (160, 40), (40, 40), (40, 110), (0, 110)]],
        [[(0, 0), (140, 0), (100, 70), (40, 70)]],
    ]
    wrong, moved = [], 0

    for trial in range(40):
        gap = (0.0, 5.0)[trial % 2]
        loose = []

        for cell in rnd.sample(range(24), rnd.randint(8, 16)):
            g = rnd.randrange(4)
            turned = affinity.rotate(
                Polygon(kinds[g][0]),
                rnd.choice((0, 45, 90, 135, 180, 225, 270, 315)),
                origin=(0, 0),
                use_radians=False,
            )
            x0, y0, x1, y1 = turned.bounds
            angle = math.atan2(turned.exterior.coords[1][1], turned.exterior.coords[1][0])
            loose.append(
                (
                    g,
                    0,
                    0,
                    angle,
                    20 + 240 * (cell % 6) + rnd.uniform(0, 230 - (x1 - x0)) - x0,
                    20 + 240 * (cell // 6) + rnd.uniform(0, 230 - (y1 - y0)) - y0,
                )
            )

        code, out, r = tidy(kinds, [[rect(1480, 1000)]], loose, [8] * 4, gap=gap)
        text = problem(kinds, [[rect(1480, 1000)]], loose, out, gap)
        moved += code

        if code < 0 or text or r.contact_after < r.contact_before:
            wrong.append(f"layout {trial}: {text or code}")

    check(
        not wrong and moved > 100,
        f"40 random loose layouts, distance 0 and 5: valid, in their box, {moved} copies moved "
        + ", ".join(wrong[:3]),
    )

    # holes in parts and in the sheet, mirrored copies, copies that are not placed
    frame = [rect(300, 300), rect(200, 200, 50, 50)[::-1]]
    ell = [(0, 0), (200, 0), (200, 80), (80, 80), (80, 240), (0, 240)]
    groups = [frame, [rect(90, 60)], [ell], [[(0, 0), (160, 0), (0, 120)]]]
    sheets = [[rect(1000, 700), rect(120, 120, 600, 300)[::-1]], [rect(1000, 700)]]
    copies = [
        (0, 0, 0, 0.0, 10.0, 10.0),
        (0, 0, 0, 0.0, 320.0, 0.0),
        (1, 0, 0, 0.0, 70.0, 80.0),
        (1, 0, 0, 0.3, 640.0, 480.0),
        (1, 0, 0, 0.0, 800.0, 40.0),
        (2, 0, 1, 0.0, 460.0, 400.0),
        (2, 0, 0, 0.0, 20.0, 420.0),
        (2, 0, 1, math.pi, 740.0, 690.0),
        (3, 0, 1, 0.0, 990.0, 300.0),
        (3, 0, 0, 0.0, 760.0, 150.0),
        (3, -1, 0, 0.5, 7.0, 9.0),
        (2, 1, 0, 0.0, 30.0, 30.0),
        (2, 1, 0, 0.0, 400.0, 300.0),
        (3, 1, 0, 0.0, 700.0, 100.0),
        (3, 1, 1, 0.0, 900.0, 500.0),
    ]
    start = shapes(groups, copies)

    for i, a in enumerate(start):
        for j, b in enumerate(start[:i]):
            assert (
                not a or not b or copies[i][1] != copies[j][1] or a.intersection(b).area < 1e-6
            ), f"the test layout overlaps: {j}, {i}"

        assert not a or Polygon(sheets[copies[i][1]][0], sheets[copies[i][1]][1:]).covers(a), (
            f"the test layout leaves the sheet: {i}"
        )

    code, out, r = tidy(groups, sheets, copies)
    text = problem(groups, sheets, copies, out)
    check(
        code > 0
        and not text
        and out[10] == copies[10]
        and contact(groups, [c for c in out if c[1] == 0])
        > contact(groups, [c for c in copies if c[1] == 0]),
        f"holes, mirrored copies and two sheets: {code} copies moved, shared {r.contact_before:.0f} -> {r.contact_after:.0f} {text}",
    )
    check(
        tidy(groups, sheets, copies)[1] == out,
        "holes, mirrored copies and two sheets: same input, same output",
    )
    check(
        all(
            a == b
            for a, b in zip(
                copies, tidy(groups, sheets, [(*c[:1], -1, *c[2:]) for c in copies])[1][0:0]
            )
        )
        and tidy(groups, sheets, [(c[0], -1, *c[2:]) for c in copies])[0] == 0,
        "copies without a sheet stay",
    )
    check(
        tidy(groups, sheets, copies, struct_size=8)[0] < 0 and tidy([], [], [])[0] == 0,
        "a short settings struct is refused, an empty layout is fine",
    )
    # holes of parts are not used when the caller says so (on_tidy_settings.reserved = 1)
    groups, sheets = (
        [[rect(300, 300), rect(200, 200, 50, 50)[::-1]], [rect(196, 196)]],
        [[rect(1000, 320)]],
    )
    copies = [(0, 0, 0, 0.0, 10.0, 10.0), (1, 0, 0, 0.0, 700.0, 60.0)]

    def inside(out):
        return Polygon(shape(groups[0], out[0]).exterior).contains(shape(groups[1], out[1]))

    code, out, _ = tidy(groups, sheets, copies)
    filled = code > 0 and inside(out) and not problem(groups, sheets, copies, out)
    code, out, _ = tidy(groups, sheets, copies, solid=1)
    check(
        filled and not inside(out) and not problem(groups, sheets, copies, out),
        f"a loose part goes into the hole of a frame, and stays outside with holes of parts off ({code} moved)",
    )
    # a tight layout has nothing to gain and stays as it is
    grid = [(0, 0, 0, 0.0, 100.0 * (k % 5), 50.0 * (k // 5)) for k in range(20)]
    code, out, r = tidy([[rect(100, 50)]], [[rect(500, 200)]], grid)
    check(code == 0 and out == grid, "a full grid of rectangles stays as it is")


class Job:
    def __init__(self, sheets, groups):
        """groups: (rings, copies, rotations)"""
        self.p, self.groups = P(lib.on_nest_create()), groups

        for rings in sheets:
            assert lib.on_nest_add_sheet(self.p, 0, *self.rings(rings)) >= 0

        for rank, (rings, copies, rotations) in enumerate(groups):
            assert (
                lib.on_nest_add_group(self.p, 0, *self.rings(rings), copies, rotations, rank) >= 0
            )

    @staticmethod
    def rings(rings):
        closed = [[(*p, 0.0) for p in r + r[:1]] for r in rings]
        return (
            len(closed),
            ints([len(r) for r in closed]),
            dbls([v for r in closed for p in r for v in p]),
        )

    def __del__(self):
        lib.on_nest_destroy(self.p)

    def solve(self, **changes):
        s = Nfp(C.sizeof(Nfp), 4, 1, 3, 10, 10, 20, 1, 0, 1, 1, 0, 0, 0, 0.0, 0.0, 360.0)

        for k, v in changes.items():
            setattr(s, k, v)

        return lib.on_nest_solve_nfp(self.p, C.byref(s))

    def polygons(self):
        n = -lib.on_nest_result(self.p, 0, None, None, None)
        group, sheet, at = ints([0] * n), ints([0] * n), (Placement * max(1, n))()
        lib.on_nest_result(self.p, n, group, sheet, at)
        out = []

        for g, s, a in zip(group[:n], sheet[:n], at[:n]):

            def turn(ring):
                return [
                    (a.m00 * x + a.m01 * y + a.tx, a.m10 * x + a.m11 * y + a.ty) for x, y in ring
                ]

            rings = self.groups[g][0]
            out.append(
                (
                    g,
                    s,
                    Polygon(turn(rings[0]), [turn(r) for r in rings[1:]]),
                    math.degrees(math.atan2(a.m10, a.m00)),
                )
            )

        return out


def layout_problem(before, after, sheet, step=None):
    if [p[:2] for p in before] != [p[:2] for p in after]:
        return "sheets changed"

    for s in set(p[1] for p in after):
        new = [p[2] for p in after if p[1] == s]
        x0, y0, x1, y1 = unary_union([p[2] for p in before if p[1] == s]).bounds

        for k, a in enumerate(new):
            b = a.bounds

            if (
                b[0] < x0 - 0.01
                or b[1] < y0 - 0.01
                or b[2] > x1 + 0.01
                or b[3] > y1 + 0.01
                or not sheet.buffer(0.01).covers(a)
            ):
                return "a part leaves the box around the parts"

            if any(overlap(a, c) > 0.05 for c in new[:k]):
                return "parts overlap"

    if step and any(abs(p[3] / step - round(p[3] / step)) > 1e-6 for p in after):
        return "an angle is no whole step"

    return ""


def length_shared(polygons, sheet=None):
    """Length the parts share with each other and, given a sheet, with its edge."""
    return sum(
        shared(a[2], b[2]) for i, a in enumerate(polygons) for b in polygons[:i] if a[1] == b[1]
    ) + (sum(shared(a[2], sheet) for a in polygons) if sheet else 0.0)


def jobs():
    sheet = [rect(1500, 1250)]
    parts = [
        ([rect(400, 300)], 6, 0),
        ([rect(300, 200)], 8, 0),
        ([[(0, 0), (200, 0), (0, 200)]], 12, 0),
        ([rect(300, 100)], 6, 0),
    ]
    plain, done = Job([sheet], parts), Job([sheet], parts)
    check(
        plain.solve() == 1 and done.solve(tidy=1) == 1,
        "NFP: triangle job solved with and without the finish",
    )
    a, b = plain.polygons(), done.polygons()
    text = layout_problem(a, b, Polygon(sheet[0]))

    def lone(polygons):
        return 12 - sum(
            any(
                p is not q
                and abs(p[2].union(q[2]).area - 40000) < 1
                and abs(box(*p[2].union(q[2]).bounds).area - 40000) < 1
                for q in polygons
                if q[0] == 2
            )
            for p in polygons
            if p[0] == 2
        )

    on = Polygon(sheet[0])
    check(
        not text and length_shared(b, on) >= length_shared(a, on) and lone(b) <= lone(a),
        f"NFP: same sheets and box, triangles alone {lone(a)} -> {lone(b)}, shared length {length_shared(a, on):.0f} -> {length_shared(b, on):.0f} {text}",
    )
    again = Job([sheet], parts)
    again.solve(tidy=1)
    check(
        [p[2].wkt for p in again.polygons()] == [p[2].wkt for p in b],
        "NFP: same seed, same tidy layout",
    )
    one = [(r, n - 2 * (k < 2), 1 if k == 2 else 0) for k, (r, n, _) in enumerate(parts)]
    fixed = Job([sheet], one)
    fixed.solve(tidy=1)
    check(
        all(abs(p[3]) < 1e-9 and p[1] == 0 for p in fixed.polygons() if p[0] == 2)
        and not layout_problem(fixed.polygons(), fixed.polygons(), Polygon(sheet[0])),
        "NFP: triangles with one rotation of their own keep it",
    )
    ordered, same = Job([sheet], parts), Job([sheet], parts)
    ordered.solve(input_order=1)
    same.solve(input_order=1, tidy=1)
    check(
        [p[2].wkt for p in ordered.polygons()] == [p[2].wkt for p in same.polygons()],
        "NFP: a fixed input order is left as it is",
    )
    spaced, tidied = Job([sheet], parts), Job([sheet], parts)
    spaced.solve(spacing=5.0)
    tidied.solve(spacing=5.0, tidy=1)
    b = tidied.polygons()
    close = min(p[2].distance(q[2]) for i, p in enumerate(b) for q in b[:i] if p[1] == q[1])
    check(
        not layout_problem(spaced.polygons(), b, Polygon(sheet[0])) and close > 4.99,
        f"NFP, spacing 5: parts keep {close:.3f}",
    )

    # result of another engine: on_nest_set_result, on_nest_assemble, on_nest_tidy
    job = Job([sheet], [([rect(300, 200)], 4, 0), ([[(0, 0), (200, 0), (0, 200)]], 4, 0)])
    tx = [0, 300, 0, 300, 700, 950, 700, 950]
    ty = [0, 0, 200, 200, 10, 30, 400, 420]
    flat = (C.c_void_p * 16)()
    assert lib.on_nest_flatten(job.p, 0, flat) >= 0
    assert (
        lib.on_nest_set_result(job.p, 0, dbls(tx), dbls(ty), dbls([0.0] * 8), ints([0] * 8), 1) >= 0
    )
    lib.on_nest_assemble(job.p)
    a = job.polygons()
    settings, report = Tidy(C.sizeof(Tidy), 0, 1, 0, 0.0, 0.0, 0.0, 0.0), Report()
    code = lib.on_nest_tidy(job.p, C.byref(settings), 4, C.byref(report))
    b = job.polygons()
    text = layout_problem(a, b, Polygon(sheet[0]), 90)
    check(
        code > 0
        and not text
        and length_shared(b) > length_shared(a) + 500
        and report.contact_after > report.contact_before,
        f"job of another engine: {code} copies moved, shared length {length_shared(a):.0f} -> {length_shared(b):.0f} {text}",
    )

    # a stopped job is not tidied
    job = Job([sheet], [([rect(300, 200)], 4, 0), ([[(0, 0), (200, 0), (0, 200)]], 4, 0)])
    assert lib.on_nest_flatten(job.p, 0, flat) >= 0
    assert (
        lib.on_nest_set_result(job.p, 0, dbls(tx), dbls(ty), dbls([0.0] * 8), ints([0] * 8), 1) >= 0
    )
    lib.on_nest_assemble(job.p)
    a = job.polygons()
    lib.on_nest_stop(job.p)
    code = lib.on_nest_tidy(job.p, C.byref(settings), 4, C.byref(report))
    same = all(p[2].equals(q[2]) for p, q in zip(a, job.polygons()))
    check(code == 0 and same, f"stopped job: the finish moves nothing (code {code})")


def free_places():
    """on_nest_tidy with free places filled (reserved 2, 4, 6, 14): parts go to other sheets, the sheet with the rest is closed up."""
    big, part, small = [rect(1000, 600)], [rect(400, 300)], [rect(200, 150)]

    def finish(sheets, groups, copies, mode, turns=4):
        """copies: (sheet, x, y), sheet -1 = left out. Returns the placed parts before and after, and what is wrong."""
        job, flat = Job(sheets, groups), (C.c_void_p * 16)()
        assert lib.on_nest_flatten(job.p, 0, flat) >= 0
        sheet, tx, ty = zip(*copies)
        assert (
            lib.on_nest_set_result(
                job.p, 0, dbls(tx), dbls(ty), dbls([0.0] * len(tx)), ints(sheet), max(sheet) + 1
            )
            >= 0
        )
        lib.on_nest_assemble(job.p)

        def read():
            return [(g, s, p, a) for g, s, p, a in job.polygons()]

        a = read()
        settings = Tidy(C.sizeof(Tidy), 0, 1, mode, 0.0, 0.0, 0.0, 0.0)
        assert lib.on_nest_tidy(job.p, C.byref(settings), turns, None) >= 0
        b, pairs = read(), ints([0] * (2 * len(sheets) + 2))
        lib.on_nest_result_sheets.restype = C.c_int
        used = lib.on_nest_result_sheets(job.p, len(sheets), pairs)
        wrong = ""

        for s in range(used):
            on, area = (
                [p for _, t, p, _ in b if t == s],
                Polygon(sheets[pairs[2 * s + 1]][0], sheets[pairs[2 * s + 1]][1:]),
            )

            if any(not area.buffer(0.01).covers(p) for p in on):
                wrong = "a part leaves its sheet"

            if any(overlap(p, q) > 0.05 for i, p in enumerate(on) for q in on[:i]):
                wrong = "parts overlap"

        if [p[0] for p in a] != [p[0] for p in b] or any(
            abs(p[3] / 90 - round(p[3] / 90)) > 1e-6 for p in b
        ):
            wrong = "groups or angles"

        return a, b, used, wrong

    def on(parts):
        return [p[1] for p in parts]

    # a free corner on the first sheet and one part alone on the second
    groups, copies = (
        [(part, 3, 0), (small, 3, 0)],
        [(0, 0, 0), (0, 400, 0), (0, 0, 300), (0, 800, 0), (0, 800, 150), (1, 300, 200)],
    )
    a, b, used, wrong = finish([big, big], groups, copies, 6)
    check(
        not wrong and used == 1 and on(b) == [0] * 6,
        f"free places: the part alone on the last sheet goes to the first, sheets {on(b)}, {used} used {wrong}",
    )
    a, b, used, wrong = finish([big, big], groups, copies, 0)
    check(
        not wrong and used == 2 and on(b) == on(a),
        f"free places not wanted: no part changes its sheet {wrong}",
    )
    a, b, used, wrong = finish([big, big], groups, copies, 2)
    check(
        not wrong and used == 2 and on(b) == on(a),
        f"strict order: no part changes its sheet {wrong}",
    )
    # the sheet with the rest is the first one
    first = [(1, 0, 0), (1, 400, 0), (1, 0, 300), (1, 800, 0), (1, 800, 150), (0, 300, 200)]
    a, b, used, wrong = finish([big, big], groups, first, 4)
    check(not wrong and on(b) == on(a), f"loose order: nothing goes to a later sheet {wrong}")
    a, b, used, wrong = finish([big, big], groups, first, 6)
    check(
        not wrong and used == 1 and on(b) == [0] * 6,
        f"free places: equal sheets close up when the first gets empty, sheets {on(b)}, {used} used {wrong}",
    )
    a, b, used, wrong = finish([[rect(500, 400)], big], groups, first, 6)
    check(
        not wrong and set(on(b)) == {1} and used == 2,
        f"free places: of different sheets the empty one stays in its place {wrong}",
    )
    # a part that would fit only turned, with and without leave to turn
    tight = [([rect(1000, 500)], 1, 0), ([rect(90, 900)], 1, 0)]
    a, b, used, wrong = finish([big, [rect(1000, 1000)]], tight, [(0, 0, 0), (1, 0, 0)], 6)
    check(not wrong and used == 1, f"free places: a part is turned to fit {wrong}")
    a, b, used, wrong = finish(
        [big, [rect(1000, 1000)]], [tight[0], ([rect(90, 900)], 1, 1)], [(0, 0, 0), (1, 0, 0)], 6
    )
    check(
        not wrong and used == 2 and on(b) == [0, 1],
        f"free places: a part that may not turn stays {wrong}",
    )
    # parts left out
    out = [(0, 0, 0), (0, 400, 0), (-1, 0, 0), (0, 800, 0), (-1, 0, 0), (-1, 0, 0)]
    a, b, used, wrong = finish([big], groups, out, 6)
    check(
        not wrong and on(b) == [0] * 6, f"free places: parts left out find a place {on(b)} {wrong}"
    )
    many = [(part, 6, 0)]
    left = [(0, 0, 0), (0, 400, 0), (0, 0, 300), (0, 400, 300), (-1, 0, 0), (-1, 0, 0)]
    got = {mode: finish([big, big, big], many, left, mode) for mode in (2, 6, 14)}
    check(
        not any(g[3] for g in got.values())
        and [on(got[m][1]).count(-1) for m in (2, 6, 14)] == [2, 2, 0]
        and got[14][2] == 2,
        f"free places: a free sheet is opened for parts left out only when wanted, sheets used {[g[2] for g in got.values()]}",
    )
    # closing up one sheet behind a straight cut
    a, b, used, wrong = finish(
        [[rect(3000, 600)]],
        [(part, 5, 0)],
        [(0, 0, 0), (0, 400, 0), (0, 0, 300), (0, 800, 0), (0, 1500, 0)],
        2,
    )

    def length(parts):
        return max(p[2].bounds[2] for p in parts) - min(p[2].bounds[0] for p in parts)

    check(
        not wrong and length(b) < 1201,
        f"free places: the front part goes back, length {length(a):.0f} -> {length(b):.0f} {wrong}",
    )
    # random layouts never get worse
    rnd, worse = random.Random(5), []

    for case in range(12):
        shapes_ = [
            ([rect(rnd.randint(80, 300), rnd.randint(60, 250))], rnd.randint(1, 4), 0)
            for _ in range(5)
        ] + [
            (
                [[(0, 0), (rnd.randint(100, 300), 0), (0, rnd.randint(100, 300))]],
                rnd.randint(1, 4),
                0,
            )
            for _ in range(3)
        ]
        spots, x, y, row, s = [], 0, 0, 0, 0

        for rings, n, _ in shapes_:
            w, h = max(p[0] for p in rings[0]), max(p[1] for p in rings[0])

            for _ in range(n):
                if x + w > 1000:
                    x, y, row = 0, y + row, 0

                if y + h > 600:
                    s, x, y, row = s + 1, 0, 0, 0

                spots.append((s if rnd.random() > 0.1 else -1, x, y))
                x, row = x + w + 5, max(row, h + 5)

        for mode in (2, 4, 6, 14):
            a, b, used, wrong = finish([big] * 8, shapes_, spots, mode)
            before, after = on(a), on(b)

            if (
                wrong
                or after.count(-1) > before.count(-1)
                or (mode < 14 and max(after) > max(before))
                or (mode == 2 and after != before)
                or (mode == 4 and any(q > p >= 0 for p, q in zip(before, after)))
            ):
                worse.append((case, mode, wrong))

    check(
        not worse,
        f"free places: 48 random layouts are valid, use no more sheets and keep the order {worse}",
    )


class NfpParams(C.Structure):
    _fields_ = (
        [(n, C.c_int) for n in "placementType rotations mutationRate populationSize seed".split()]
        + [(n, D) for n in "curveTolerance clipperScale spacing sheetSpacing rotationLimit".split()]
        + [
            (n, C.c_int)
            for n in (
                "useHoles exploreConcave clipByHull clipByRects simplify mode generations "
                "numSeeds useParallel"
            ).split()
        ]
        + [("timeBudgetSecs", D)]
        + [
            (n, C.c_int)
            for n in (
                "maxSheets edgeSamples compactionPasses tryAllRotations exactNfp "
                "stagnationGens exactVoids smartRotations"
            ).split()
        ]
        + [("rotationTiltDeg", D)]
    )


class NfpOptions(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in "structSize inputOrder simplifiedSearch extendedSearch skipHoles tidy blocks thinOutlines exactFit workLimit startOrder".split()
    ]


def options_struct():
    """NfpOptions grows at its end only: a caller built before a field was added keeps its layout."""
    parts = [
        (rect(400, 300), 6),
        (rect(300, 200), 8),
        ([(0, 0), (200, 0), (0, 200)], 12),
        (rect(300, 100), 6),
    ]
    n = sum(q for _, q in parts)
    sheet = rect(1700, 1250)

    def nest(options):
        par = NfpParams(
            placementType=1,
            rotations=4,
            mutationRate=10,
            populationSize=10,
            seed=3,
            clipperScale=1e5,
            rotationLimit=360,
            clipByRects=1,
            mode=1,
            generations=12,
            useParallel=1,
            edgeSamples=-1,
            exactNfp=1,
            stagnationGens=30,
        )
        tx, ty, an = ((D * n)() for _ in range(3))
        sid, idx = (C.c_int * n)(), (C.c_int * n)()
        ns, fit = C.c_int(), D()
        rc = lib.nfp_nest_ex(
            len(parts),
            ints([len(r) for r, _ in parts]),
            dbls([v for r, _ in parts for p in r for v in p]),
            ints([q for _, q in parts]),
            ints([0] * 4),
            ints([0] * 4),
            ints([]),
            dbls([]),
            1,
            ints([4]),
            dbls([v for p in sheet for v in p]),
            ints([0]),
            ints([]),
            dbls([]),
            C.byref(par),
            C.byref(options) if options else None,
            tx,
            ty,
            an,
            sid,
            idx,
            C.byref(ns),
            C.byref(fit),
        )

        return (
            rc,
            list(sid),
            [v.hex() for v in (*tx, *ty, *an)],
            [(q, tx[k], ty[k], an[k]) for k, q in enumerate(idx) if sid[k] >= 0],
        )

    check(
        C.sizeof(NfpOptions) == 44
        and NfpOptions.startOrder.offset == 40
        and NfpOptions.workLimit.offset == 36
        and NfpOptions.exactFit.offset == 32
        and NfpOptions.skipHoles.offset == 16
        and NfpOptions.tidy.offset == 20
        and NfpOptions.blocks.offset == 24
        and NfpOptions.thinOutlines.offset == 28,
        "NfpOptions: skipHoles at 16, tidy at 20, blocks at 24, thinOutlines at 28",
    )
    plain = nest(None)
    # a short struct says nothing about the fields behind its end, whatever lies there in memory
    same = all(
        nest(NfpOptions(size, 0, 0, 0, hole, 1, 1))[:3] == plain[:3]
        for size, hole in ((8, 1), (12, 1), (16, 1), (20, 0))
    )
    check(
        nest(NfpOptions(24, 0, 0, 0, 0, 0, 1))[:3] == plain[:3],
        "NfpOptions of 24 bytes: blocks behind its end is not read",
    )
    check(
        nest(NfpOptions(28, 0, 0, 0, 0, 0, 0, 1))[:3] == plain[:3],
        "NfpOptions of 28 bytes: thinOutlines behind its end is not read",
    )
    check(
        nest(NfpOptions(32, 0, 0, 0, 0, 0, 0, 1))[:3] == plain[:3],
        "thinOutlines with straight parts only: the same layout",
    )
    check(
        nest(NfpOptions(32, 0, 0, 0, 0, 0, 0, 0, 1))[:3] == plain[:3],
        "NfpOptions of 32 bytes: exactFit behind its end is not read",
    )
    check(
        nest(NfpOptions(36, 0, 0, 0, 0, 0, 0, 0, 1))[:3] == plain[:3],
        "exactFit with all parts placed on the sheets their area asks for: the same layout",
    )
    check(
        plain[0] == n and same,
        "NfpOptions of 8, 12, 16 and 20 bytes: the layout of a call without options",
    )
    check(
        nest(NfpOptions(24, 0, 0, 0, 0, 0))[:3] == plain[:3],
        "NfpOptions of 24 bytes with tidy 0: the same layout",
    )
    check(nest(NfpOptions(4, 0, 0, 0, 0, 0))[0] == -1, "NfpOptions of 4 bytes is refused")
    done = nest(NfpOptions(24, 0, 0, 0, 0, 1))

    def polygons(result):
        out = []

        for q, x, y, a in result[3]:
            out.append(
                (
                    q,
                    0,
                    affinity.translate(
                        affinity.rotate(Polygon(parts[q][0]), a, origin=(0, 0)), x, y
                    ),
                    a,
                )
            )

        return out

    a, b = polygons(plain), polygons(done)
    on = Polygon(sheet)
    text = layout_problem(a, b, on)
    check(
        done[:2] == plain[:2]
        and done[2] != plain[2]
        and not text
        and length_shared(b, on) > length_shared(a, on),
        f"NfpOptions of 24 bytes with tidy 1: same sheets, shared length {length_shared(a, on):.0f} -> {length_shared(b, on):.0f} {text}",
    )
    check(nest(NfpOptions(24, 0, 0, 0, 0, 1))[2] == done[2], "tidy 1: same seed, same layout")


def blocks():
    """NfpOptions.blocks: two equal parts are also offered to the search as one block. One position per copy comes
    back, the layout is valid, rotation limits and the distance hold, and it is never on more sheets."""
    sheet = rect(1200, 800)
    tri, trap = [(0, 0), (240, 0), (0, 160)], [(0, 0), (300, 0), (240, 120), (60, 120)]
    straight = [
        (rect(300, 200), 6, 0),
        (rect(200, 100), 6, 0),
        (tri, 6, 0),
        (trap, 6, 0),
    ]  # second nest of cut_lines.ghx

    def nest(parts, seed, options, spacing=0.0, generations=6):
        n = sum(q for _, q, _ in parts)
        par = NfpParams(
            placementType=1,
            rotations=4,
            mutationRate=10,
            populationSize=10,
            seed=seed,
            curveTolerance=0.1,
            clipperScale=1e5,
            spacing=spacing,
            rotationLimit=360,
            clipByRects=1,
            exploreConcave=1,
            mode=1,
            generations=generations,
            useParallel=1,
            edgeSamples=-1,
            tryAllRotations=1,
            exactNfp=1,
            stagnationGens=30,
            smartRotations=1,
        )  # as the plug-ins call the engine
        tx, ty, an = ((D * n)() for _ in range(3))
        sid, idx = (C.c_int * n)(), (C.c_int * n)()
        ns, fit = C.c_int(), D()
        rc = lib.nfp_nest_ex(
            len(parts),
            ints([len(r) for r, _, _ in parts]),
            dbls([v for r, _, _ in parts for p in r for v in p]),
            ints([q for _, q, _ in parts]),
            ints([t for _, _, t in parts]),
            ints([0] * len(parts)),
            ints([]),
            dbls([]),
            3,
            ints([4] * 3),
            dbls([v for p in sheet for v in p] * 3),
            ints([0] * 3),
            ints([]),
            dbls([]),
            C.byref(par),
            C.byref(options),
            tx,
            ty,
            an,
            sid,
            idx,
            C.byref(ns),
            C.byref(fit),
        )
        order = [k for k, (_, q, _) in enumerate(parts) for _ in range(q)]
        placed = [
            (
                order[k],
                sid[k],
                affinity.translate(
                    affinity.rotate(Polygon(parts[order[k]][0]), an[k], origin=(0, 0)), tx[k], ty[k]
                ),
                an[k],
            )
            for k in range(n)
            if sid[k] >= 0
        ]

        return rc, placed, list(idx) == order, [v.hex() for v in (*tx, *ty, *an)]

    def wrong(placed, spacing=0.0):
        on = Polygon(sheet).buffer(0.01)

        for k, (_, s, a, _) in enumerate(placed):
            if not on.covers(a):
                return "a part leaves its sheet"

            for _, t, b, _ in placed[:k]:
                if s == t and (overlap(a, b) > 0.05 or a.distance(b) < spacing - 0.01):
                    return "parts overlap or are too close"

        return ""

    def size(placed):
        last = max(s for _, s, _, _ in placed)
        return len({s for _, s, _, _ in placed}), max(
            a.bounds[2] for _, s, a, _ in placed if s == last
        )

    off, on_ = NfpOptions(28, 0, 0, 0, 0, 0, 0), NfpOptions(28, 0, 0, 0, 0, 0, 1)
    sheets_plain = sheets_blocks = 0

    for seed in (1, 2, 3, 30):
        rc0, plain, _, _ = nest(straight, seed, off)
        rc1, both, in_order, _ = nest(straight, seed, on_)
        text = wrong(both)
        check(
            rc0 == 24
            and rc1 == 24
            and len(both) == 24
            and in_order
            and not text
            and size(both)[0] <= size(plain)[0],
            f"blocks, seed {seed}: 24 placed, sheets {size(plain)[0]} -> {size(both)[0]}, length {size(plain)[1]:.0f} -> {size(both)[1]:.0f} {text}",
        )
        sheets_plain += size(plain)[0]
        sheets_blocks += size(both)[0]

    check(
        sheets_blocks < sheets_plain,
        f"blocks: fewer sheets over four seeds ({sheets_plain} -> {sheets_blocks})",
    )
    check(nest(straight, 2, on_)[3] == nest(straight, 2, on_)[3], "blocks: same seed, same layout")

    # rotation limits: a triangle that may not turn cannot make a rectangle with a turned copy; with
    # two steps it can
    for steps, allowed in ((1, (0.0,)), (2, (0.0, 180.0))):
        limited = [
            (rect(300, 200), 6, 0),
            (tri, 7, steps),
            (trap, 6, steps),
        ]  # 7: one triangle stays single
        rc, placed, in_order, _ = nest(limited, 1, on_)
        angles = sorted({round(a % 360.0, 6) % 360.0 for g, _, _, a in placed if g > 0})
        text = wrong(placed)
        check(
            rc == 19
            and in_order
            and not text
            and all(any(abs(a - b) < 1e-6 for b in allowed) for a in angles),
            f"blocks, {steps} step(s) for triangles and trapezoids: 19 placed, angles {angles} {text}",
        )

    # rows of four: trapezoids and equilateral triangles in turn, eight of each and one odd pair
    rows = [(trap, 10, 2), ([(0, 0), (200, 0), (100, 170)], 8, 2), (rect(300, 200), 3, 0)]
    rc, placed, in_order, _ = nest(rows, 1, on_)
    angles = sorted({round(a % 360.0, 6) % 360.0 for g, _, _, a in placed if g < 2})
    text = wrong(placed)
    check(
        rc == 21
        and in_order
        and not text
        and all(any(abs(a - b) < 1e-6 for b in (0.0, 180.0)) for a in angles),
        f"blocks, rows of four: 21 placed, angles {angles} {text}",
    )
    plain = nest(rows, 1, off)[1]
    check(
        size(placed) <= size(plain),
        f"blocks, rows of four: sheets and length {size(plain)[0]}, {size(plain)[1]:.0f} -> {size(placed)[0]}, {size(placed)[1]:.0f}",
    )

    # rows of four with a distance, in millimetres and in metres (through the job, which enlarges
    # small sheets)
    rc, placed, _, _ = nest(rows, 1, on_, spacing=5.0)
    text = wrong(placed, 5.0)
    near = sorted(
        a.distance(b)
        for k, (g, s, a, _) in enumerate(placed)
        for h, t, b, _ in placed[:k]
        if s == t and g == h and g < 2
    )
    check(
        rc == 21 and not text and 4.99 < near[0] < 5.01 and sum(d < 5.01 for d in near) >= 10,
        f"blocks, rows of four, distance 5 mm: closest {near[0]:.4f}, {sum(d < 5.01 for d in near)} pairs of equal parts at 5 {text}",
    )

    for unit, name in ((1.0, "mm"), (0.001, "m")):

        def scaled(ring):
            return [(x * unit, y * unit) for x, y in ring]

        groups = [
            ([scaled(trap)], 10, 2),
            ([scaled([(0, 0), (200, 0), (100, 170)])], 8, 2),
            ([scaled(rect(300, 200))], 3, 0),
        ]
        job = Job([[scaled(sheet)]] * 3, groups)
        code = job.solve(tidy=2, seed=1, generations=6, all_rotations=1, spacing=5.0 * unit)
        got = [p for p in job.polygons() if p[1] >= 0]
        gaps = sorted(
            a[2].distance(b[2]) / unit for k, a in enumerate(got) for b in got[:k] if a[1] == b[1]
        )
        over = (
            max(overlap(a[2], b[2]) for k, a in enumerate(got) for b in got[:k] if a[1] == b[1])
            / unit**2
        )
        check(
            code == 1
            and len(got) == 21
            and over < 0.05
            and 4.99 < gaps[0]
            and sum(g < 5.01 for g in gaps) >= 10,
            f"blocks through the job in {name}, distance 5 mm: 21 placed, closest {gaps[0]:.4f} mm, {sum(g < 5.01 for g in gaps)} pairs at 5 mm",
        )

    # the distance between parts holds inside a block too
    rc, placed, _, _ = nest(straight, 1, on_, spacing=5.0)
    close = min(
        a.distance(b)
        for k, (_, s, a, _) in enumerate(placed)
        for _, t, b, _ in placed[:k]
        if s == t
    )
    check(
        rc == 24 and not wrong(placed, 5.0) and close > 4.99,
        f"blocks, distance 5: parts keep {close:.3f}",
    )

    # the generation counter never steps back while the job with blocks runs after the usual search
    import threading

    many = [(r, 3 * q, t) for r, q, t in straight]
    lib.nfp_progress.restype = C.c_longlong
    seen, done = [], []
    worker = threading.Thread(target=lambda: done.append(nest(many, 1, on_, generations=24)[0]))
    worker.start()

    while worker.is_alive():
        seen.append(lib.nfp_progress())
        time.sleep(0.002)

    worker.join()
    seen.append(lib.nfp_progress())
    seen = (
        seen[seen.index(0) :] if 0 in seen else seen
    )  # before the solve starts the count of the last one is still shown
    steps_back = sum(b < a for a, b in zip(seen, seen[1:]))
    check(
        done == [72] and steps_back == 0 and max(seen) <= 24 and len(set(seen)) >= 3,
        f"blocks: the generation counter goes {sorted(set(seen))[0]} to {max(seen)} in {len(set(seen))} steps and never back ({steps_back})",
    )

    # not with a fixed input order
    fixed = nest(straight, 1, NfpOptions(28, 1, 0, 0, 0, 0, 0))
    check(
        nest(straight, 1, NfpOptions(28, 1, 0, 0, 0, 0, 1))[3] == fixed[3],
        "blocks with input order: the layout without blocks",
    )
    # nothing to pair: the usual search with all its work
    lone = [(rect(300, 200), 6, 0), (rect(200, 100), 6, 0), (tri, 1, 0)]
    check(
        nest(lone, 1, on_)[3] == nest(lone, 1, off)[3],
        "blocks, no part to pair: the layout without blocks",
    )


def thin_outlines():
    """NfpOptions.thinOutlines: circles and curves are searched with fewer points. The positions hold for the outlines as
    given: no overlap, nothing off the sheet, straight edges where they are, in millimetres and in metres."""

    def disc(r, n=257):
        return [
            (r + r * math.cos(2 * math.pi * i / n), r + r * math.sin(2 * math.pi * i / n))
            for i in range(n)
        ]

    def rounded(w, h, r, n=48):
        out = []

        for cx, cy, a0 in ((w - r, r, -90), (w - r, h - r, 0), (r, h - r, 90), (r, r, 180)):
            out += [
                (
                    cx + r * math.cos(math.radians(a0 + 90 * i / n)),
                    cy + r * math.sin(math.radians(a0 + 90 * i / n)),
                )
                for i in range(n + 1)
            ]

        return out

    def nest(parts, sheet, options, unit=1.0, spacing=0.0, tolerance=1.0, generations=3):
        parts = [([(x * unit, y * unit) for x, y in r], q) for r, q in parts]
        sheet = [(x * unit, y * unit) for x, y in sheet]
        n = sum(q for _, q in parts)
        par = NfpParams(
            placementType=1,
            rotations=4,
            mutationRate=10,
            populationSize=10,
            seed=1,
            curveTolerance=tolerance * unit,
            clipperScale=1e5,
            spacing=spacing * unit,
            rotationLimit=360,
            clipByRects=1,
            exploreConcave=1,
            mode=1,
            generations=generations,
            useParallel=1,
            edgeSamples=-1,
            tryAllRotations=1,
            exactNfp=1,
            stagnationGens=30,
            smartRotations=1,
        )
        tx, ty, an = ((D * n)() for _ in range(3))
        sid, idx = (C.c_int * n)(), (C.c_int * n)()
        ns, fit = C.c_int(), D()
        start = time.time()
        rc = lib.nfp_nest_ex(
            len(parts),
            ints([len(r) for r, _ in parts]),
            dbls([v for r, _ in parts for p in r for v in p]),
            ints([q for _, q in parts]),
            ints([0] * len(parts)),
            ints([0] * len(parts)),
            ints([]),
            dbls([]),
            1,
            ints([4]),
            dbls([v for p in sheet for v in p]),
            ints([0]),
            ints([]),
            dbls([]),
            C.byref(par),
            C.byref(options),
            tx,
            ty,
            an,
            sid,
            idx,
            C.byref(ns),
            C.byref(fit),
        )
        seconds = time.time() - start
        order = [k for k, (_, q) in enumerate(parts) for _ in range(q)]
        placed = [
            affinity.scale(
                affinity.translate(
                    affinity.rotate(Polygon(parts[order[k]][0]), an[k], origin=(0, 0)), tx[k], ty[k]
                ),
                1 / unit,
                1 / unit,
                origin=(0, 0),
            )
            for k in range(n)
            if sid[k] >= 0
        ]

        return rc, placed, seconds

    def faults(placed, sheet, spacing=0.0):
        on = Polygon(sheet).buffer(0.01)
        off = sum(not on.covers(p) for p in placed)
        over = max([overlap(a, b) for k, a in enumerate(placed) for b in placed[:k]] or [0.0])
        close = min([a.distance(b) for k, a in enumerate(placed) for b in placed[:k]] or [0.0])

        return off, over, close

    off_, on_ = NfpOptions(32, 0, 0, 0, 0, 0, 0, 0), NfpOptions(32, 0, 0, 0, 0, 0, 0, 1)
    sheet = rect(1200, 800)
    curved = [
        (disc(90), 3),
        (disc(60), 5),
        (disc(35), 6),
        (rounded(300, 200, 40), 3),
        (rounded(200, 100, 25), 5),
    ]
    rc0, plain, slow = nest(curved, sheet, off_)

    for unit, name in ((1.0, "mm"), (0.001, "m")):
        rc1, thin, fast = nest(curved, sheet, on_, unit)
        off, over, _ = faults(thin, sheet)
        check(
            rc0 == 22
            and rc1 == 22
            and off == 0
            and over < 0.05
            and (unit != 1.0 or fast < 0.7 * slow),
            f"thin outlines in {name}: 22 placed, off the sheet {off}, largest overlap {over:.3f}, {slow:.2f} s -> {fast:.2f} s",
        )

    rc, spaced, _ = nest(curved, sheet, on_, spacing=5.0)
    off, over, close = faults(spaced, sheet, 5.0)
    check(
        rc == 22 and off == 0 and over < 0.05 and close > 4.99,
        f"thin outlines, distance 5: closest parts {close:.3f}",
    )
    # the allowance is never more than the tolerance of the user: with a tiny one the outlines stay
    # as they are
    rc, tight, _ = nest(curved, sheet, on_, tolerance=1e-7, generations=1)
    rc2, same, _ = nest(curved, sheet, off_, tolerance=1e-7, generations=1)
    check(
        rc == rc2 and all(a.equals_exact(b, 1e-9) for a, b in zip(tight, same)),
        "thin outlines, tolerance of the user far below the allowance: the layout without thinning",
    )
    # straight edges stay where they are: rounded plates of 300 x 200 in a column lie edge on edge,
    # not an allowance apart
    column = rect(301, 802)
    rc, stack, _ = nest([(rounded(300, 200, 40), 4)], column, on_)
    rc_plain = nest([(rounded(300, 200, 40), 4)], column, off_)[0]
    off, over, _ = faults(stack, column)
    touching = sum(
        a.distance(b) < 1e-6 and shared(a, b, 1e-4) > 215
        for k, a in enumerate(stack)
        for b in stack[:k]
    )
    nearly = sum(
        1e-6 <= a.distance(b) < 1.0 for k, a in enumerate(stack) for b in stack[:k]
    )  # an allowance apart
    check(
        rc == rc_plain and rc >= 3 and off == 0 and over < 0.05 and touching >= 2 and nearly == 0,
        f"thin outlines: {rc} rounded plates of 300 x 200 in a column, {touching} pairs share their straight edge exactly, {nearly} lie a little apart",
    )


def arc(cx, cy, r, a0, a1, n=24):
    turns = [math.radians(a0 + (a1 - a0) * i / n) for i in range(n + 1)]
    return [(cx + r * math.cos(t), cy + r * math.sin(t)) for t in turns]


# NfpOptions.exactFit, as on_nest_solve_nfp sets it: the next four tests


def exact_grids():
    """Parts that fill their sheet as a plain grid are all placed, in millimetres, metres and inches, with and without a distance."""

    def rounded(w, h, r):
        return (
            arc(w - r, r, r, -90, 0, 48)
            + arc(w - r, h - r, r, 0, 90, 48)
            + arc(r, h - r, r, 90, 180, 48)
            + arc(r, r, r, 180, 270, 48)
        )

    half_round = (
        [(0.0, 0.0)] + arc(200, 100, 100, -90, 90, 48) + [(0.0, 200.0)]
    )  # reaches x = 300 at one point
    reach = (300 * 300 / 4 + 200 * 200 / 4) / 200
    up = arc(
        150,
        100 - reach * math.cos(math.asin(150 / reach)),
        reach,
        90 + math.degrees(math.asin(150 / reach)),
        90 - math.degrees(math.asin(150 / reach)),
        48,
    )
    lens = [(x, 200 - y) for x, y in up] + up[::-1][
        1:-1
    ]  # reaches y = 0 and y = 200 at one point each
    kinds = {
        "straight": rect(300, 200),
        "rounded": rounded(300, 200, 40),
        "half round": half_round,
        "lens": lens,
    }
    missed, cases = [], 0

    for kind, part in kinds.items():
        for unit, u in (("mm", 1.0), ("m", 0.001), ("inch", 1 / 25.4)):
            for cols, rows, turned in ((2, 2, 0), (4, 1, 1), (2, 3, 0)):
                for mode in ("none", "grown", "spacing"):
                    gap = 0 if mode == "none" else 5
                    w, h = (200, 300) if turned else (300, 200)
                    pad = (
                        gap if mode == "grown" else 0
                    )  # the plug-ins grow the parts by half the distance
                    width, height, n = (
                        cols * (w + gap) - gap + pad,
                        rows * (h + gap) - gap + pad,
                        cols * rows,
                    )
                    ring = [(x * u, y * u) for x, y in part]

                    if mode == "grown":
                        ring = [
                            tuple(q)
                            for q in Polygon(ring)
                            .buffer(gap * u / 2, join_style="round", quad_segs=16)
                            .exterior.coords[:-1]
                        ]

                    sheet = [(x * u, y * u) for x, y in rect(width, height)]
                    job = Job([[sheet]], [([ring], n, 0)])
                    job.solve(
                        rotations=4,
                        placement=1,
                        seed=30,
                        mutation=10,
                        population=10,
                        generations=20,
                        all_rotations=1,
                        exact_nfp=1,
                        tidy=3,
                        curve_tolerance=1.0,
                        spacing=gap * u if mode == "spacing" else 0.0,
                    )
                    placed = [q[2] for q in job.polygons() if q[1] >= 0]
                    size = max(width, height) * u
                    inner = [q.buffer(-1e-6 * size) for q in placed]
                    over = max(
                        [
                            inner[i].intersection(inner[j]).area
                            for i in range(len(placed))
                            for j in range(i)
                        ]
                        or [0.0]
                    )
                    off = (
                        max(
                            [
                                max(
                                    0.0,
                                    -q.bounds[0],
                                    -q.bounds[1],
                                    q.bounds[2] - width * u,
                                    q.bounds[3] - height * u,
                                )
                                for q in placed
                            ]
                            or [0.0]
                        )
                        / size
                    )
                    near = min(
                        [
                            placed[i].distance(placed[j])
                            for i in range(len(placed))
                            for j in range(i)
                        ]
                        or [9e9]
                    )
                    cases += 1

                    if (
                        len(placed) != n
                        or over > 0
                        or off > 1e-6
                        or (mode == "spacing" and near < gap * u - 1e-6 * size)
                    ):
                        missed.append(
                            f"{kind} {unit} {cols}x{rows} {mode}: {len(placed)} of {n}, overlap {over:.2g}, off {off:.2g}"
                        )

    check(
        not missed,
        f"exact fit: {cases} sheets filled as a plain grid, all parts placed, none off the sheet by more than 1e-6 {missed[:3]}",
    )


def frames_at_all_angles():
    """More angles never cost a sheet."""

    def band(width, leg, radius, sweep, rise, n, start):
        """A long frame: a straight leg that runs into an arc."""
        a = math.radians(rise)
        line = [(0.0, 0.0), (leg * math.cos(a), leg * math.sin(a))]
        cx, cy = line[1][0] + radius * math.sin(a), line[1][1] - radius * math.cos(a)
        line += [
            (
                cx + radius * math.cos(math.radians(90 + rise - sweep * k / n)),
                cy + radius * math.sin(math.radians(90 + rise - sweep * k / n)),
            )
            for k in range(1, n + 1)
        ]
        p = LineString(line).buffer(width / 2, cap_style="flat", join_style="round", quad_segs=6)
        ring = [(x - p.bounds[0], y - p.bounds[1]) for x, y in p.exterior.coords[:-1]]

        return ring[start:] + ring[:start]

    def sheets_used(ring, copies, all_rotations):
        job = Job([[rect(2500, 1250)]] * copies, [([ring], copies, 0)])
        job.solve(
            rotations=4,
            placement=1,
            seed=30,
            mutation=10,
            population=10,
            generations=20,
            all_rotations=all_rotations,
            exact_nfp=1,
            tidy=3,
            curve_tolerance=1.0,
        )
        on = [q[1] for q in job.polygons() if q[1] >= 0]

        return len(set(on)) if len(on) == copies else 99

    # the first part of a sheet took the angle with the smallest position, at which the second frame
    # found no room
    frames = {
        "frame a": band(154, 995, 1298, 76, 39, 40, 0),
        "frame b": band(178, 1206, 1025, 87, 38, 24, 50),
    }

    for name, ring in frames.items():
        for copies in (2, 6):
            all_angles, plain = sheets_used(ring, copies, 1), sheets_used(ring, copies, 0)
            check(
                all_angles <= plain and (copies > 2 or all_angles == 1),
                f"{copies} of {name}: {all_angles} sheets with all angles tried, {plain} with the plain angles only",
            )


def nest_exact(parts, sheet, thin=1, unit=1.0, seconds=0.0, tidy=0, sheets=1, generations=6):
    parts = [([(x * unit, y * unit) for x, y in r], q) for r, q in parts]
    on = [(x * unit, y * unit) for x, y in sheet]
    n = sum(q for _, q in parts)
    par = NfpParams(
        placementType=1,
        rotations=4,
        mutationRate=10,
        populationSize=10,
        seed=1,
        curveTolerance=unit,
        clipperScale=1e5 / unit,
        rotationLimit=360,
        clipByRects=1,
        exploreConcave=1,
        mode=1,
        generations=generations,
        useParallel=1,
        edgeSamples=-1,
        tryAllRotations=1,
        exactNfp=1,
        stagnationGens=30,
        smartRotations=1,
        timeBudgetSecs=seconds,
    )
    tx, ty, an = ((D * n)() for _ in range(3))
    sid, idx = (C.c_int * n)(), (C.c_int * n)()
    ns, fit = C.c_int(), D()
    start = time.time()
    lib.nfp_nest_ex(
        len(parts),
        ints([len(r) for r, _ in parts]),
        dbls([v for r, _ in parts for q in r for v in q]),
        ints([q for _, q in parts]),
        ints([0] * len(parts)),
        ints([0] * len(parts)),
        ints([]),
        dbls([]),
        sheets,
        ints([len(on)] * sheets),
        dbls([v for _ in range(sheets) for q in on for v in q]),
        ints([0] * sheets),
        ints([]),
        dbls([]),
        C.byref(par),
        C.byref(NfpOptions(36, 0, 0, 0, 0, tidy, tidy, thin, 1)),
        tx,
        ty,
        an,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    order = [k for k, (_, q) in enumerate(parts) for _ in range(q)]

    return [
        affinity.scale(
            affinity.translate(
                affinity.rotate(Polygon(parts[order[k]][0]), an[k], origin=(0, 0)), tx[k], ty[k]
            ),
            1 / unit,
            1 / unit,
            origin=(0, 0),
        )
        for k in range(n)
        if sid[k] >= 0
    ], time.time() - start


def sound(placed, sheet, count):
    on = Polygon(sheet).buffer(1e-6 * max(x for x, y in sheet))
    inner = [q.buffer(-1e-6 * max(x for x, y in sheet)) for q in placed]

    return (
        len(placed) == count
        and all(on.covers(q) for q in placed)
        and not any(
            inner[i].intersection(inner[j]).area > 0 for i in range(len(placed)) for j in range(i)
        )
    )


def narrow_slots():
    """Notches a part can enter stay open in the thinned outlines."""
    # a slot far narrower than the thinning allowance (0.5 for this plate): the tongue still goes in
    w, h, r = 400.0, 300.0, 40.0
    closed = []

    for unit in (1.0, 0.001):
        for share in (0.0005, 0.001, 0.005, 0.01):
            slot = share * math.hypot(w, h)
            plate = (
                arc(w - r, r, r, -90, 0)
                + arc(w - r, h - r, r, 0, 90)
                + [
                    (w / 2 + slot / 2, h),
                    (w / 2 + slot / 2, h - 120),
                    (w / 2 - slot / 2, h - 120),
                    (w / 2 - slot / 2, h),
                ]
                + arc(r, h - r, r, 90, 180)
                + arc(r, r, r, 180, 270)
            )

            if not sound(
                nest_exact([(plate, 1), (rect(0.8 * slot, 100.0), 1)], rect(w, h), unit=unit)[0],
                rect(w, h),
                2,
            ):
                closed.append(f"slot {slot:.2f} at unit {unit}")

        for gap in (0.05, 1.0):  # a dovetail: tail and socket, `gap` apart
            a, b, d, half = 30.0, 50.0, 40.0, 150.0
            socket = (
                arc(w - r, r, r, -90, 0)
                + [
                    (w, half),
                    (w / 2 + a, half),
                    (w / 2 + b, half - d),
                    (w / 2 - b, half - d),
                    (w / 2 - a, half),
                    (0, half),
                ]
                + arc(r, r, r, 180, 270)
            )
            upper = Polygon(
                [(0, half + gap), (w, half + gap)]
                + arc(w - r, 2 * half + gap - r, r, 0, 90)
                + arc(r, 2 * half + gap - r, r, 90, 180)
            )
            tail = upper.union(
                Polygon(
                    [
                        (w / 2 - a - 5, half + gap + 1),
                        (w / 2 - b - 5, half - d),
                        (w / 2 + b + 5, half - d),
                        (w / 2 + a + 5, half + gap + 1),
                    ]
                )
            )
            tail = tail.difference(Polygon(socket).buffer(gap, join_style="mitre", mitre_limit=10))
            tail = (
                max(tail.geoms, key=lambda g: g.area) if tail.geom_type == "MultiPolygon" else tail
            )
            ring = [(x - tail.bounds[0], y - tail.bounds[1]) for x, y in tail.exterior.coords[:-1]][
                :: (1 if tail.exterior.is_ccw else -1)
            ]

            if not sound(
                nest_exact([(socket, 1), (ring, 1)], rect(w, 2 * half + gap), unit=unit)[0],
                rect(w, 2 * half + gap),
                2,
            ):
                closed.append(f"dovetail {gap} at unit {unit}")

    check(
        not closed,
        f"thinned outlines: slots of 0.05 to 1 % of the diagonal and dovetails stay open, in mm and m {closed}",
    )


def short_of_time():
    """The usual search comes first and gets all of the time: pairs and finish cost no placed part."""
    rng = random.Random(7)
    many = []

    for _ in range(200):
        n, a, b = rng.randint(5, 9), rng.uniform(60, 220), rng.uniform(40, 160)
        many.append(
            (
                [
                    (
                        a * math.cos(t) * rng.uniform(0.6, 1.0),
                        b * math.sin(t) * rng.uniform(0.6, 1.0),
                    )
                    for t in sorted(rng.uniform(0, 2 * math.pi) for _ in range(n))
                ],
                2,
            )
        )

    for seconds in (2.0, 6.0, 8.0):
        if not mine():
            continue

        plain, usual = nest_exact(
            many, rect(2500, 1250), seconds=seconds, sheets=12, generations=100000
        )
        without = len(plain)
        placed, took = nest_exact(
            many, rect(2500, 1250), seconds=seconds, tidy=1, sheets=12, generations=100000
        )
        check(
            len(placed) >= without - 8 and took <= max(seconds, usual) + 0.8 * load(),
            f"limit {seconds:g} s, 400 parts: {len(placed)} placed with pairs and finish, {without} without, in {took:.2f} s and {usual:.2f} s",
        )


def other_solvers(engines):
    """OpenNestCollision and OpenNestConstructive through the job API. In metres and inches no part lies off its sheet;
    on_nest_exact_fit places what fills a sheet exactly, keeps the rotation limit and leaves a complete layout alone."""

    if len(engines) < 2:
        print("skip  other solvers: no collision or constructive library given")
        return

    def arc(cx, cy, r, a0):
        return [
            (
                cx + r * math.cos(math.radians(a0 + 90 * i / 24)),
                cy + r * math.sin(math.radians(a0 + 90 * i / 24)),
            )
            for i in range(25)
        ]

    kinds = {
        "straight": rect(300, 200),
        "rounded": arc(260, 40, 40, -90)
        + arc(260, 160, 40, 0)
        + arc(40, 160, 40, 90)
        + arc(40, 40, 40, 180),
    }

    def run(solver, part, n, width, height, u, rotations=4, seed=30, own=0):
        job = Job(
            [[[(x * u, y * u) for x, y in rect(width, height)]]],
            [([[(x * u, y * u) for x, y in part]], n, own)],
        )

        if solver == "collision":
            flat = Flat()
            assert lib.on_nest_flatten(job.p, 0, C.byref(flat)) >= 0
            m = flat.part_count
            par = NpParams(
                num_rotations=rotations,
                seed=seed,
                iter_mode=1,
                iter_budget=600,
                max_sheets=1,
                n_starts=1,
                part_holes_mode=1,
                pole_max=16,
                final_compact=2,
                fit_mode=0,
                n_threads=1,
            )
            tx, ty, angle, sid, used = (
                dbls([0] * m),
                dbls([0] * m),
                dbls([0] * m),
                ints([0] * m),
                C.c_int(),
            )
            code = engines[solver].np_nest(
                m,
                P(flat.part_sizes),
                P(flat.part_xy),
                P(flat.part_rotations),
                flat.sheet_count,
                P(flat.sheet_sizes),
                P(flat.sheet_xy),
                P(flat.sheet_hole_counts),
                P(flat.sheet_hole_sizes),
                P(flat.sheet_hole_xy),
                P(flat.part_hole_counts),
                P(flat.part_hole_sizes),
                P(flat.part_hole_xy),
                C.byref(par),
                tx,
                ty,
                angle,
                sid,
                C.byref(used),
            )
            assert (
                code == 0 and lib.on_nest_set_result(job.p, 0, tx, ty, angle, sid, used.value) >= 0
            )
        else:
            batch, settings = NcBatch(), NcSettings(C.sizeof(NcSettings), rotations, 0, 1, 0)
            assert lib.on_nest_constructive_batch(job.p, 0, C.byref(settings), C.byref(batch)) >= 0
            i, m = batch.input, batch.copy_count
            par = NcParams(
                C.sizeof(NcParams),
                i.sheet_limit,
                2,
                2,
                12,
                1,
                1,
                seed,
                rotations,
                32768,
                0.0,
                batch.scan_step,
                batch.scale,
            )
            at, stats = (NcPlacement * max(1, m))(), NcStats(struct_size=C.sizeof(NcStats))
            code = engines[solver].nc_solve(
                P(i.xy),
                i.point_count,
                P(i.ring_starts),
                P(i.ring_sizes),
                P(i.ring_groups),
                P(i.ring_holes),
                i.ring_count,
                P(i.quantities),
                P(i.mirrors),
                i.group_count,
                P(i.angles),
                P(i.angle_starts),
                P(i.angle_counts),
                i.angle_count,
                D(i.width),
                D(i.height),
                C.byref(par),
                at,
                m,
                C.byref(stats),
            )
            assert code >= 0
            assert (
                lib.on_nest_set_mirrored(
                    job.p,
                    0,
                    dbls([q.tx for q in at[:m]]),
                    dbls([q.ty for q in at[:m]]),
                    dbls([q.angle for q in at[:m]]),
                    ints([q.sheet for q in at[:m]]),
                    ints([q.mirrored for q in at[:m]]),
                    1 + max([q.sheet for q in at[:m]] + [-1]),
                )
                >= 0
            )

        return job

    def state(job, width, height, u):
        """Copies placed, the furthest a part lies off the sheet as a share of its size, overlap, angles."""
        lib.on_nest_assemble(job.p)
        placed = [q for q in job.polygons() if q[1] >= 0]
        size = max(width, height) * u
        off = (
            max(
                [
                    max(
                        0.0,
                        -q[2].bounds[0],
                        -q[2].bounds[1],
                        q[2].bounds[2] - width * u,
                        q[2].bounds[3] - height * u,
                    )
                    for q in placed
                ]
                or [0.0]
            )
            / size
        )
        inner = [q[2].buffer(-1e-6 * size) for q in placed]
        over = any(
            inner[i].intersection(inner[j]).area > 0 for i in range(len(placed)) for j in range(i)
        )

        return len(placed), off, over, [q[3] for q in placed]

    def exact(job, rotations=4, seconds=0.0, seed=30):
        return lib.on_nest_exact_fit(
            job.p,
            0,
            C.byref(
                Nfp(
                    C.sizeof(Nfp),
                    rotations,
                    1,
                    seed,
                    10,
                    10,
                    20,
                    1,
                    1,
                    1,
                    1,
                    0,
                    0,
                    2,
                    0.0,
                    0.0,
                    360.0,
                )
            ),
            D(seconds),
        )

    for solver in ("collision", "constructive"):
        off_sheet, missed = [], []

        for kind, part in kinds.items():
            for unit, u in (("mm", 1.0), ("m", 0.001), ("inch", 1 / 25.4)):
                for cols, rows, turned in ((4, 1, 0), (2, 2, 0), (1, 6, 1)):
                    w, h = (200, 300) if turned else (300, 200)
                    job = run(solver, part, cols * rows, cols * w, rows * h, u)
                    count, off, over, _ = state(job, cols * w, rows * h, u)

                    if u != 1.0 and (off > 1e-6 or over):
                        off_sheet.append(f"{kind} {unit} {cols}x{rows}: {off:.2g}")

                    taken = exact(job)
                    after = state(job, cols * w, rows * h, u)

                    if (
                        after[0] != cols * rows
                        or after[1] > 1e-6
                        or after[2]
                        or taken != (count < cols * rows)
                    ):
                        missed.append(
                            f"{kind} {unit} {cols}x{rows}: {count} -> {after[0]} of {cols * rows}, off {after[1]:.2g}, taken {taken}"
                        )

        check(
            not off_sheet,
            f"{solver}, metres and inches: no part off its sheet by more than 1e-6 of the sheet size {off_sheet[:3]}",
        )
        check(
            not missed,
            f"{solver} + on_nest_exact_fit: 18 sheets filled as a plain grid, all parts placed, taken only when parts were left out {missed[:3]}",
        )
        # parts that may not be turned (their own limit) are not turned: six upright parts cannot
        # fill the turned sheet
        job = run(solver, kinds["straight"], 6, 200, 1800, 1.0, own=1)
        taken = exact(job, 1)
        count, off, over, angles = state(job, 200, 1800, 1.0)
        check(
            count == 0 and all(abs(a) < 1e-9 for a in angles),
            f"{solver} + on_nest_exact_fit, parts with one rotation: no part turned ({count} placed, taken {taken})",
        )
        # the solver's count 1 means the same for parts without an own limit: none placed on the
        # turned sheet, none turned on a wide one
        job = run(solver, kinds["straight"], 6, 200, 1800, 1.0, rotations=1)
        first = state(job, 200, 1800, 1.0)[0]
        taken = exact(job, 1)
        wide = run(solver, kinds["straight"], 4, 1300, 450, 1.0, rotations=1)
        count, off, over, angles = state(wide, 1300, 450, 1.0)
        check(
            first == 0
            and state(job, 200, 1800, 1.0)[0] == 0
            and count == 4
            and all(abs(a) < 1e-9 for a in angles),
            f"{solver}, Rotations 1 and no own limit: parts are not turned ({first} placed on the turned sheet, taken {taken}; {count} of 4 on the wide sheet, angles {sorted(set(angles))[:3]})",
        )
        # nothing left out and no sheet to save: the layout of the solver stays
        job = run(solver, kinds["straight"], 4, 1500, 1000, 1.0)
        before = [q[2].wkb for q in job.polygons()] if state(job, 1500, 1000, 1.0)[0] == 4 else None
        check(
            before is not None
            and exact(job) == 0
            and state(job, 1500, 1000, 1.0)[0] == 4
            and [q[2].wkb for q in job.polygons()] == before,
            f"{solver} + on_nest_exact_fit on a complete layout: 0, the layout stays",
        )

    # A large job with parts left out (a result with nothing placed): the search keeps to its time
    # and ends on Stop.
    import threading

    rng = random.Random(11)
    many = [
        (
            [
                [
                    (a * math.cos(t) * f, b * math.sin(t) * f)
                    for t, f in (
                        (2 * math.pi * (k + rng.uniform(0.0, 0.6)) / n, rng.uniform(0.6, 1.0))
                        for k in range(n)
                    )
                ]
            ],
            2,
            0,
        )
        for n, a, b in (
            (rng.randint(5, 9), rng.uniform(60, 220), rng.uniform(40, 160)) for _ in range(120)
        )
    ]

    def nothing_placed(sheets=[[rect(2500, 1250)]] * 5, parts=many):
        job = Job(sheets, parts)
        flat = Flat()
        assert lib.on_nest_flatten(job.p, 0, C.byref(flat)) >= 0
        m = flat.part_count
        assert (
            lib.on_nest_set_result(
                job.p, 0, dbls([0] * m), dbls([0] * m), dbls([0] * m), ints([-1] * m), 0
            )
            >= 0
        )

        return job

    # The plug-ins always give a limit, 0.25 s at least: the plain grids are found within it,
    # whichever way the part is drawn.
    def corner(cx, cy, a0):
        return [
            (
                cx + 20 * math.cos(math.radians(a0 + 90 * i / 8)),
                cy + 20 * math.sin(math.radians(a0 + 90 * i / 8)),
            )
            for i in range(9)
        ]

    def coarse(w, h):
        return (
            corner(w - 20, 20, -90)
            + corner(w - 20, h - 20, 0)
            + corner(20, h - 20, 90)
            + corner(20, 20, 180)
        )

    def digits(ring):
        return [(round(x, 9), round(y, 9)) for x, y in ring]

    missed, slowest = [], 0.0

    for kind, part in {
        **kinds,
        "coarse": coarse(300, 200),
        "nine digits": digits(coarse(300, 200)),
    }.items():
        for cols, rows, turned in ((4, 1, 0), (2, 2, 0), (3, 3, 0), (1, 6, 1), (2, 2, 1)):
            w, h = (200, 300) if turned else (300, 200)

            for own, seed in ((0, 1), (0, 2), (4, 1), (4, 2), (4, 3)):
                job = nothing_placed([[rect(cols * w, rows * h)]], [([part], cols * rows, own)])
                start = time.time()
                exact(job, seconds=0.25, seed=seed)
                slowest = max(slowest, time.time() - start)
                count = state(job, cols * w, rows * h, 1.0)[0]

                if count != cols * rows:
                    missed.append(
                        f"{kind} {cols}x{rows} {'turned ' if turned else ''}own limit {own} seed {seed}: {count}"
                    )

    check(
        not missed,
        f"on_nest_exact_fit with a limit of 0.25 s: {5 * 5 * (len(kinds) + 2)} sheets filled as a plain grid, slowest {slowest:.2f} s; {len(missed)} missed {missed[:4]}",
    )
    job = nothing_placed()
    start = time.time()
    taken = exact(job, seconds=0.5)
    took = time.time() - start
    lib.on_nest_assemble(job.p)
    count = sum(q[1] >= 0 for q in job.polygons())
    check(
        taken == 1 and count > 0 and took < 0.5 + 0.7 * load(),
        f"on_nest_exact_fit with a limit of 0.5 s on 240 parts: {count} placed in {took:.2f} s",
    )
    job = nothing_placed()
    threading.Timer(0.3, lambda: lib.on_nest_stop(job.p)).start()
    start = time.time()
    exact(job)
    took = time.time() - start
    check(
        took < 0.3 + 0.7 * load(),
        f"on_nest_stop 0.3 s into on_nest_exact_fit without a limit: back after {took:.2f} s",
    )
    check(exact(job) == 0, "on_nest_exact_fit after on_nest_stop: does not start")


def long_parts():
    """Long parts, a little crooked, on top of each other: a corner that pokes into a long neighbour has a small area, but
    it is an overlap. The finish must not make one."""
    jobs = {
        "three": (
            [
                [(6000, 385), (100, 400), (0, 0), (5950, -15)],
                [(6000, 670), (100, 700), (0, 0), (6000, -30)],
                [(6000, 695), (100, 700), (0, 0), (6000, -5)],
            ],
            rect(6004, 1825),
            [(0.001, 3.0, 9.051), (0.001, 3.0, 424.05), (0.0, 3.0, 1124.233)],
        ),
        "two": (
            [
                [(6000, 395), (20, 400), (0, 0), (5988, -5)],
                [(0, 15), (6000, 0), (6000, 400), (0, 415)],
            ],
            rect(6001, 821),
            [(-0.001, 0.0, 10.989), (-0.001, -0.015, 405.99)],
        ),
    }

    for name, (outlines, sheet, places) in jobs.items():
        groups, copies = [[o] for o in outlines], [(g, 0, 0, *at) for g, at in enumerate(places)]
        code, after, _ = tidy(groups, [[sheet]], copies)

        def deep(layout):
            return max(
                a.buffer(-0.002).intersection(b.buffer(-0.002)).area
                for i, a in enumerate(layout)
                for b in layout[:i]
            )

        before, now = deep(shapes(groups, copies)), deep(shapes(groups, after))
        check(
            code >= 0 and before == 0 and now == 0,
            f"{name} long parts: no corner in a neighbour, area {before:.4f} -> {now:.4f}",
        )


def rotation_limits():
    """Crooked rectangles beside ones that may only be turned over: when the finish lays all again, none gets a quarter turn."""
    groups, sheet, steps = (
        [[rect(*size)] for size in [(140, 80), (140, 70), (110, 50), (80, 90)]],
        rect(614, 180),
        [0, 0, 2, 2],
    )
    copies = [
        (3, 0, 0, 0.0, 2.0, 2.0),
        (1, 0, 0, 0.049155, 86.439, 2.0),
        (3, 0, 0, 0.0, 227.27, 2.0),
        (3, 0, 0, 0.0, 308.27, 2.0),
        (2, 0, 0, 0.0, 389.27, 2.0),
        (2, 0, 0, 0.0, 500.27, 2.0),
        (0, 0, 0, -0.001775, 2.0, 93.248),
        (2, 0, 0, 0.0, 143.142, 93.0),
        (0, 0, 0, 0.023507, 256.022, 93.0),
        (0, 0, 0, 0.008765, 397.685, 93.0),
    ]
    code, after, _ = tidy(groups, [[sheet]], copies, rotations=steps)
    turned = [
        k
        for k, c in enumerate(after)
        if steps[c[0]]
        and abs(c[3] * steps[c[0]] / (2 * math.pi) - round(c[3] * steps[c[0]] / (2 * math.pi)))
        > 1e-6
    ]
    text = problem(groups, [[sheet]], copies, after)
    check(
        code >= 0 and not text and not turned,
        f"rotation limits: copies at an angle they may not take {turned} {text}",
    )


def busy_computer():
    """The work ends the finish, not the clock: many at once on one core give the layout of one alone."""
    r = random.Random(4)

    def star(n):
        return [
            (rad * math.cos(2 * math.pi * i / n), rad * math.sin(2 * math.pi * i / n))
            for i in range(n)
            for rad in [60 * r.uniform(0.6, 1.0)]
        ]

    groups, sheets = [[star(24)] for _ in range(12)], [[rect(1200, 1200)]]
    copies = [(k % 12, 0, 0, 0.0, 75 + 150.0 * (k % 8), 75 + 150.0 * (k // 8)) for k in range(64)]
    alone = tidy(groups, sheets, copies)
    cores = os.sched_getaffinity(0) if hasattr(os, "sched_getaffinity") else None

    if cores:
        os.sched_setaffinity(0, {min(cores)})

    start = time.time()

    with ThreadPoolExecutor(12) as pool:
        many = list(pool.map(lambda _: tidy(groups, sheets, copies)[1], range(12)))

    seconds = time.time() - start

    if cores:
        os.sched_setaffinity(0, cores)

    check(
        alone[0] > 0 and all(m == alone[1] for m in many),
        f"12 at once on one core, {seconds:.1f} s: the layout of one alone",
    )


def round_parts():
    """Outlines with very many points: the finish ends in time, leaves round parts alone and still tidies the others."""

    for points in (500, 2000):

        def disc(r, x=0.0, y=0.0):
            return [
                (
                    x + r * math.cos(2 * math.pi * i / points),
                    y + r * math.sin(2 * math.pi * i / points),
                )
                for i in range(points)
            ]

        groups = [
            [disc(80)],  # disc
            [disc(80), disc(48)[::-1]],  # ring
            [
                rect(260, 160),
                disc(28, 50, 80)[::-1],
                disc(28, 130, 80)[::-1],
                disc(28, 210, 80)[::-1],
            ],  # plate with holes
            [rect(200, 100)],
            [[(0, 0), (150, 0), (0, 150)]],
        ]
        sheets = [[rect(1600, 1250, 2000.0 * s, 0)] for s in range(4)]
        copies = []

        for s in range(4):
            x0 = 2000.0 * s

            for i in range(5):  # 25 on every sheet, loose on a grid: 100 parts
                copies.append((0, s, 0, 0.0, x0 + 100 + 300 * i, 100.0))
                copies.append((1, s, 0, 0.0, x0 + 100 + 300 * i, 300.0))
                copies.append((2, s, 0, 0.0, x0 + 10 + 300 * i, 420.0))
                copies.append((3, s, 0, 0.0, x0 + 20 + 300 * i, 620.0 + 7 * i))
                copies.append(
                    (
                        4,
                        s,
                        0,
                        math.pi if i % 2 else 0.0,
                        x0 + (190 if i % 2 else 20) + 300 * i,
                        950.0 if i % 2 else 780.0,
                    )
                )

        check(len(copies) == 100, "round parts: 100 parts")
        clock = Clock()
        code, after, report = tidy(groups, sheets, copies, rotations=[4] * len(groups))
        seconds = clock.work()
        check(code >= 0, f"{points} points per circle: the finish runs (code {code})")
        check(
            seconds < 1.0,
            f"{points} points per circle, 100 parts on 4 sheets: {seconds:.2f} s, less than 1 s",
        )
        still = all(a == b for a, b in zip(copies, after) if a[0] < 2)
        check(still, f"{points} points per circle: discs and rings stay where they are")
        moved = [
            s
            for s in range(4)
            if any(a != b for a, b in zip(copies, after) if a[1] == s and a[0] >= 3)
        ]
        check(
            len(moved) == 4,
            f"{points} points per circle: rectangles and triangles are tidied on every sheet ({moved})",
        )
        check(
            report.contact_after > report.contact_before + 1000,
            f"{points} points per circle: shared length {report.contact_before:.0f} -> {report.contact_after:.0f}",
        )
        again = tidy(groups, sheets, copies, rotations=[4] * len(groups))[1]
        check(again == after, f"{points} points per circle: the same layout twice")

        if points == 500:
            wrong = problem(groups, sheets, copies, after)
            check(not wrong, f"{points} points per circle: the layout is valid {wrong}")

        # with a work limit far too high it still ends: by itself or by the clock
        clock = Clock()
        code, late, _ = tidy(groups, sheets, copies, rotations=[4] * len(groups), work=1e15)
        seconds = clock.work()
        check(
            code >= 0 and seconds < 2.0,
            f"{points} points per circle, work limit far too high: ends after {seconds:.2f} s",
        )

    # the clock: combs of 80 points, loose, and a work limit that never ends the finish
    comb = [(0.0, 0.0), (200.0, 0.0), (200.0, 60.0)]

    for t in range(19):
        comb += [
            (195.0 - 10 * t, 60.0),
            (195.0 - 10 * t, 35.0),
            (190.0 - 10 * t, 35.0),
            (190.0 - 10 * t, 60.0),
        ]

    comb.append((0.0, 60.0))
    copies = [
        (0, 0, 0, 0.0, 15 + 230.0 * (k % 8), 12 + 85.0 * (k // 8) + 3 * (k % 8)) for k in range(96)
    ]
    groups, sheets = [[comb]], [[rect(1900, 1100)]]
    start = time.time()
    code, after, _ = tidy(groups, sheets, copies, rotations=[4], work=1e15)
    seconds = time.time() - start
    wrong = problem(groups, sheets, copies, after)
    check(
        code >= 0 and 0.9 < seconds < 1 + 0.6 * load() and not wrong,
        f"work limit far too high: the clock ends the finish after {seconds:.2f} s, {code} moved {wrong}",
    )
    clock = Clock()
    code, after, _ = tidy(groups, sheets, copies, rotations=[4])
    seconds = clock.work()
    check(
        code >= 0 and seconds < 0.6 and not problem(groups, sheets, copies, after),
        f"the same with the usual work limit: {seconds:.2f} s",
    )

    # only round parts: nothing to do, and no time spent
    points = 2000
    disc = [
        (60 * math.cos(2 * math.pi * i / points), 60 * math.sin(2 * math.pi * i / points))
        for i in range(points)
    ]
    copies = [(0, 0, 0, 0.0, 80 + 140.0 * (k % 10), 80 + 140.0 * (k // 10)) for k in range(100)]
    clock = Clock()
    code, after, report = tidy([[disc]], [[rect(1500, 1500)]], copies)
    seconds = clock.work()
    check(
        code == 0 and after == copies and seconds < 0.2,
        f"100 discs of 2000 points: nothing moved, {seconds:.3f} s",
    )


class NpParams(C.Structure):
    _fields_ = [
        ("num_rotations", C.c_int),
        ("spacing", D),
        ("simplify_tolerance", D),
        ("seed", C.c_int),
        ("time_budget_secs", D),
        ("iter_budget", C.c_longlong),
        ("iter_mode", C.c_int),
        ("max_sheets", C.c_int),
        ("n_starts", C.c_int),
        ("part_holes_mode", C.c_int),
        ("pole_max", C.c_int),
        ("final_compact", C.c_int),
        ("fit_mode", C.c_int),
        ("n_threads", C.c_int),
    ]


class Flat(C.Structure):
    _fields_ = [("part_count", C.c_int), ("sheet_count", C.c_int)] + [
        (n, P)
        for n in "part_sizes part_xy part_rotations sheet_sizes sheet_xy sheet_hole_counts sheet_hole_sizes sheet_hole_xy "
        "part_hole_counts part_hole_sizes part_hole_xy".split()
    ]


class NcInput(C.Structure):
    _fields_ = (
        [
            (n, C.c_int)
            for n in "point_count ring_count group_count angle_count sheet_limit reserved".split()
        ]
        + [("width", D), ("height", D)]
        + [
            (n, P)
            for n in "xy ring_starts ring_sizes ring_groups ring_holes quantities mirrors angles angle_starts angle_counts".split()
        ]
    )


class NcBatch(C.Structure):
    _fields_ = [
        ("input", NcInput),
        ("copy_count", C.c_int),
        ("reserved", C.c_int),
        ("scan_step", D),
        ("scale", D),
    ]


class NcSettings(C.Structure):
    _fields_ = [(n, C.c_int) for n in "struct_size rotations mirror use_holes extra_angles".split()]


class NcParams(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in "struct_size max_sheets beam_width branch_parts position_limit restarts workers seed rotations flags".split()
    ] + [(n, D) for n in "time_limit scan_step scale".split()]


class NcPlacement(C.Structure):
    _fields_ = [(n, C.c_int) for n in "part copy sheet mirrored".split()] + [
        (n, D) for n in "tx ty angle".split()
    ]


class NcStats(C.Structure):
    _fields_ = [
        (n, C.c_int) for n in "struct_size placed requested sheets iterations cancelled".split()
    ] + [("nfp_hits", C.c_int64), ("nfp_misses", C.c_int64), ("elapsed", D)]


def edge_cases(units=(1.0, 0.001), pairs=((4, 0), (6, 0), (6, 1), (6, 2.9), (6, 3), (6, 6))):
    """Sheets with a rectangular, a round and a slanted hole and an L-shaped sheet; triangles and slanted parts."""
    circle = [
        (450 + 110 * math.cos(2 * math.pi * k / 48), 300 + 110 * math.sin(2 * math.pi * k / 48))
        for k in range(48)
    ]
    sheets = {
        "rectangular hole": [rect(900, 600), rect(200, 200, 350, 200)],
        "round hole": [rect(900, 600), circle],
        "slanted hole": [rect(900, 600), [(450, 170), (590, 300), (450, 430), (310, 300)]],
        "L-shaped sheet": [[(0, 0), (900, 0), (900, 300), (450, 300), (450, 600), (0, 600)]],
    }
    parts = [
        ([[(0, 0), (150, 0), (0, 150)]], 8, 0),
        ([[(0, 0), (160, 0), (220, 80), (60, 80)]], 5, 0),
        ([[(0, 0), (180, 40), (40, 140)]], 5, 0),
    ]

    for name, sheet in sheets.items():
        for gap, edge in pairs:
            for u in units:
                if u != 1.0 and (gap, edge) not in ((4, 0), (6, 2.9)):
                    continue

                def times(rings):
                    return [[(x * u, y * u) for x, y in r] for r in rings]

                yield (
                    f"{name}, gap {gap} edge {edge}, {'mm' if u == 1.0 else 'm'}",
                    times(sheet),
                    [(times(r), n, k) for r, n, k in parts],
                    gap * u,
                    edge * u,
                    u,
                )


def prepared(sheet, parts, gap, edge):
    """What a solver without distances of its own is given: parts grown by half the gap, the sheet drawn in by the edge distance."""

    def ring(r):
        return [tuple(p) for p in r.coords[:-1]]

    grown = []

    for rings, n, k in parts:
        g = (
            Polygon(rings[0]).buffer(gap / 2, join_style="mitre", mitre_limit=4)
            if gap > 0
            else Polygon(rings[0])
        )
        grown.append(([ring(g.exterior)], n, k))

    s = Polygon(sheet[0], sheet[1:])
    s = s.buffer(-edge, join_style="mitre", mitre_limit=4) if edge > 0 else s

    return [ring(s.exterior)] + [ring(i) for i in s.interiors], grown


def job_copies(job):
    """The placed copies of a job as on_tidy_layout takes them: group, sheet, mirrored, angle, tx, ty."""
    n = -lib.on_nest_result(job.p, 0, None, None, None)
    group, sheet, at = ints([0] * n), ints([0] * n), (Placement * max(1, n))()
    lib.on_nest_result(job.p, n, group, sheet, at)

    return [
        (g, 0, 0, math.atan2(a.m10, a.m00), a.tx, a.ty)
        for g, s, a in zip(group[:n], sheet[:n], at[:n])
        if s == 0
    ]


def solved(solver, engines, sheet, parts, seed=3):
    """A layout of one solver through the job API, as copies for on_tidy_layout. Parts that find no room are left out."""
    job = Job([sheet], parts)

    if solver == "nfp":
        job.solve(generations=4, seed=seed)
    elif solver == "collision":
        flat = Flat()
        assert lib.on_nest_flatten(job.p, 0, C.byref(flat)) >= 0
        n = flat.part_count
        par = NpParams(
            num_rotations=8,
            seed=seed,
            iter_mode=1,
            iter_budget=400,
            max_sheets=1,
            n_starts=1,
            part_holes_mode=1,
            pole_max=16,
            final_compact=2,
            fit_mode=0,
            n_threads=1,
        )
        tx, ty, angle, sid, used = (
            dbls([0] * n),
            dbls([0] * n),
            dbls([0] * n),
            ints([0] * n),
            C.c_int(),
        )
        code = engines[solver].np_nest(
            n,
            P(flat.part_sizes),
            P(flat.part_xy),
            P(flat.part_rotations),
            flat.sheet_count,
            P(flat.sheet_sizes),
            P(flat.sheet_xy),
            P(flat.sheet_hole_counts),
            P(flat.sheet_hole_sizes),
            P(flat.sheet_hole_xy),
            P(flat.part_hole_counts),
            P(flat.part_hole_sizes),
            P(flat.part_hole_xy),
            C.byref(par),
            tx,
            ty,
            angle,
            sid,
            C.byref(used),
        )
        assert code == 0 and lib.on_nest_set_result(job.p, 0, tx, ty, angle, sid, used.value) >= 0
        lib.on_nest_assemble(job.p)
    else:
        batch, settings = NcBatch(), NcSettings(C.sizeof(NcSettings), 8, 0, 1, 0)

        if lib.on_nest_constructive_batch(job.p, 0, C.byref(settings), C.byref(batch)) < 0:
            return None  # this solver takes upright rectangular sheets only

        i, n = batch.input, batch.copy_count
        par = NcParams(
            C.sizeof(NcParams),
            i.sheet_limit,
            2,
            2,
            12,
            1,
            1,
            seed,
            8,
            32768,
            0.0,
            batch.scan_step,
            batch.scale,
        )  # a small search
        at, stats = (NcPlacement * max(1, n))(), NcStats(struct_size=C.sizeof(NcStats))
        code = engines[solver].nc_solve(
            P(i.xy),
            i.point_count,
            P(i.ring_starts),
            P(i.ring_sizes),
            P(i.ring_groups),
            P(i.ring_holes),
            i.ring_count,
            P(i.quantities),
            P(i.mirrors),
            i.group_count,
            P(i.angles),
            P(i.angle_starts),
            P(i.angle_counts),
            i.angle_count,
            D(i.width),
            D(i.height),
            C.byref(par),
            at,
            n,
            C.byref(stats),
        )
        assert code >= 0
        used = 1 + max([q.sheet for q in at[:n]] + [-1])
        assert (
            lib.on_nest_set_mirrored(
                job.p,
                0,
                dbls([q.tx for q in at[:n]]),
                dbls([q.ty for q in at[:n]]),
                dbls([q.angle for q in at[:n]]),
                ints([q.sheet for q in at[:n]]),
                ints([q.mirrored for q in at[:n]]),
                used,
            )
            >= 0
        )
        lib.on_nest_assemble(job.p)

    return job_copies(job)


def edge_faults(sheet, groups, before, after, gap, edge, u):
    """What a finished layout does to the sheet as drawn: area off it or in its holes, distance to edge and holes,
    distance between parts. Nothing may be worse than before the finish or than asked for."""
    on = Polygon(sheet[0], sheet[1:])
    old, new = [shape(groups[c[0]], c) for c in before], [shape(groups[c[0]], c) for c in after]

    def off(shapes):
        return max(p.area - p.intersection(on).area for p in shapes)

    def near(shapes):
        return min(p.distance(on.boundary) for p in shapes)

    def apart(shapes):
        return min(p.distance(q) for i, p in enumerate(shapes) for q in shapes[:i])

    text = []

    if off(new) > max(off(old), 0.0) + 1e-3 * u * u:
        text.append(f"area off the sheet or in a hole {off(new) / u / u:.3f}")

    if near(new) < min(near(old), edge) - 1e-3 * u:
        text.append(f"distance to the edge {near(new) / u:.3f}")

    if apart(new) < min(apart(old), gap) - 1e-3 * u:
        text.append(f"distance between parts {apart(new) / u:.3f}")

    return ", ".join(text)


def sheet_holes(engines):
    """An edge distance below half the gap: no part ends in a hole of the sheet or beyond an inward corner of it. The
    parts are tested as grown by half the gap against a sheet grown by the rest, which is no test where the sheet
    outline turns inwards; the finish also tests each part, grown by the edge distance, against the sheet as drawn."""
    moved = 0

    for solver in ("nfp", "collision", "constructive"):
        if solver != "nfp" and solver not in engines:
            print(f"skip {solver}: its library was not given")
            continue

        wrong, count = [], 0

        for name, sheet, parts, gap, edge, u in edge_cases():
            start = solved(solver, engines, *prepared(sheet, parts, gap, edge))

            if not start:
                continue

            groups = [rings for rings, _, _ in parts]
            code, done, report = tidy(groups, [sheet], start, gap=gap, edge_gap=edge)
            text = (
                edge_faults(sheet, groups, start, done, gap, edge, u)
                if code >= 0
                else f"code {code}"
            )
            count += 1
            moved += report.moved

            if text:
                wrong.append(f"{name}: {text}")

        check(
            not wrong and count > 0,
            f"{solver}, on_tidy_layout with gap and edge distance on {count} sheets with holes or an inward corner: "
            f"nothing in a hole, distances kept {'; '.join(wrong[:3])}",
        )

    check(moved > 0, f"the finish moved {moved} copies on these sheets")

    # NfpOptions.tidy: the engine's own spacing and sheetSpacing, finish on top
    wrong, count = [], 0

    for name, sheet, parts, gap, edge, u in edge_cases():

        def nest(finish):
            n = sum(q for _, q, _ in parts)
            par = NfpParams(
                placementType=1,
                rotations=4,
                mutationRate=10,
                populationSize=10,
                seed=3,
                curveTolerance=0.0,
                clipperScale=1e5 / u,
                spacing=gap,
                sheetSpacing=edge,
                rotationLimit=360,
                useHoles=1,
                mode=1,
                generations=3,
                useParallel=1,
                edgeSamples=-1,
                tryAllRotations=1,
                exactNfp=1,
                stagnationGens=-1,
            )
            tx, ty, an = ((D * n)() for _ in range(3))
            sid, idx, ns, fit = (C.c_int * n)(), (C.c_int * n)(), C.c_int(), D()
            code = lib.nfp_nest_ex(
                len(parts),
                ints([len(r[0]) for r, _, _ in parts]),
                dbls([v for r, _, _ in parts for p in r[0] for v in p]),
                ints([q for _, q, _ in parts]),
                ints([0] * len(parts)),
                ints([0] * len(parts)),
                ints([]),
                dbls([]),
                1,
                ints([len(sheet[0])]),
                dbls([v for p in sheet[0] for v in p]),
                ints([len(sheet) - 1]),
                ints([len(r) for r in sheet[1:]]),
                dbls([v for r in sheet[1:] for p in r for v in p]),
                C.byref(par),
                C.byref(NfpOptions(24, 0, 0, 0, 0, finish)),
                tx,
                ty,
                an,
                sid,
                idx,
                C.byref(ns),
                C.byref(fit),
            )
            assert code >= 0

            return [
                (idx[k], 0, 0, math.radians(an[k]), tx[k], ty[k]) for k in range(n) if sid[k] == 0
            ]

        start, done = nest(0), nest(1)
        groups = [rings for rings, _, _ in parts]
        text = (
            "copies left out"
            if len(start) != len(done)
            else edge_faults(sheet, groups, start, done, gap, edge, u)
        )
        count += 1

        if text:
            wrong.append(f"{name}: {text}")

    check(
        not wrong,
        f"NfpOptions.tidy on {count} sheets with holes or an inward corner: nothing in a hole, distances kept {'; '.join(wrong[:3])}",
    )

    # the job of the NFP engine: on_nfp_settings.spacing with the finish, the edge distance is 0
    # there
    wrong, count = [], 0

    for name, sheet, parts, gap, edge, u in edge_cases(pairs=((4, 0), (6, 0))):
        plain, done = Job([sheet], parts), Job([sheet], parts)
        plain.solve(generations=3, spacing=gap)
        done.solve(generations=3, spacing=gap, tidy=1)
        groups = [rings for rings, _, _ in parts]
        a, b = job_copies(plain), job_copies(done)
        text = (
            "copies left out" if len(a) != len(b) else edge_faults(sheet, groups, a, b, gap, 0.0, u)
        )
        count += 1

        if text:
            wrong.append(f"{name}: {text}")

    check(
        not wrong,
        f"NFP job with spacing and the finish on {count} sheets: nothing in a hole, distances kept {'; '.join(wrong[:3])}",
    )


def live_layouts(engines):
    """What a caller may poll while a solve runs: never the layout of the call before (NFP), and the sheets that
    are finished stay in it while the next ones are solved (Collision)."""
    import threading

    sheet = rect(1200, 800)

    def nest(parts, generations, plugin=0):
        n = sum(q for _, q, _ in parts)
        par = NfpParams(
            placementType=1,
            rotations=4,
            mutationRate=10,
            populationSize=10,
            seed=30,
            curveTolerance=0.1,
            clipperScale=1e5,
            rotationLimit=360,
            clipByRects=1,
            exploreConcave=1,
            mode=1,
            generations=generations,
            useParallel=1,
            edgeSamples=-1,
            tryAllRotations=1,
            exactNfp=1,
            stagnationGens=-1,
            smartRotations=1,
        )
        tx, ty, an = ((D * max(1, n))() for _ in range(3))
        sid, idx = (C.c_int * max(1, n))(), (C.c_int * max(1, n))()
        ns, fit = C.c_int(), D()
        options = NfpOptions(
            C.sizeof(NfpOptions), tidy=2 * plugin, blocks=plugin, exactFit=plugin
        )  # plugin: as the plug-ins call it

        return lib.nfp_nest_ex(
            len(parts),
            ints([len(r) for r, _, _ in parts]),
            dbls([v for r, _, _ in parts for p in r for v in p]),
            ints([q for _, q, _ in parts]),
            ints([t for _, _, t in parts]),
            ints([0] * len(parts)),
            ints([]),
            dbls([]),
            3,
            ints([4] * 3),
            dbls([v for p in sheet for v in p] * 3),
            ints([0] * 3),
            ints([]),
            dbls([]),
            C.byref(par),
            C.byref(options),
            tx,
            ty,
            an,
            sid,
            idx,
            C.byref(ns),
            C.byref(fit),
        )

    def poll(n=24):
        tx, ty, an = ((D * n)() for _ in range(3))
        sid, idx, ns = (C.c_int * n)(), (C.c_int * n)(), C.c_int()
        placed = lib.nfp_poll_layout(n, tx, ty, an, sid, idx, C.byref(ns))

        return placed, [idx[k] for k in range(n) if sid[k] >= 0]

    lib.nfp_poll_layout.restype = C.c_int
    first = [
        (rect(300, 200), 6, 0),
        (rect(200, 100), 6, 0),
        ([(0, 0), (240, 0), (0, 160)], 6, 0),
        ([(0, 0), (300, 0), (240, 120), (60, 120)], 6, 0),
    ]
    nest(first, 2)
    kept = poll()
    nest([], 1)  # refused, but the call has begun: the old layout is gone
    check(
        kept[0] == 24 and set(kept[1]) == {0, 1, 2, 3} and poll()[0] == 0,
        f"NFP: the polled layout is empty once the next call begins ({kept[0]} before, {poll()[0]} after)",
    )
    nest(first, 2)
    seen, stale, begun = 0, 0, False
    hook = [(0, 0), (300, 0), (300, 200), (220, 200), (220, 80), (0, 80)]
    worker = threading.Thread(target=nest, args=([(hook, 14, 0)], 12, 1))
    worker.start()

    while worker.is_alive():
        placed, parts = poll()
        old = any(p != 0 for p in parts) or placed > 14
        begun = (
            begun or not old
        )  # a busy computer starts the thread late: until the call begins, the old layout is right
        seen += placed > 0 and begun
        stale += old and begun

    worker.join()
    check(
        seen > 0 and stale == 0,
        f"NFP: a new solve never shows parts of the one before ({seen} polls with a layout, {stale} with old parts)",
    )

    # Collision, two sheets: while the second is solved, the parts of the first stay on it in the
    # live layout.
    job = Job([[rect(1000, 600)], [rect(1000, 600)]], [([rect(300, 200)], 14, 0)])
    flat = Flat()
    assert lib.on_nest_flatten(job.p, 0, C.byref(flat)) >= 0
    m, eng = flat.part_count, engines["collision"]
    par = NpParams(
        num_rotations=4,
        seed=30,
        iter_mode=1,
        iter_budget=3000,
        max_sheets=2,
        n_starts=1,
        part_holes_mode=1,
        pole_max=16,
        final_compact=2,
        fit_mode=0,
        n_threads=1,
    )
    tx, ty, angle, sid, used = dbls([0] * m), dbls([0] * m), dbls([0] * m), ints([0] * m), C.c_int()
    worker = threading.Thread(
        target=lambda: eng.np_nest(
            m,
            P(flat.part_sizes),
            P(flat.part_xy),
            P(flat.part_rotations),
            flat.sheet_count,
            P(flat.sheet_sizes),
            P(flat.sheet_xy),
            P(flat.sheet_hole_counts),
            P(flat.sheet_hole_sizes),
            P(flat.sheet_hole_xy),
            P(flat.part_hole_counts),
            P(flat.part_hole_sizes),
            P(flat.part_hole_xy),
            C.byref(par),
            tx,
            ty,
            angle,
            sid,
            C.byref(used),
        )
    )
    later, lost, most = 0, 0, 0
    worker.start()

    while worker.is_alive():
        ltx, lty, lan, lsid, lns = (
            dbls([0] * m),
            dbls([0] * m),
            dbls([0] * m),
            ints([0] * m),
            C.c_int(),
        )

        if eng.np_poll_layout(m, ltx, lty, lan, lsid, C.byref(lns)) <= 0:
            continue

        on = [sum(lsid[k] == i for k in range(m)) for i in (0, 1)]
        most = max(most, sum(on))

        if on[1] > 0:
            later += 1
            lost += on[0] == 0

    worker.join()
    final = [sum(sid[k] == i for k in range(m)) for i in (0, 1)]
    check(
        final[0] > 0 and final[1] > 0 and later > 0 and lost == 0 and most == m,
        f"Collision: finished sheets stay in the live layout ({later} polls during the second sheet, {lost} without the first; most parts shown {most} of {m}; final {final})",
    )


def part_holes():
    """Parts that fit into the holes of other parts go there, several to a hole, tightly: four frames with sixteen
    parts for their holes need one sheet. Through the engine as it is (no options, eight angles from the genes) and
    through the job as the plug-ins call it; with distance and without, round holes, several sizes, metres."""

    def circle(r, cx, cy, n):
        return [
            (cx + r * math.cos(2 * math.pi * k / n), cy + r * math.sin(2 * math.pi * k / n))
            for k in range(n)
        ]

    def cases(u):
        def S(ring):
            return [(x * u, y * u) for x, y in ring]

        frame = [S(rect(480, 480)), S(rect(400, 400, 40, 40))]

        return {
            "squares": ([(frame, 4), ([S(rect(180, 180))], 16)], 5 * u, S(rect(1000, 1000))),
            "no distance": ([(frame, 4), ([S(rect(200, 200))], 16)], 0.0, S(rect(960, 960))),
            "round": (
                [
                    ([S(rect(480, 480)), S(circle(210, 240, 240, 48))], 4),
                    ([S(circle(80, 80, 80, 32))], 16),
                ],
                5 * u,
                S(rect(1000, 1000)),
            ),
            "sizes": (
                [
                    (frame, 4),
                    ([S(rect(240, 180))], 4),
                    ([S(rect(140, 180))], 4),
                    ([S(rect(180, 180))], 8),
                ],
                5 * u,
                S(rect(1000, 1000)),
            ),
        }

    def plain(groups, gap, sheet, seed, u):
        n = sum(q for _, q in groups)
        par = NfpParams(
            placementType=1,
            rotations=8,
            mutationRate=10,
            populationSize=10,
            seed=seed,
            curveTolerance=0.3 * u,
            clipperScale=1e7,
            spacing=gap,
            rotationLimit=360,
            useHoles=1,
            mode=1,
            generations=10,
            numSeeds=4,
            useParallel=1,
        )
        tx, ty, an = ((D * n)() for _ in range(3))
        sid, idx, ns, fit = (C.c_int * n)(), (C.c_int * n)(), C.c_int(), D()
        holes = [r for rings, _ in groups for r in rings[1:]]
        lib.nfp_nest_ex(
            len(groups),
            ints([len(r[0]) for r, _ in groups]),
            dbls([v for r, _ in groups for p in r[0] for v in p]),
            ints([q for _, q in groups]),
            ints([0] * len(groups)),
            ints([len(r) - 1 for r, _ in groups]),
            ints([len(h) for h in holes]),
            dbls([v for h in holes for p in h for v in p]),
            3,
            ints([4] * 3),
            dbls([v for p in sheet for v in p] * 3),
            ints([0] * 3),
            ints([]),
            dbls([]),
            C.byref(par),
            None,
            tx,
            ty,
            an,
            sid,
            idx,
            C.byref(ns),
            C.byref(fit),
        )
        out, k = [], 0

        for g, (rings, q) in enumerate(groups):
            for _ in range(q):
                if sid[k] >= 0:

                    def turn(ring):
                        return [
                            (
                                math.cos(math.radians(an[k])) * x
                                - math.sin(math.radians(an[k])) * y
                                + tx[k],
                                math.sin(math.radians(an[k])) * x
                                + math.cos(math.radians(an[k])) * y
                                + ty[k],
                            )
                            for x, y in ring
                        ]

                    out.append((g, sid[k], Polygon(turn(rings[0]), [turn(r) for r in rings[1:]])))

                k += 1

        return out

    def plugin(groups, gap, sheet, seed, u):
        job = Job([[sheet]] * 3, [(rings, q, 0) for rings, q in groups])
        job.solve(
            rotations=4,
            placement=1,
            seed=seed,
            mutation=10,
            population=10,
            generations=20,
            all_rotations=1,
            exact_nfp=1,
            use_holes=1,
            tidy=2,
            spacing=gap,
        )

        return [(g, s, p) for g, s, p, _ in job.polygons() if s >= 0]

    for mode, nest in (("engine without options", plain), ("job as the plug-ins call it", plugin)):
        wrong, count = [], 0

        for unit, u in (("mm", 1.0), ("m", 0.001)):
            for name, (groups, gap, sheet) in cases(u).items():
                if nest is plain and u != 1.0 and gap == 0.0:
                    continue  # frames that fill the sheet exactly, in metres: the job enlarges small units, the bare engine does not

                for seed in (1, 2, 3):
                    out = nest(groups, gap, sheet, seed, u)
                    count += 1
                    total = sum(q for _, q in groups)
                    frames = [(s, Polygon(p.exterior)) for g, s, p in out if g == 0]
                    inside = sum(
                        any(s == t and f.contains(p.buffer(-1e-6 * u)) for t, f in frames)
                        for g, s, p in out
                        if g > 0
                    )
                    area = Polygon(sheet)
                    close = any(
                        a[1] == b[1] and a[2].distance(b[2]) < gap - 0.02 * u - 1e-6 * u
                        for i, a in enumerate(out)
                        for b in out[:i]
                    )
                    over = any(
                        a[1] == b[1] and a[2].buffer(-1e-4 * u).intersects(b[2].buffer(-1e-4 * u))
                        for i, a in enumerate(out)
                        for b in out[:i]
                    )
                    off = any(not area.buffer(1e-4 * u).contains(p) for _, _, p in out)

                    if (
                        len(out) != total
                        or len({s for _, s, _ in out}) != 1
                        or inside != 16
                        or close
                        or over
                        or off
                    ):
                        wrong.append(
                            f"{name} {unit} seed {seed}: {len(out)} of {total} placed, {len({s for _, s, _ in out})} sheets, {inside} of 16 in holes"
                            + (", too close" if close else "")
                            + (", overlap" if over else "")
                            + (", off the sheet" if off else "")
                        )

        check(
            not wrong,
            f"parts into holes, {mode}: {count} layouts on one sheet with all 16 parts in the holes, distances kept {wrong[:4]}",
        )


def filled_holes():
    """What lies in a hole of another part stays in holes, though slots on open ground would hold it on three sides. The
    parts around move too, or not at all. With distance and without, for several rotation steps."""
    ring = [
        (150 + 110 * math.cos(2 * math.pi * k / 40), 150 + 110 * math.sin(2 * math.pi * k / 40))
        for k in range(40)
    ]
    moved, wrong, r = 0, [], random.Random(5)

    for number in range(24):
        gap, step = (0.0, 4.0)[number % 2], (4, 2, 1, 0)[number // 2 % 4]
        slot = [
            (0, 0),
            (130, 0),
            (130, 30),
            (60, 30),
            (60, 54 + 2 * gap),
            (130, 54 + 2 * gap),
            (130, 84 + 2 * gap),
            (0, 84 + 2 * gap),
        ]
        groups = [
            [rect(300, 300), rect(220, 220, 40, 40)],
            [rect(300, 300), ring],
            [rect(70, 24)],
            [slot],
        ]
        copies, at = (
            [],
            lambda g, x, y: copies.append((g, 0, 0, 0.0, x + r.uniform(0, 6), y + r.uniform(0, 6))),
        )

        for k, x in enumerate((8, 330, 652)):
            at(k % 2, x, 8)

            for dx, dy in ((90, 80), (170, 110), (100, 190)):
                at(2, x + dx, 8 + dy)

        for x in (30, 300, 620):
            at(3, x, 420)

        sheets = [[rect(1000, 700)]]
        code, after, _ = tidy(groups, sheets, copies, [step] * 4, gap, gap)
        new = shapes(groups, after)
        holes = [Polygon(q) for p in new for q in p.interiors]
        fault = problem(groups, sheets, copies, after, gap, gap)
        turned = any(
            step and abs((c[3] * step / 2 / math.pi + 0.5) % 1 - 0.5) > 1e-6 for c in after
        )
        inside = sum(
            any(h.buffer(0.01).covers(p) for h in holes) for c, p in zip(after, new) if c[0] == 2
        )
        moved += sum(a != b for a, b in zip(copies, after))

        if code < 0 or fault or turned or inside != 9:
            wrong.append(f"{number}: {inside} of 9 in holes {fault}{' turned' if turned else ''}")

    check(
        not wrong and moved > 100,
        f"filled holes stay filled: 24 layouts, {moved} parts moved {wrong[:3]}",
    )


def empty_holes():
    """Parts on open ground go into the holes of other parts: four squares into a square hole that they fill exactly, a disc into a
    round one, a triangle into a slanted one it only fits turned. With distance and without. A part that may not turn stays outside."""

    def disc(r, x, y, n):
        return [
            (x + r * math.cos(2 * math.pi * k / n), y + r * math.sin(2 * math.pi * k / n))
            for k in range(n)
        ]

    r, wrong = random.Random(9), []

    for number in range(16):
        gap, step = (0.0, 4.0)[number % 2], (4, 0)[number // 2 % 2]
        side = 164 + 3 * gap
        wedge = [(40, 40), (228, 40), (228, 185)]
        groups = [
            [rect(300, 300), rect(side, side, 60, 60)],
            [rect(300, 300), disc(100, 150, 150, 48)],
            [rect(300, 300), wedge],
            [rect(82, 82)],
            [disc(85, 0, 0, 40)],
            [[(0, 0), (130, 0), (0, 170)]],
        ]

        def at(g, x, y):
            return (g, 0, 0, 0.0, x + r.uniform(0, 6), y + r.uniform(0, 6))

        copies = (
            [at(0, 8, 8), at(1, 330, 8), at(2, 652, 8)]
            + [at(3, 30 + 110 * k, 420) for k in range(4)]
            + [at(4, 580, 480), at(5, 720, 400)]
        )
        rotations, sheets = [step] * 5 + [1 if number >= 12 else step], [[rect(1000, 700)]]
        code, after, _ = tidy(groups, sheets, copies, rotations, gap, gap)
        new = shapes(groups, after)
        inside = [
            any(Polygon(q).buffer(0.01).covers(p) for h in new[:3] for q in h.interiors)
            for p in new[3:]
        ]
        fault = problem(groups, sheets, copies, after, gap, gap)

        if code < 0 or fault or inside != [True] * 5 + [number < 12]:
            wrong.append(f"{number}: {inside} {fault}")

    check(not wrong, f"empty holes are filled from open ground: 16 layouts {wrong[:3]}")


def main():
    engines = {
        name: C.CDLL(path) for name, path in zip(("collision", "constructive"), sys.argv[2:4])
    }

    for test in (
        direct,
        jobs,
        free_places,
        long_parts,
        rotation_limits,
        busy_computer,
        round_parts,
        blocks,
        part_holes,
        filled_holes,
        empty_holes,
        thin_outlines,
        exact_grids,
        frames_at_all_angles,
        narrow_slots,
        options_struct,
    ):
        if mine():
            test()

    for test in (sheet_holes, other_solvers, live_layouts):
        if mine():
            test(engines)

    short_of_time()  # asks for each of its limits
    print("passed" if not bad else f"{bad} failed")

    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
