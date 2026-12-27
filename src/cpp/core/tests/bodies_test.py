"""Tests of bodies that are no plain plates: pockets, holes in the edge, meshes, a chosen side (part of the nfp_nest library).

    python bodies_test.py path/to/nfp_nest.so [--quick]

Bodies with known outline, thickness and marks, turned and moved at random, once as faces and once as a mesh of triangles.
"""

import ctypes as C
import json
import math
import pathlib
import random
import sys
import time

import numpy as np
import plates_test as T
import shapely
from plates_test import SHAPES
from plates_test import L
from plates_test import across
from plates_test import anywhere
from plates_test import check
from plates_test import dbls
from plates_test import drilled
from plates_test import ints
from plates_test import lib
from plates_test import moved
from plates_test import plate
from plates_test import ring
from plates_test import side_hole
from shapely.geometry import LineString
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import unary_union

PLATE, SLANTED, BAR, BODY = 0, 1, 6, 7
BELOW, NOT_FOUND, TURNED = 1, 2, 4
P = C.c_void_p
lib.on_bodies_new.restype = lib.on_bodies_solve.restype = P
lib.on_bodies_destroy.argtypes = [P]
lib.on_bodies_add.argtypes = [P, C.c_int] + [P] * 7 + [C.c_int, P, P]
lib.on_bodies_add_mesh.argtypes = [P, C.c_int, P, C.c_int, P, C.c_double]
lib.on_bodies_side_up.argtypes = [P, C.c_int, C.c_int, P, P]
lib.on_bodies_solve.argtypes = [
    P,
    P,
    C.c_double,
    C.c_double,
    C.c_int,
    C.c_double,
    C.c_double,
    C.c_double,
]
lib.on_bodies_counts.argtypes, lib.on_bodies_marks.argtypes, lib.on_bodies_sides.argtypes = (
    [P] * 2,
    [P] * 5,
    [P] * 6,
)
lib.on_bodies_slants.argtypes = [P] * 2


def ptr(v):
    return np.append(v, v.dtype.type(0)).ctypes.data_as(P)


def edges_of(solid):
    out = {}

    for f in solid:
        for loop in f[1]:
            for a, b in zip(loop, np.roll(loop, -1, 0)):
                key = tuple(sorted((tuple(np.round(a, 4)), tuple(np.round(b, 4)))))
                out.setdefault(key, [np.array([a, b]), set()])[1].add(id(f))

    return [e for e, faces in out.values() if len(faces) > 1]


def triangles(solid):
    """Points and corners of a mesh of the solid. Curved faces of the test bodies are strips between two loops."""
    points, corners = [], []

    for planar, loops, _, normals in solid:
        if planar:
            z = normals[0] / np.linalg.norm(normals[0])
            x = np.cross(z, [0, 0, 1] if abs(z[2]) < 0.9 else [0, 1, 0])
            x /= np.linalg.norm(x)
            y, o = np.cross(z, x), loops[0][0]
            flat = [np.column_stack([(loop - o) @ x, (loop - o) @ y]) for loop in loops]
            big = max(range(len(flat)), key=lambda i: Polygon(flat[i]).area)
            region = Polygon(flat[big], [r for i, r in enumerate(flat) if i != big])
            own = {
                tuple(np.round(q, 7)): p for r, loop in zip(flat, loops) for q, p in zip(r, loop)
            }

            for t in shapely.constrained_delaunay_triangles(region).geoms:
                c = np.array(shapely.geometry.polygon.orient(t).exterior.coords)[:3]
                corners.append(range(len(points), len(points) + 3))
                points += [own[tuple(np.round(q, 7) + 0.0)] for q in c]
        else:
            loop, n = loops[0], len(loops[0]) // 2

            for i in range(n - 1):
                a, b, c, d = loop[i], loop[i + 1], loop[-2 - i], loop[-1 - i]
                out = normals[min(len(normals) - 1, i // 8)]

                for t in ((a, b, c), (a, c, d)):
                    if np.cross(t[1] - t[0], t[2] - t[0]) @ out < 0:
                        t = t[::-1]

                    corners.append(range(len(points), len(points) + 3))
                    points += t

    return np.array(points), ints([list(c) for c in corners])


def run(solids, sides=None, face=False, mesh=False, tolerance=0.01, equal=0.1, kinds=None, gap=10):
    h = lib.on_bodies_new()

    for k, s in enumerate(solids):
        if mesh:
            p, c = s if isinstance(s, tuple) else triangles(s)  # a mesh or a body
            lib.on_bodies_add_mesh(
                h, len(p), ptr(p.reshape(-1)), len(c), ptr(c.reshape(-1)), tolerance
            )
        else:
            loops, edges = [loop for f in s for loop in f[1]], edges_of(s)
            lib.on_bodies_add(
                h,
                len(s),
                ptr(ints([f[0] for f in s])),
                ptr(ints([len(f[1]) for f in s])),
                ptr(ints([len(loop) for loop in loops])),
                ptr(dbls(loops)),
                ptr(ints([len(f[2]) for f in s])),
                ptr(dbls([f[2] for f in s])),
                ptr(dbls([f[3] for f in s])),
                len(edges),
                ptr(ints([len(e) for e in edges])),
                ptr(dbls(edges)),
            )

        if sides and sides[k]:
            point, normal = sides[k]
            lib.on_bodies_side_up(
                h,
                k,
                (point is not None) + 2 * (normal is not None),
                None if point is None else ptr(np.array(point, float)),
                None if normal is None else ptr(np.array(normal, float)),
            )

    plates = lib.on_bodies_solve(
        h, None if kinds is None else ptr(ints(kinds)), tolerance, equal, int(face), 0, 0, gap
    )
    lib.on_bodies_destroy(h)
    n4 = ints([0] * 4)
    lib.on_plates_counts(plates, n4.ctypes.data)
    parts, groups, rings, points = map(int, n4)
    n = len(solids)
    state, part, thick, move = ints([0] * n), ints([0] * n), np.zeros(n), np.zeros((n, 4, 4))
    lib.on_plates_solids(
        plates, state.ctypes.data, part.ctypes.data, thick.ctypes.data, move.ctypes.data
    )
    counts, sizes, xy = ints([0] * parts), ints([0] * rings), np.zeros((points, 2))
    lib.on_plates_parts(
        plates, None, None, counts.ctypes.data, sizes.ctypes.data, None, None, xy.ctypes.data, None
    )
    lib.on_bodies_counts(plates, n4.ctypes.data)
    m, mp, sl, sp = map(int, n4)
    mc, ms, me, mxy = ints([0] * parts), ints([0] * m), ints([0] * m), np.zeros((mp, 2))
    lib.on_bodies_marks(plates, *[ptr_of(v) for v in (mc, ms, me, mxy)])
    flags, normal, lc, ls, lxyz = (
        ints([0] * n),
        np.zeros((n, 3)),
        ints([0] * n),
        ints([0] * sl),
        np.zeros((sp, 3)),
    )
    lib.on_bodies_sides(plates, *[ptr_of(v) for v in (flags, normal, lc, ls, lxyz)])
    lib.on_plates_destroy(plates)

    def split(per, sizes, data):
        ends = np.cumsum(sizes)[:-1] if len(sizes) else []
        items = iter(np.split(data, ends) if len(sizes) else [])

        return [[next(items) for _ in range(c)] for c in per]

    polygons = [Polygon(r[0], r[1:]) for r in split(counts, sizes, xy)]

    return dict(
        state=state,
        part=part,
        thickness=thick,
        move=move,
        polygons=polygons,
        marks=split(mc, ms, mxy),
        flags=flags,
        normal=normal,
        sides=split(lc, ls, lxyz),
    )


def ptr_of(v):
    return v.ctypes.data_as(P)


def mark_length(marks):
    return sum(LineString(m).length for m in marks)


def congruent(a, b):
    return abs(a.area - b.area) < 1e-3 * a.area**0.5 and abs(a.length - b.length) < 0.02


rebate = across([(0, 0), (300, 0), (300, 9), (290, 9), (290, 18), (0, 18)], 200)
groove = across(
    [(0, 0), (300, 0), (300, 18), (160, 18), (160, 10), (140, 10), (140, 18), (0, 18)], 200
)
v_groove = across([(0, 0), (300, 0), (300, 18), (160, 18), (150, 6), (140, 18), (0, 18)], 200)
# area of the outline, thickness, length of the marks, area of the flat side that is up
RING = Polygon(ring(0, 0, 10)).length
CASES = {
    "blind hole": (drilled("floor"), 60000, 18, RING),
    "drilled": (drilled("cone"), 60000, 18, RING),
    "hole in the edge": (side_hole(), 60000, 18, 0),
    "rebate": (rebate, 60000, 18, 200),
    "groove": (groove, 60000, 18, 400),
    "V groove": (v_groove, 60000, 18, 600),
}


def pockets(rng):
    for mesh in (False, True):
        for name, (solid, area, t, marks) in CASES.items():
            name += " as mesh" if mesh else ""

            if mesh and "drilled" in name:
                continue  # the cone of the test body is no strip

            solids = [moved(solid, anywhere(rng, 5000)) for _ in range(4)]
            r = run(solids, mesh=mesh)
            ok = list(r["state"]) == [BODY] * 4 and len(r["polygons"]) == 1
            check(name, ok, (r["state"], r["part"]))

            if not ok:
                continue

            check(
                name,
                abs(r["polygons"][0].area - area) < 1 and np.allclose(r["thickness"], t, atol=0.02),
                (r["polygons"][0].area, r["thickness"]),
            )
            check(
                name + ", marks",
                abs(mark_length(r["marks"][0]) - marks) < 0.5,
                (mark_length(r["marks"][0]), marks),
            )
            check(name + ", nothing below", not (r["flags"] & BELOW).any())
            box_ = r["polygons"][0].bounds
            check(name + ", long side along x", abs(box_[2] - box_[0] - 300) < 0.05)

            # every body lies on its outline, with its marks where they are
            for k, s in enumerate(solids):
                m = r["move"][k]
                p = np.vstack([loop for f in s for loop in f[1]]) @ m[:3, :3].T + m[:3, 3]
                check(
                    name + ", move",
                    np.linalg.det(m[:3, :3]) > 0.999999
                    and abs(p[:, 2].min()) < 0.02
                    and abs(p[:, 2].max() - t) < 0.02
                    and max(r["polygons"][0].distance(Point(q)) for q in p[:, :2]) < 0.05,
                )
                up = r["normal"][k] @ m[:3, :3].T
                check(name + ", up", up[2] > 0.999999, up)


def round_pocket(top, floor, step=0.0):
    """A plate with a blind hole as triangles, its upper rim and its floor (smaller by `step`) divided in their own ways."""
    a, b = (
        np.array(
            [
                (100 + r * math.cos(2 * math.pi * i / n), 90 + r * math.sin(2 * math.pi * i / n))
                for i in range(n)
            ]
        )
        for n, r in ((top, 10), (floor, 10 - step))
    )
    points, corners = [], []

    def add(three):
        corners.append(range(len(points), len(points) + 3))
        points.extend(three)

    box_ = np.array([(0, 0), (300, 0), (300, 200), (0, 200)], float)

    for region, z, way in ((Polygon(box_, [a]), 18, 1), (Polygon(b), 8, 1), (Polygon(box_), 0, -1)):
        for t in shapely.constrained_delaunay_triangles(region).geoms:
            add(
                [(x, y, z) for x, y in shapely.geometry.polygon.orient(t).exterior.coords[:3]][
                    ::way
                ]
            )

    for p, q in zip(box_, np.roll(box_, -1, 0)):
        add([(*p, 0), (*q, 0), (*q, 18)])
        add([(*p, 0), (*q, 18), (*p, 18)])

    i = k = 0

    while i < top or k < floor:  # the wall
        if k == floor or (i < top and (i + 1) / top <= (k + 1) / floor):
            add([(*a[(i + 1) % top], 18), (*a[i % top], 18), (*b[k % floor], 8)])
            i += 1
        else:
            add([(*b[k % floor], 8), (*b[(k + 1) % floor], 8), (*a[i % top], 18)])
            k += 1

    return np.array(points, float), ints([list(c) for c in corners])


def rims(rng):
    for top, floor, step, marks in (
        (24, 24, 0, RING),
        (24, 17, 0, RING),
        (30, 40, 0, RING),
        (24, 24, 4, 1.6 * RING),
        (24, 17, 4, 1.6 * RING),
    ):
        p, c = round_pocket(top, floor, step)
        r = run([(p, c)], mesh=True)
        check(
            f"rims of {top} and {floor} lines, step {step}",
            abs(mark_length(r["marks"][0]) - marks) < 2.0,
            (mark_length(r["marks"][0]), marks),
        )


def depth_counts(rng):
    deep = [
        (
            f[0],
            [np.where(np.isclose(loop[:, 2:], -10), loop * [1, 1, 1.2], loop) for loop in f[1]],
            f[2],
            f[3],
        )
        for f in drilled("floor")
    ]
    r = run(
        [
            moved(drilled("floor"), anywhere(rng, 500)),
            moved(deep, anywhere(rng, 500)),
            moved(drilled("floor"), anywhere(rng, 500)),
        ]
    )
    check("a deeper hole is another part", r["part"][0] == r["part"][2] != r["part"][1], r["part"])
    flipped = moved(drilled("floor"), anywhere(rng, 500, mirror=True))
    r = run([drilled("floor"), flipped])
    check("left and right with a blind hole", len(r["polygons"]) == 2, r["part"])


def chosen_side(rng):
    """The default does not depend on order, position or turn; a choice by point, by normal and by both gives the same."""

    for name, shape in SHAPES.items():
        handed = T_hand(shape) > 3e-3

        for mesh in (False, True):
            solids = [moved(plate(shape, 18, rng), anywhere(rng, 3000)) for _ in range(5)]
            solids += [[*s[len(s) // 2 :], *s[: len(s) // 2]] for s in solids] + [
                s[::-1] for s in solids
            ]
            r = run(solids, mesh=mesh)
            check(
                name + ", one part",
                len(r["polygons"]) == 1 and congruent(r["polygons"][0], shape),
                (r["part"], mesh),
            )

            for k in range(5):
                if handed:
                    check(
                        name + ", same side in any order",
                        all(r["normal"][k] @ r["normal"][k + j] > 0.999 for j in (5, 10)),
                        mesh,
                    )

    a, b = plate(L, 18), moved(plate(L, 18), anywhere(rng, 100, mirror=True))
    r = run([a, b])
    check(
        "left and right are one part",
        len(r["polygons"]) == 1 and list(r["flags"] & TURNED) == [0, TURNED],
        (r["part"], r["flags"]),
    )
    r = run([a, moved(a, anywhere(rng, 100)), moved(a, anywhere(rng, 100))])
    check("nothing turned", len(r["polygons"]) == 1 and not r["flags"].any(), r["flags"])
    how = anywhere(rng, 900)
    s = moved(a, how)

    for up, face in ((1, a[0]), (-1, a[1])):
        n, p = (
            np.array([0, 0, up]) @ how[0].T,
            np.array([20, 100, 0 if up > 0 else -18]) @ how[0].T + how[1],
        )

        for mesh in (False, True):
            by = run([s] * 4, [(p, None), (None, n), (p, n), (p + 3 * n, None)], mesh=mesh)
            check(
                "choice",
                all(v @ n > 0.999 for v in by["normal"])
                and len(by["polygons"]) == 1
                and not by["flags"].any(),
                (up, mesh, by["normal"] @ n),
            )

    r = run([a, a, b], [((20, 100, 0), None), ((20, 100, -18), None), None])
    check("other side chosen = other part", r["part"][0] != r["part"][1], r["part"])
    r = run([s], [(None, how[0] @ np.array([0.6, 0, 0.8]))])
    check("no flat side there", r["flags"][0] == NOT_FOUND and r["state"][0] == PLATE)
    r = run([drilled("floor")], [((50, 50, -18), None)])
    check(
        "the side without the hole",
        r["flags"][0] == BELOW and not r["marks"][0] and r["polygons"][0].area > 59999,
        r["flags"],
    )


def T_hand(shape):
    """0 for shapes that equal their mirror image."""
    from shapely import affinity

    m = affinity.scale(shape, -1, 1)
    c = shape.centroid
    best = min(
        shape.symmetric_difference(
            affinity.rotate(
                affinity.translate(m, c.x - m.centroid.x, c.y - m.centroid.y), a, origin=c
            )
        ).area
        for a in np.arange(0, 360, 0.5)
    )

    return best / shape.area


def outlines(rng):
    r = run([moved(rebate, anywhere(rng, 100))], face=True)
    check(
        "outline of the face",
        abs(r["polygons"][0].area - 290 * 200) < 1 and mark_length(r["marks"][0]) < 1,
        r["polygons"][0].area,
    )
    slanted = moved(plate(SHAPES["L with holes"], 18, rng, 2.0), anywhere(rng, 100))
    r = run([slanted, slanted[::-1]])
    check(
        "slanted edges as in FlatPlates",
        list(r["state"]) == [SLANTED] * 2
        and len(r["polygons"]) == 1
        and abs(r["polygons"][0].area - SHAPES["L with holes"].area) < 1,
    )
    r = run([plate(Polygon(ring(0, 0, 10)), 300), plate(box(0, 0, 50, 50), 50)])
    check("rod and cube", list(r["state"]) == [BAR, PLATE], r["state"])
    r = run([plate(Polygon(ring(0, 0, 10)), 300)], face=True)
    check(
        "the end of a rod",
        r["part"][0] == 0 and abs(r["polygons"][0].area - Polygon(ring(0, 0, 10)).area) < 0.1,
    )
    one = [plate(L, 18)[0]]
    r = run([moved(one, anywhere(rng, 100))])
    check(
        "a single surface",
        r["part"][0] == 0 and r["thickness"][0] == 0 and congruent(r["polygons"][0], L),
        r["state"],
    )


def lofted(low, high, t):
    """Solid between two outlines with the same points, low at z = -t and high at z = 0; the first ring is the outer one."""
    low, high = [[np.array(r, float) for r in side] for side in (low, high)]

    def lift(r, z):
        return np.column_stack([r, np.full(len(r), z)])

    up = np.array([[0, 0, 1.0]])
    faces = [
        (1, [lift(r, 0.0) for r in high], lift(high[0][:1], 0.0), up),
        (1, [lift(r, -t) for r in low], lift(low[0][:1], -t), -up),
    ]

    for k, (b, h) in enumerate(zip(low, high)):
        way = 1 if Polygon(b).exterior.is_ccw == (k == 0) else -1

        for i in range(len(b)):
            j = (i + 1) % len(b)

            if min(np.hypot(*(b[j] - b[i])), np.hypot(*(h[j] - h[i]))) < 0.01:
                continue

            wall = np.array([(*b[i], -t), (*b[j], -t), (*h[j], 0), (*h[i], 0)])
            n = way * np.cross(wall[1] - wall[0], wall[3] - wall[0])
            faces.append((1, [wall], wall[:1], n[None] / np.linalg.norm(n)))

    return faces


def with_hole(solid, face, rim, walls):
    """The solid with a hole in one of its flat faces: rim on that face, walls = the faces of the hole."""
    f = solid[face]

    return [*solid[:face], (f[0], [*f[1], rim], f[2], f[3]), *solid[face + 1 :], *walls]


def box_pocket(x, y, w, h, top, floor):
    """Rim and faces of a square pocket from z = top to z = floor, open towards top."""
    way = 1 if top > floor else -1
    a = np.array([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], float)
    rim, low = np.column_stack([a, np.full(4, top)]), np.column_stack([a, np.full(4, floor)])
    walls = [(1, [low], low[:1], np.array([[0, 0, way]], float))]

    for i in range(4):
        j, inside = (
            (i + 1) % 4,
            np.array([[*(np.array([x + w / 2, y + h / 2]) - (a[i] + a[(i + 1) % 4]) / 2), 0]]),
        )
        walls.append(
            (
                1,
                [np.array([rim[i], rim[j], low[j], low[i]])],
                rim[i : i + 1],
                inside / np.linalg.norm(inside),
            )
        )

    return rim, walls


def countersink(x, y, r, wide, t, depth):
    """A hole of radius r through the plate with a cone of radius `wide` at the top: (upper rim, lower rim, faces)."""

    def circle(q, z):
        return np.array([(*p, z) for p in ring(x, y, q)], float)

    upper, middle, lower = circle(wide, 0.0), circle(r, -depth), circle(r, -t)
    out = np.array([[x, y, 0.0]]) - circle(1, 0.0)
    cone = out * depth + [0, 0, wide - r]

    def around(a, b, n):
        return (
            0,
            [np.vstack([a, a[:1], b[:1], b[::-1]])],
            (a[::7] + b[::7]) / 2,
            n[::7] / np.linalg.norm(n[::7], axis=1)[:, None],
        )

    return upper, lower, [around(middle, upper, cone), around(lower, middle, out)]


def slants(r_or_solids, **how):
    """The largest angle of the slanted edges of every body."""
    h = lib.on_bodies_new()

    for s in r_or_solids:
        loops, edges = [loop for f in s for loop in f[1]], edges_of(s)
        lib.on_bodies_add(
            h,
            len(s),
            ptr(ints([f[0] for f in s])),
            ptr(ints([len(f[1]) for f in s])),
            ptr(ints([len(loop) for loop in loops])),
            ptr(dbls(loops)),
            ptr(ints([len(f[2]) for f in s])),
            ptr(dbls([f[2] for f in s])),
            ptr(dbls([f[3] for f in s])),
            len(edges),
            ptr(ints([len(e) for e in edges])),
            ptr(dbls(edges)),
        )

    plates = lib.on_bodies_solve(h, None, 0.01, 0.1, 0, 0, 0, 10)
    out = np.zeros(len(r_or_solids))
    check("slants", lib.on_bodies_slants(plates, ptr_of(out)) == 0)
    lib.on_plates_destroy(plates)
    lib.on_bodies_destroy(h)

    return out


def angle_of(low, high, t):
    """The largest angle of the edges from upright, from both outlines."""
    worst = 0

    for b, h in zip(low, high):
        b, h = np.array(b, float), np.array(h, float)

        for i in range(len(b)):
            j = (i + 1) % len(b)

            if min(np.hypot(*(b[j] - b[i])), np.hypot(*(h[j] - h[i]))) > 0.01:
                d = (b[j] - b[i]) / np.hypot(*(b[j] - b[i]))
                e = h[i] - b[i]
                worst = max(worst, math.degrees(math.atan(abs(d[0] * e[1] - d[1] * e[0]) / t)))

    return worst


def slanted_edges(rng):
    """Slanted edges are no engravings, pockets beside them are."""
    data = json.loads(pathlib.Path(__file__).with_name("slanted_plates.json").read_text())[
        "plates"
    ]  # Research: IBOIS, EPFL

    for p in data:
        solid = lofted(p["bottom"], p["top"], p["thickness"])
        # the shadow of the whole body: both flat sides and all walls
        whole = unary_union(
            [Polygon(side[0], side[1:]).buffer(0) for side in (p["bottom"], p["top"])]
            + [Polygon(f[1][0][:, :2]).buffer(0) for f in solid[2:]]
        )

        for mesh in (False, True):
            name = p["name"] + (" as mesh" if mesh else "")
            r = run([moved(solid, anywhere(rng, 5000)) for _ in range(3)], mesh=mesh)
            check(
                name + ", one part",
                len(r["polygons"]) == 1 and abs(r["thickness"][0] - p["thickness"]) < 0.02,
                (r["state"], r["part"], r["thickness"]),
            )
            check(
                name + ", nothing to engrave",
                not any(len(m) for m in r["marks"]) and not (r["flags"] & BELOW).any(),
                (mark_length(r["marks"][0]), r["flags"]),
            )
            check(
                name + ", outline",
                abs(r["polygons"][0].area - whole.area) < 0.01 * whole.length,
                (r["polygons"][0].area, whole.area),
            )

        angle, want = slants([solid])[0], angle_of(p["bottom"], p["top"], p["thickness"])
        check(p["name"] + ", angle", abs(angle - want) < 0.1, (angle, want))
        # the same plate with a pocket in a free place of its upper, its lower and both sides
        both = (
            Polygon(p["top"][0], p["top"][1:])
            .buffer(0)
            .intersection(Polygon(p["bottom"][0], p["bottom"][1:]).buffer(0))
        )
        size = min(30.0, 0.8 * shapely.maximum_inscribed_circle(both).length)
        at, t = (
            np.array(shapely.maximum_inscribed_circle(both).coords[0]) - size / 2,
            p["thickness"],
        )
        above, below = (
            box_pocket(*at, size, size, 0.0, -0.3 * t),
            box_pocket(*at, size, size, -t, -0.7 * t),
        )

        for name, holes, flag in (
            ("pocket", [(0, above)], 0),
            ("pockets on both sides", [(0, above), (1, below)], BELOW),
        ):
            body = solid

            for face, (rim, walls) in holes:
                body = with_hole(body, face, rim, walls)

            for mesh in (False, True):
                r = run([moved(body, anywhere(rng, 5000))], mesh=mesh)
                check(
                    f"{p['name']}, {name}{' as mesh' if mesh else ''}",
                    abs(mark_length(r["marks"][0]) - 4 * size) < 0.5
                    and (r["flags"][0] & BELOW) == flag,
                    (mark_length(r["marks"][0]), 4 * size, r["flags"]),
                )

    # a plain slab with one leaning side: rebate, chamfer, rounded edge, groove and countersink
    for name, across_, t, marks, angle, flag in (
        (
            "leaning side",
            [(0, 0), (300, 0), (280, 18), (0, 18)],
            18,
            0,
            math.degrees(math.atan(20 / 18)),
            0,
        ),
        (
            "undercut side",
            [(0, 0), (280, 0), (300, 18), (0, 18)],
            18,
            0,
            math.degrees(math.atan(20 / 18)),
            0,
        ),
        (
            "parallel sides",
            [(0, 0), (280, 0), (300, 18), (20, 18)],
            18,
            0,
            math.degrees(math.atan(20 / 18)),
            0,
        ),
        (
            "rebate and leaning side",
            [(0, 0), (300, 0), (290, 18), (30, 18), (30, 9), (0, 9)],
            18,
            200,
            math.degrees(math.atan(10 / 18)),
            0,
        ),
        (
            "rebate in a leaning side",
            [(0, 0), (300, 0), (294, 9), (260, 9), (260, 18), (0, 18)],
            18,
            400,
            math.degrees(math.atan(6 / 9)),
            0,
        ),
        (
            "groove and leaning side",
            [(0, 0), (300, 0), (280, 18), (160, 18), (160, 10), (140, 10), (140, 18), (0, 18)],
            18,
            400,
            math.degrees(math.atan(20 / 18)),
            0,
        ),
        (
            "V groove and leaning side",
            [(0, 0), (300, 0), (280, 18), (160, 18), (150, 6), (140, 18), (0, 18)],
            18,
            600,
            math.degrees(math.atan(20 / 18)),
            0,
        ),
        (
            "groove and chamfer",
            [
                (0, 0),
                (300, 0),
                (300, 14),
                (296, 18),
                (160, 18),
                (160, 10),
                (140, 10),
                (140, 18),
                (0, 18),
            ],
            18,
            400,
            0,
            0,
        ),
        (
            "groove and rounded edge",
            [
                (0, 0),
                (300, 0),
                *[
                    (290 + 10 * math.cos(a), 8 + 10 * math.sin(a))
                    for a in np.linspace(0, math.pi / 2, 5)
                ],
                (160, 18),
                (160, 10),
                (140, 10),
                (140, 18),
                (0, 18),
            ],
            18,
            400,
            0,
            0,
        ),
    ):
        solid = across(across_, 200)

        for mesh in (False, True):
            r = run([moved(solid, anywhere(rng, 500))], mesh=mesh)
            check(
                name + (" as mesh" if mesh else ""),
                abs(mark_length(r["marks"][0]) - marks) < 0.5 and r["flags"][0] & BELOW == flag,
                (mark_length(r["marks"][0]), marks, r["flags"], r["state"]),
            )

        got = slants([moved(solid, anywhere(rng, 500))])[0]
        check(name + ", angle", abs(got - angle) < 0.1, (got, angle))

    # a disc with a finely rounded edge from its lower side up, as a mesh, and a pocket: a flat cone
    # with a steep rim
    n, a = 96, np.linspace(0, 2 * math.pi, 96, endpoint=False)
    rows = [(300 - 30 * (k / 12) ** 2, 30 * k / 12 - 30) for k in range(13)] + [(100, 0), (90, -8)]
    points = np.vstack(
        [np.column_stack([q * np.cos(a), q * np.sin(a), np.full(n, z)]) for q, z in rows]
        + [[(0, 0, -30), (0, 0, -8)]]
    )
    corners = [(len(points) - 2, (i + 1) % n, i) for i in range(n)] + [
        (len(rows) * n - n + i, len(rows) * n - n + (i + 1) % n, len(points) - 1) for i in range(n)
    ]

    for k in range(len(rows) - 1):
        for i in range(n):
            j = (i + 1) % n
            corners += [
                (k * n + i, k * n + j, k * n + n + j),
                (k * n + i, k * n + n + j, k * n + n + i),
            ]

    r = run([(points, ints(corners))], mesh=True)
    want = Polygon(ring(0, 0, 100)).length + Polygon(ring(0, 0, 90)).length
    check(
        "rounded edge from below",
        abs(mark_length(r["marks"][0]) - want) < 0.5 and not r["flags"][0] & BELOW,
        (mark_length(r["marks"][0]), want, r["flags"]),
    )

    for name, solid in (
        ("upright plate", plate(box(0, 0, 300, 200), 18)),
        ("slanted plate", plate(box(0, 0, 300, 200), 18, None, 5.0)),
    ):
        upper, lower, walls = countersink(100, 90, 4, 9, 18, 5)
        r = run(
            [moved(with_hole(with_hole(solid, 0, upper, walls), 1, lower, []), anywhere(rng, 500))]
        )
        check(
            name + " with a countersink",
            abs(mark_length(r["marks"][0]) - Polygon(ring(0, 0, 9)).length) < 0.5
            and not r["flags"][0] & BELOW
            and len(r["polygons"][0].interiors) == 1,
            (mark_length(r["marks"][0]), r["flags"], r["state"]),
        )


def units(rng):
    for scale, tol, reach in ((0.001, 1e-5, 1e3), (1 / 25.4, 4e-4, 1e4), (1, 0.01, 1e6)):
        r = run(
            [moved(CASES["groove"][0], anywhere(rng, reach, scale)) for _ in range(3)],
            tolerance=tol,
            equal=0.1 * scale,
        )
        check(
            f"scale {scale}",
            len(r["polygons"]) == 1
            and abs(r["polygons"][0].area / scale**2 - 60000) < 20
            and abs(mark_length(r["marks"][0]) / scale - 400) < 1,
            (r["state"], r["part"]),
        )


def speed(rng):
    n = 100 if "--quick" in sys.argv else 500
    names = list(CASES)  # the hole with a floor and the drilled one have the same edges here
    solids = [moved(CASES[names[i % 6]][0], anywhere(rng, 5000)) for i in range(n)]

    for mesh in (False, True):
        if mesh:
            solids = [s for i, s in enumerate(solids) if names[i % 6] != "drilled"]

        start = time.perf_counter()
        r = run(solids, mesh=mesh)
        took = time.perf_counter() - start
        check("speed", len(r["polygons"]) == 5 and took < 8, (len(r["polygons"]), took))
        print(
            f"  {len(solids)} bodies{' as meshes' if mesh else ''}: {took:.2f} s with the time of the test"
        )


rng = random.Random(7)

for test in (pockets, rims, depth_counts, chosen_side, outlines, slanted_edges, units, speed):
    test(rng)

print("bodies:", "all checks passed" if T.bad == 0 else f"{T.bad} failed")
sys.exit(1 if T.bad else 0)
