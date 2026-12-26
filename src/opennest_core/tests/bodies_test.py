"""Tests of bodies that are no plain plates: pockets, holes in the edge, meshes, a chosen side (part of the nfp_nest library).

    python bodies_test.py path/to/nfp_nest.so [--quick]

Bodies with known outline, thickness and marks, turned and moved at random, once as faces and once as a mesh of triangles.
"""
import ctypes as C
import math
import random
import sys
import time

import numpy as np
import shapely
from shapely.geometry import LineString, Point, Polygon, box
from shapely.ops import unary_union

import plates_test as T
from plates_test import L, SHAPES, across, anywhere, check, dbls, drilled, ints, lib, moved, plate, ring, side_hole

PLATE, SLANTED, BAR, BODY = 0, 1, 6, 7
BELOW, NOT_FOUND, TURNED = 1, 2, 4
P = C.c_void_p
lib.on_bodies_new.restype = lib.on_bodies_solve.restype = P
lib.on_bodies_destroy.argtypes = [P]
lib.on_bodies_add.argtypes = [P, C.c_int] + [P] * 7 + [C.c_int, P, P]
lib.on_bodies_add_mesh.argtypes = [P, C.c_int, P, C.c_int, P, C.c_double]
lib.on_bodies_side_up.argtypes = [P, C.c_int, C.c_int, P, P]
lib.on_bodies_solve.argtypes = [P, P, C.c_double, C.c_double, C.c_int, C.c_double, C.c_double, C.c_double]
lib.on_bodies_counts.argtypes, lib.on_bodies_marks.argtypes, lib.on_bodies_sides.argtypes = [P] * 2, [P] * 5, [P] * 6


def ptr(v):
    return np.append(v, v.dtype.type(0)).ctypes.data_as(P)


def edges_of(solid):
    out = {}
    for f in solid:
        for l in f[1]:
            for a, b in zip(l, np.roll(l, -1, 0)):
                key = tuple(sorted((tuple(np.round(a, 4)), tuple(np.round(b, 4)))))
                out.setdefault(key, [np.array([a, b]), set()])[1].add(id(f))
    return [e for e, faces in out.values() if len(faces) > 1]


def triangles(solid):
    """Points and corners of a mesh of the solid. Curved faces of the test bodies are strips between two loops."""
    points, corners = [], []
    for planar, loops, _, normals in solid:
        if planar:
            z = normals[0] / np.linalg.norm(normals[0])
            x = np.cross(z, [0, 0, 1] if abs(z[2]) < 0.9 else [0, 1, 0]); x /= np.linalg.norm(x)
            y, o = np.cross(z, x), loops[0][0]
            flat = [np.column_stack([(l - o) @ x, (l - o) @ y]) for l in loops]
            big = max(range(len(flat)), key=lambda i: Polygon(flat[i]).area)
            region = Polygon(flat[big], [r for i, r in enumerate(flat) if i != big])
            own = {tuple(np.round(q, 7)): p for r, l in zip(flat, loops) for q, p in zip(r, l)}
            for t in shapely.constrained_delaunay_triangles(region).geoms:
                c = np.array(shapely.geometry.polygon.orient(t).exterior.coords)[:3]
                corners.append(range(len(points), len(points) + 3))
                points += [own[tuple(np.round(q, 7) + 0.0)] for q in c]
        else:
            l, n = loops[0], len(loops[0]) // 2
            for i in range(n - 1):
                a, b, c, d = l[i], l[i + 1], l[-2 - i], l[-1 - i]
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
            p, c = s if isinstance(s, tuple) else triangles(s)      # a mesh or a body
            lib.on_bodies_add_mesh(h, len(p), ptr(p.reshape(-1)), len(c), ptr(c.reshape(-1)), tolerance)
        else:
            loops, edges = [l for f in s for l in f[1]], edges_of(s)
            lib.on_bodies_add(h, len(s), ptr(ints([f[0] for f in s])), ptr(ints([len(f[1]) for f in s])), ptr(ints([len(l) for l in loops])), ptr(dbls(loops)),
                              ptr(ints([len(f[2]) for f in s])), ptr(dbls([f[2] for f in s])), ptr(dbls([f[3] for f in s])),
                              len(edges), ptr(ints([len(e) for e in edges])), ptr(dbls(edges)))
        if sides and sides[k]:
            point, normal = sides[k]
            lib.on_bodies_side_up(h, k, (point is not None) + 2 * (normal is not None), None if point is None else ptr(np.array(point, float)),
                                  None if normal is None else ptr(np.array(normal, float)))
    plates = lib.on_bodies_solve(h, None if kinds is None else ptr(ints(kinds)), tolerance, equal, int(face), 0, 0, gap)
    lib.on_bodies_destroy(h)
    n4 = ints([0] * 4)
    lib.on_plates_counts(plates, n4.ctypes.data)
    parts, groups, rings, points = map(int, n4)
    n = len(solids)
    state, part, thick, move = ints([0] * n), ints([0] * n), np.zeros(n), np.zeros((n, 4, 4))
    lib.on_plates_solids(plates, state.ctypes.data, part.ctypes.data, thick.ctypes.data, move.ctypes.data)
    counts, sizes, xy = ints([0] * parts), ints([0] * rings), np.zeros((points, 2))
    lib.on_plates_parts(plates, None, None, counts.ctypes.data, sizes.ctypes.data, None, None, xy.ctypes.data, None)
    lib.on_bodies_counts(plates, n4.ctypes.data)
    m, mp, sl, sp = map(int, n4)
    mc, ms, me, mxy = ints([0] * parts), ints([0] * m), ints([0] * m), np.zeros((mp, 2))
    lib.on_bodies_marks(plates, *[ptr_of(v) for v in (mc, ms, me, mxy)])
    flags, normal, lc, ls, lxyz = ints([0] * n), np.zeros((n, 3)), ints([0] * n), ints([0] * sl), np.zeros((sp, 3))
    lib.on_bodies_sides(plates, *[ptr_of(v) for v in (flags, normal, lc, ls, lxyz)])
    lib.on_plates_destroy(plates)
    def split(per, sizes, data):
        ends = np.cumsum(sizes)[:-1] if len(sizes) else []
        items = iter(np.split(data, ends) if len(sizes) else [])
        return [[next(items) for _ in range(c)] for c in per]
    polygons = [Polygon(r[0], r[1:]) for r in split(counts, sizes, xy)]
    return dict(state=state, part=part, thickness=thick, move=move, polygons=polygons, marks=split(mc, ms, mxy), flags=flags, normal=normal, sides=split(lc, ls, lxyz))


def ptr_of(v):
    return v.ctypes.data_as(P)


def mark_length(marks):
    return sum(LineString(m).length for m in marks)


def congruent(a, b):
    return abs(a.area - b.area) < 1e-3 * a.area ** 0.5 and abs(a.length - b.length) < 0.02


rebate = across([(0, 0), (300, 0), (300, 9), (290, 9), (290, 18), (0, 18)], 200)
groove = across([(0, 0), (300, 0), (300, 18), (160, 18), (160, 10), (140, 10), (140, 18), (0, 18)], 200)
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
                continue                        # the cone of the test body is no strip
            solids = [moved(solid, anywhere(rng, 5000)) for _ in range(4)]
            r = run(solids, mesh=mesh)
            ok = list(r["state"]) == [BODY] * 4 and len(r["polygons"]) == 1
            check(name, ok, (r["state"], r["part"]))
            if not ok:
                continue
            check(name, abs(r["polygons"][0].area - area) < 1 and np.allclose(r["thickness"], t, atol=0.02), (r["polygons"][0].area, r["thickness"]))
            check(name + ", marks", abs(mark_length(r["marks"][0]) - marks) < 0.5, (mark_length(r["marks"][0]), marks))
            check(name + ", nothing below", not (r["flags"] & BELOW).any())
            box_ = r["polygons"][0].bounds
            check(name + ", long side along x", abs(box_[2] - box_[0] - 300) < 0.05)
            # every body lies on its outline, with its marks where they are
            for k, s in enumerate(solids):
                m = r["move"][k]
                p = np.vstack([l for f in s for l in f[1]]) @ m[:3, :3].T + m[:3, 3]
                check(name + ", move", np.linalg.det(m[:3, :3]) > 0.999999 and abs(p[:, 2].min()) < 0.02 and abs(p[:, 2].max() - t) < 0.02
                      and max(r["polygons"][0].distance(Point(q)) for q in p[:, :2]) < 0.05)
                up = r["normal"][k] @ m[:3, :3].T
                check(name + ", up", up[2] > 0.999999, up)


def round_pocket(top, floor, step=0.0):
    """A plate with a blind hole as triangles, its upper rim and its floor (smaller by `step`) divided in their own ways."""
    a, b = (np.array([(100 + r * math.cos(2 * math.pi * i / n), 90 + r * math.sin(2 * math.pi * i / n)) for i in range(n)]) for n, r in ((top, 10), (floor, 10 - step)))
    points, corners = [], []

    def add(three):
        corners.append(range(len(points), len(points) + 3))
        points.extend(three)

    box_ = np.array([(0, 0), (300, 0), (300, 200), (0, 200)], float)
    for region, z, way in ((Polygon(box_, [a]), 18, 1), (Polygon(b), 8, 1), (Polygon(box_), 0, -1)):
        for t in shapely.constrained_delaunay_triangles(region).geoms:
            add([(x, y, z) for x, y in shapely.geometry.polygon.orient(t).exterior.coords[:3]][::way])
    for p, q in zip(box_, np.roll(box_, -1, 0)):
        add([(*p, 0), (*q, 0), (*q, 18)]); add([(*p, 0), (*q, 18), (*p, 18)])
    i = k = 0
    while i < top or k < floor:                 # the wall
        if k == floor or (i < top and (i + 1) / top <= (k + 1) / floor):
            add([(*a[(i + 1) % top], 18), (*a[i % top], 18), (*b[k % floor], 8)]); i += 1
        else:
            add([(*b[k % floor], 8), (*b[(k + 1) % floor], 8), (*a[i % top], 18)]); k += 1
    return np.array(points, float), ints([list(c) for c in corners])


def rims(rng):
    for top, floor, step, marks in ((24, 24, 0, RING), (24, 17, 0, RING), (30, 40, 0, RING), (24, 24, 4, 1.6 * RING), (24, 17, 4, 1.6 * RING)):
        p, c = round_pocket(top, floor, step)
        r = run([(p, c)], mesh=True)
        check(f"rims of {top} and {floor} lines, step {step}", abs(mark_length(r["marks"][0]) - marks) < 2.0, (mark_length(r["marks"][0]), marks))


def depth_counts(rng):
    deep = [(f[0], [np.where(np.isclose(l[:, 2:], -10), l * [1, 1, 1.2], l) for l in f[1]], f[2], f[3]) for f in drilled("floor")]
    r = run([moved(drilled("floor"), anywhere(rng, 500)), moved(deep, anywhere(rng, 500)), moved(drilled("floor"), anywhere(rng, 500))])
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
            solids += [[*s[len(s) // 2:], *s[:len(s) // 2]] for s in solids] + [s[::-1] for s in solids]
            r = run(solids, mesh=mesh)
            check(name + ", one part", len(r["polygons"]) == 1 and congruent(r["polygons"][0], shape), (r["part"], mesh))
            for k in range(5):
                if handed:
                    check(name + ", same side in any order", all(r["normal"][k] @ r["normal"][k + j] > 0.999 for j in (5, 10)), mesh)
    a, b = plate(L, 18), moved(plate(L, 18), anywhere(rng, 100, mirror=True))
    r = run([a, b])
    check("left and right are one part", len(r["polygons"]) == 1 and list(r["flags"] & TURNED) == [0, TURNED], (r["part"], r["flags"]))
    r = run([a, moved(a, anywhere(rng, 100)), moved(a, anywhere(rng, 100))])
    check("nothing turned", len(r["polygons"]) == 1 and not r["flags"].any(), r["flags"])
    how = anywhere(rng, 900)
    s = moved(a, how)
    for up, face in ((1, a[0]), (-1, a[1])):
        n, p = np.array([0, 0, up]) @ how[0].T, np.array([20, 100, 0 if up > 0 else -18]) @ how[0].T + how[1]
        for mesh in (False, True):
            by = run([s] * 4, [(p, None), (None, n), (p, n), (p + 3 * n, None)], mesh=mesh)
            check("choice", all(v @ n > 0.999 for v in by["normal"]) and len(by["polygons"]) == 1 and not by["flags"].any(), (up, mesh, by["normal"] @ n))
    r = run([a, a, b], [((20, 100, 0), None), ((20, 100, -18), None), None])
    check("other side chosen = other part", r["part"][0] != r["part"][1], r["part"])
    r = run([s], [(None, how[0] @ np.array([0.6, 0, 0.8]))])
    check("no flat side there", r["flags"][0] == NOT_FOUND and r["state"][0] == PLATE)
    r = run([drilled("floor")], [((50, 50, -18), None)])
    check("the side without the hole", r["flags"][0] == BELOW and not r["marks"][0] and r["polygons"][0].area > 59999, r["flags"])


def T_hand(shape):
    """0 for shapes that equal their mirror image."""
    from shapely import affinity
    m = affinity.scale(shape, -1, 1)
    c = shape.centroid
    best = min(shape.symmetric_difference(affinity.rotate(affinity.translate(m, c.x - m.centroid.x, c.y - m.centroid.y), a, origin=c)).area for a in np.arange(0, 360, 0.5))
    return best / shape.area


def outlines(rng):
    r = run([moved(rebate, anywhere(rng, 100))], face=True)
    check("outline of the face", abs(r["polygons"][0].area - 290 * 200) < 1 and mark_length(r["marks"][0]) < 1, r["polygons"][0].area)
    slanted = moved(plate(SHAPES["L with holes"], 18, rng, 2.0), anywhere(rng, 100))
    r = run([slanted, slanted[::-1]])
    check("slanted edges as in FlatPlates", list(r["state"]) == [SLANTED] * 2 and len(r["polygons"]) == 1 and abs(r["polygons"][0].area - SHAPES["L with holes"].area) < 1)
    r = run([plate(Polygon(ring(0, 0, 10)), 300), plate(box(0, 0, 50, 50), 50)])
    check("rod and cube", list(r["state"]) == [BAR, PLATE], r["state"])
    r = run([plate(Polygon(ring(0, 0, 10)), 300)], face=True)
    check("the end of a rod", r["part"][0] == 0 and abs(r["polygons"][0].area - Polygon(ring(0, 0, 10)).area) < 0.1)
    one = [plate(L, 18)[0]]
    r = run([moved(one, anywhere(rng, 100))])
    check("a single surface", r["part"][0] == 0 and r["thickness"][0] == 0 and congruent(r["polygons"][0], L), r["state"])


def units(rng):
    for scale, tol, reach in ((0.001, 1e-5, 1e3), (1 / 25.4, 4e-4, 1e4), (1, 0.01, 1e6)):
        r = run([moved(CASES["groove"][0], anywhere(rng, reach, scale)) for _ in range(3)], tolerance=tol, equal=0.1 * scale)
        check(f"scale {scale}", len(r["polygons"]) == 1 and abs(r["polygons"][0].area / scale ** 2 - 60000) < 20
              and abs(mark_length(r["marks"][0]) / scale - 400) < 1, (r["state"], r["part"]))


def speed(rng):
    n = 100 if "--quick" in sys.argv else 500
    names = list(CASES)                         # the hole with a floor and the drilled one have the same edges here
    solids = [moved(CASES[names[i % 6]][0], anywhere(rng, 5000)) for i in range(n)]
    for mesh in (False, True):
        if mesh:
            solids = [s for i, s in enumerate(solids) if names[i % 6] != "drilled"]
        start = time.perf_counter()
        r = run(solids, mesh=mesh)
        took = time.perf_counter() - start
        check("speed", len(r["polygons"]) == 5 and took < 8, (len(r["polygons"]), took))
        print(f"  {len(solids)} bodies{' as meshes' if mesh else ''}: {took:.2f} s with the time of the test")


rng = random.Random(7)
for test in (pockets, rims, depth_counts, chosen_side, outlines, units, speed):
    test(rng)
print("bodies:", "all checks passed" if T.bad == 0 else f"{T.bad} failed")
sys.exit(1 if T.bad else 0)
