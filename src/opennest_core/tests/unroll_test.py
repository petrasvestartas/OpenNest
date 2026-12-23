"""Tests of unrolling in the OpenNest core (part of the nfp_nest library).

    python unroll_test.py path/to/nfp_nest.so [--quick] [--shapes FOLDER]

Bodies with known flat patterns: cylinder, cylinder cut at a slant (a sine curve), cone with its tip, a cone cut out
round its tip, cylinders over free curves, the tangent surface of a space curve, polygons with holes, box, folded plate,
curved fold, plate with thickness. Then: a sphere is refused; the same body in mm, m and inches, moved and turned, with
its parameters reversed or swapped; things drawn on a face; odd input. --shapes unrolls every *_surfaces.json and
*_solids.json of a folder (the format of unroll_io.py) and prints what was measured.
"""
import math
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import unroll_io as io

ARGS = [a for a in sys.argv[1:] if not a.startswith("--")]
QUICK = "--quick" in sys.argv
SHAPES = sys.argv[sys.argv.index("--shapes") + 1] if "--shapes" in sys.argv else None
UNROLLED, DOUBLE_CURVED, SINGULAR, BAD_FACE, IN_PLATE, NO_PLATE = range(6)
OUTLINE, HOLE, CREASE, SECOND_FACE, RULING = range(5)
bad = 0

lib = io.load(ARGS[0])


def check(name, ok, note=""):
    global bad
    if not ok:
        bad += 1
        print(f"  FAIL {name} {note}")


def near(a, b, rel=1e-7, floor=0.0):
    return abs(a - b) <= rel * max(abs(a), abs(b)) + floor


def run(faces, joints=(), carried=(), **settings):
    return io.unroll(lib, faces, joints, carried, **settings)


# ---- surfaces ------------------------------------------------------------------------------------------

def surface(degree, knots_u, knots_v, grid, loops=None):
    """grid[i][j] = (x, y, z, w). Without loops: the whole surface."""
    grid = np.asarray(grid, float)
    face = {"degree": list(degree), "count": [grid.shape[0], grid.shape[1]], "knots_u": list(knots_u), "knots_v": list(knots_v),
            "points": grid.reshape(-1, 4).tolist()}
    u0, u1, v0, v1 = knots_u[degree[0]], knots_u[grid.shape[0]], knots_v[degree[1]], knots_v[grid.shape[1]]
    face["loops"] = loops if loops is not None else [[[u0, v0], [u1, v0], [u1, v1], [u0, v1]]]
    return face


def arc_points(radius, angle, start=0.0):
    """A circular arc of at most 180 degrees as one rational quadratic piece: 3 points x, y, w."""
    a0, a1, half = start, start + angle, angle / 2
    middle = radius / math.cos(half)
    return [(radius * math.cos(a0), radius * math.sin(a0), 1.0), (middle * math.cos(a0 + half), middle * math.sin(a0 + half), math.cos(half)),
            (radius * math.cos(a1), radius * math.sin(a1), 1.0)]


def circle_points(radius, angle=2 * math.pi, pieces=4, start=0.0):
    """A circle or arc in `pieces` rational quadratic pieces: points x, y, w and its knots."""
    points, knots = [], [0.0, 0.0, 0.0]
    for k in range(pieces):
        points += arc_points(radius, angle / pieces, start + k * angle / pieces)[0 if k == 0 else 1:]
        knots += [(k + 1) / pieces] * 2
    return points, knots + [1.0]


def cylinder(radius, height, angle=2 * math.pi, pieces=4):
    ring, knots = circle_points(radius, angle, pieces)
    return surface((2, 1), knots, [0, 0, 1, 1], [[(x, y, 0.0, w), (x, y, height, w)] for x, y, w in ring])


def cone(radius, height):
    ring, knots = circle_points(radius)
    return surface((2, 1), knots, [0, 0, 1, 1], [[(x, y, 0.0, w), (0.0, 0.0, height, w)] for x, y, w in ring])


def sphere(radius, v_angle=math.pi):
    """Turned half circle; v_angle pi = the whole sphere with two poles."""
    ring, knots_u = circle_points(radius)
    half, knots_v = circle_points(radius, v_angle, 2, -math.pi / 2)     # distance from the axis, height, weight
    grid = [[(x / radius * away, y / radius * away, height, w * hw) for away, height, hw in half] for x, y, w in ring]
    return surface((2, 2), knots_u, knots_v, grid)


def bernstein(degree, t):
    return np.array([math.comb(degree, i) * t ** i * (1 - t) ** (degree - i) for i in range(degree + 1)])


def bezier_patch(point, degree_u, degree_v):
    """The control points of the polynomial surface `point(u, v)` on the unit square, found from its values."""
    us, vs = np.linspace(0, 1, degree_u + 1), np.linspace(0, 1, degree_v + 1)
    bu, bv = np.array([bernstein(degree_u, t) for t in us]), np.array([bernstein(degree_v, t) for t in vs])
    values = np.array([[point(u, v) for v in vs] for u in us])
    control = np.einsum("ia,jb,abk->ijk", np.linalg.inv(bu), np.linalg.inv(bv), values)
    grid = np.concatenate([control, np.ones(control.shape[:2] + (1,))], axis=2)
    return surface((degree_u, degree_v), [0] * (degree_u + 1) + [1] * (degree_u + 1), [0] * (degree_v + 1) + [1] * (degree_v + 1), grid)


def cubic(control):
    control = np.asarray(control, float)
    return (lambda t: bernstein(3, t) @ control), (lambda t: 3 * bernstein(2, t) @ (control[1:] - control[:-1]))


def numeric_area(point, n=400):
    """Area of point(u, v) on the unit square from small triangles: an independent, coarse check."""
    grid = np.array([[point(i / n, j / n) for j in range(n + 1)] for i in range(n + 1)])
    a, b, c, d = grid[:-1, :-1], grid[1:, :-1], grid[1:, 1:], grid[:-1, 1:]
    return 0.5 * (np.linalg.norm(np.cross(b - a, c - a), axis=2).sum() + np.linalg.norm(np.cross(c - a, d - a), axis=2).sum())


def moved(faces, scale=1.0, turn=None, shift=(0, 0, 0)):
    """The same faces larger, turned and moved."""
    turn = np.eye(3) if turn is None else turn
    out = []
    for face in faces:
        f = dict(face)
        if face["degree"][0] == 0:
            f["loops"] = [(np.asarray(l) @ turn.T * scale + shift).tolist() for l in face["loops"]]
        else:
            p = np.asarray(face["points"], float)
            f["points"] = np.column_stack([p[:, :3] @ turn.T * scale + shift, p[:, 3]]).tolist()
        out.append(f)
    return out


def some_turn(seed):
    q, _ = np.linalg.qr(np.random.default_rng(seed).normal(size=(3, 3)))
    return q * np.sign(np.linalg.det(q))


def planar(loops):
    return {"degree": [0, 0], "loops": [np.asarray(l, float).tolist() for l in loops]}


# ---- reading a result ------------------------------------------------------------------------------------

def area(ring):
    x, y = np.asarray(ring).T
    return 0.5 * float(np.dot(x, np.roll(y, -1)) - np.dot(y, np.roll(x, -1)))


def length(line, closed=True):
    p = np.asarray(line)
    steps = np.diff(np.vstack([p, p[:1]]) if closed else p, axis=0)
    return float(np.linalg.norm(steps, axis=1).sum())


def lines(part, kind):
    return [l["points"] for l in part["lines"] if l["kind"] == kind]


def material(part):
    return sum(area(r) for r in lines(part, OUTLINE)) + sum(area(r) for r in lines(part, HOLE))


def clean(result, name, tolerance=None, faces=None):
    """Every face unrolled, and flat lengths and areas as in space, as far as the tolerance promises: paths get a tenth
    of it, and the chords of the outline shorten a curve by a small share of tolerance / size."""
    for k, f in enumerate(result["faces"]):
        if faces is not None and k not in faces:
            continue
        share = (tolerance or 1e-5 * f["size"]) / f["size"]
        check(name, f["state"] == UNROLLED, f"face {k} state {f['state']}")
        check(name, f["total_curvature"] < 1e-9 and f["closure"] <= 0.2 * share * f["size"], f"face {k} curvature {f['total_curvature']:.2e} closure {f['closure']:.2e}")
        check(name, f["length_error"] < 0.2 * share + 1e-10 and f["area_error"] < share + 1e-10, f"face {k} length {f['length_error']:.2e} area {f['area_error']:.2e}")


def to_long_edge(ring):
    """The ring turned and moved so that its longest edge runs from (0, 0) along x."""
    p = np.asarray(ring)
    steps = np.roll(p, -1, axis=0) - p
    k = int(np.argmax(np.linalg.norm(steps, axis=1)))
    d = steps[k] / np.linalg.norm(steps[k])
    q = (p - p[k]) @ np.array([[d[0], -d[1]], [d[1], d[0]]])
    return np.roll(q, -k, axis=0)


# ---- the bodies ------------------------------------------------------------------------------------------

def test_cylinder():
    r, h = 30.0, 80.0
    result = run([cylinder(r, h)])
    clean(result, "cylinder")
    ring = lines(result["parts"][0], OUTLINE)[0]
    check("cylinder", len(ring) == 4, f"{len(ring)} points for a rectangle")
    check("cylinder", near(area(ring), 2 * math.pi * r * h, 1e-9) and near(length(ring), 2 * (2 * math.pi * r + h), 1e-9), f"area {area(ring)}")
    check("cylinder", near(result["faces"][0]["area"], 2 * math.pi * r * h, 1e-10), "area in space")
    result = run([cylinder(r, h)], rulings=5)
    rulings = lines(result["parts"][0], RULING)
    check("cylinder rulings", len(rulings) == 5 and all(near(length(l, False), h, 1e-9) for l in rulings), f"{len(rulings)}")
    directions = [np.subtract(l[1], l[0]) / h for l in rulings]
    check("cylinder rulings", all(abs(abs(np.dot(d, directions[0])) - 1) < 1e-9 for d in directions), "not parallel")


def cut_cylinder_loop(r, h, low, slope, n, pieces=4, upper=False):
    """Loop of a full cylinder of height h below the plane z = low + slope * x (or above it), in its parameters."""
    def u_of(angle):                            # the parameter of the rational circle at an angle
        k = min(int(angle / (2 * math.pi / pieces)), pieces - 1)
        local, half = angle - k * 2 * math.pi / pieces, math.pi / pieces
        lo, hi = 0.0, 1.0
        for _ in range(60):                     # bisection on the angle of one rational piece from (1, 0)
            t = 0.5 * (lo + hi)
            x = (1 - t) ** 2 + 2 * t * (1 - t) * math.cos(half) + t * t * math.cos(2 * half)
            y = 2 * t * (1 - t) * math.sin(half) + t * t * math.sin(2 * half)
            lo, hi = (t, hi) if math.atan2(y, x) < local else (lo, t)
        return (k + 0.5 * (lo + hi)) / pieces
    cut = [[u_of(2 * math.pi * i / n) if i < n else 1.0, (low + slope * r * math.cos(2 * math.pi * i / n)) / h] for i in range(n + 1)]
    return cut + [[1.0, 1.0], [0.0, 1.0]] if upper else [[0.0, 0.0], [1.0, 0.0]] + cut[::-1]


def test_cut_cylinder():
    r, low, slope, h = 25.0, 40.0, 0.6, 100.0
    n = 180 if QUICK else 720
    face = cylinder(r, h)
    face["loops"] = [cut_cylinder_loop(r, h, low, slope, n)]
    tolerance = 1e-2                            # the sine curve then needs about 150 points
    result = run([face], tolerance=tolerance)
    clean(result, "cut cylinder", tolerance)
    ring = to_long_edge(lines(result["parts"][0], OUTLINE)[0])
    check("cut cylinder", near(np.linalg.norm(ring[1]), 2 * math.pi * r, 0, 0.2 * tolerance), "bottom edge")
    # The loop is a polygon in the parameters, so the area is known only up to its chords.
    check("cut cylinder", near(abs(area(ring)), 2 * math.pi * r * low, 3.0 / n ** 2), f"area {abs(area(ring))} for {2 * math.pi * r * low}")
    worst = 0.0
    for x, y in ring[2:]:                       # the points of the cut: a sine curve, the body seen from either side
        worst = max(worst, abs(abs(y) - (low + slope * r * math.cos(x / r))))
    chord = slope * r * (2 * math.pi / n) ** 2 / 8
    check("cut cylinder", worst < tolerance + 1.2 * chord, f"{worst:.2e} off the sine curve")
    check("cut cylinder", len(ring) < 240, f"{len(ring)} points kept of {n}")


def test_cone():
    r, h = 30.0, 40.0
    slant = math.hypot(r, h)
    result = run([cone(r, h)], rulings=6, tolerance=1e-3)
    clean(result, "cone", 1e-3)
    if not QUICK:                               # a millionth of a millimetre: lengths and areas to nine digits
        fine = run([cone(r, h)], tolerance=1e-6)
        clean(fine, "cone, fine", 1e-6)
        check("cone, fine", near(area(lines(fine["parts"][0], OUTLINE)[0]), math.pi * r * slant, 1e-8), "flat area")
    f = result["faces"][0]
    check("cone", near(f["area"], math.pi * r * slant, 1e-10), f"area in space {f['area']}")
    ring = np.asarray(lines(result["parts"][0], OUTLINE)[0])
    check("cone", near(area(ring), math.pi * r * slant, 1e-5), f"flat area {area(ring)}")
    steps = np.linalg.norm(np.roll(ring, -1, axis=0) - ring, axis=1)     # the tip lies between the two straight edges
    tip = ring[max(range(len(ring)), key=lambda k: min(steps[k - 1], steps[k]))]
    radii = np.linalg.norm(ring - tip, axis=1)
    on_arc = radii[radii > 1e-6]
    check("cone", np.abs(on_arc - slant).max() < 1e-3, f"arc points {np.abs(on_arc - slant).max():.2e} off the radius")
    ideal = 2 * math.pi * r / slant / (2 * math.acos(1 - 1e-3 / slant))
    check("cone", len(ring) < 2.5 * ideal + 4, f"{len(ring)} points, {ideal:.0f} needed")
    rulings = lines(result["parts"][0], RULING)
    check("cone rulings", len(rulings) == 6 and all(near(length(l, False), slant, 0, 2e-3) for l in rulings), f"{[length(l, False) for l in rulings]}")
    check("cone rulings", all(min(np.linalg.norm(np.asarray(l) - tip, axis=1)) < 1e-3 for l in rulings), "do not meet in the tip")


def test_cone_round_its_tip():
    """A cone as (u^2 - v^2, 2uv, c (u^2 + v^2)): its tip lies inside the parameter square, where both derivatives
    vanish. The face is a band that runs 320 degrees round the tip; straight parameter lines between its ends pass
    close to the tip."""
    c = 0.75
    face = bezier_patch(lambda u, v: np.array([(2 * u - 1) ** 2 - (2 * v - 1) ** 2, 2 * (2 * u - 1) * (2 * v - 1), c * ((2 * u - 1) ** 2 + (2 * v - 1) ** 2)]) * 50.0, 2, 2)
    n = 60 if QUICK else 240
    angles = np.radians(np.linspace(-80, 80, n + 1))
    inner, outer = 0.5, 1.0
    face["loops"] = [[[0.5 + 0.5 * outer * math.cos(a), 0.5 + 0.5 * outer * math.sin(a)] for a in angles]
                     + [[0.5 + 0.5 * inner * math.cos(a), 0.5 + 0.5 * inner * math.sin(a)] for a in angles[::-1]]]
    result = run([face], tolerance=1e-4)
    clean(result, "cone round its tip", 1e-4)
    f = result["faces"][0]
    # On the cone: slant length s = 50 rho^2 sqrt(1 + c^2), angle round the axis twice the parameter angle.
    s0, s1, sine = 50 * inner ** 2 * math.hypot(1, c), 50 * outer ** 2 * math.hypot(1, c), 1 / math.hypot(1, c)
    exact = 0.5 * (s1 ** 2 - s0 ** 2) * math.radians(320) * sine
    ring = lines(result["parts"][0], OUTLINE)[0]
    check("cone round its tip", near(f["area"], exact, 6.0 / n ** 2) and near(area(ring), exact, 6.0 / n ** 2), f"area {f['area']} flat {area(ring)} exact {exact}")


def free_cylinder_point(curve, direction):
    return lambda u, v: curve(u) + v * np.asarray(direction, float)


def test_free_cylinder():
    """A cubic pulled along a slanted direction: not rational, rulings along v."""
    curve, _ = cubic([(0, 0, 0), (40, 60, 0), (90, -30, 10), (120, 20, 0)])
    point = free_cylinder_point(curve, (10, 5, 70))
    result = run([bezier_patch(point, 3, 1)], rulings=3)
    clean(result, "free cylinder")
    if not QUICK:
        clean(run([bezier_patch(point, 3, 1)], tolerance=1e-6), "free cylinder, fine", 1e-6)
    check("free cylinder", near(result["faces"][0]["area"], numeric_area(point, 200 if QUICK else 400), 2e-5), "area against triangles")
    check("free cylinder", all(near(length(l, False), math.sqrt(10 ** 2 + 5 ** 2 + 70 ** 2), 1e-9) for l in lines(result["parts"][0], RULING)), "ruling length")


def tangent_point(curve, slope):
    return lambda u, v: curve(u) + (0.4 + 0.8 * v) * slope(u)


def test_tangent_surface():
    """The tangent surface of a twisted cubic: rulings are the tangents, they are no parameter lines in general
    position after the parameters are mixed."""
    curve, slope = cubic([(0, 0, 0), (30, 50, 10), (70, 40, 60), (100, 0, 80)])
    point = tangent_point(curve, slope)
    face = bezier_patch(point, 3, 1)
    result = run([face], rulings=4)
    clean(result, "tangent surface")
    if not QUICK:
        clean(run([face], tolerance=1e-6), "tangent surface, fine", 1e-6)
    check("tangent surface", near(result["faces"][0]["area"], numeric_area(point, 200 if QUICK else 400), 2e-5), "area against triangles")
    # the same surface with mixed parameters: S(u + v/4, v), so that the rulings cross the parameter lines
    mixed = bezier_patch(lambda u, v: point(0.75 * u + 0.25 * v, v), 4, 4)
    both = run([face, mixed], rulings=4)
    clean(both, "tangent surface, mixed parameters")
    for l in lines(both["parts"][both["faces"][1]["part"]], RULING):
        check("tangent surface, mixed parameters", length(l, False) > 1.0, "ruling")
    a, b = both["faces"]
    check("tangent surface, mixed parameters", b["area"] < a["area"] and b["ruling_bend"] < 1e-6, f"bend {b['ruling_bend']:.2e}")


def test_periodic():
    """A closed cubic B-spline with a periodic (not clamped) knot vector, pulled straight up."""
    n, h = 8, 50.0
    ring = [(40 * math.cos(2 * math.pi * k / n) * (1.3 if k % 2 else 1.0), 40 * math.sin(2 * math.pi * k / n), 0.0) for k in range(n)]
    control = ring + ring[:3]
    knots = list(range(-3, n + 4))
    face = surface((3, 1), knots, [0, 0, 1, 1], [[(x, y, 0.0, 1.0), (x, y, h, 1.0)] for x, y, _ in control])
    result = run([face])
    clean(result, "periodic")
    outline = lines(result["parts"][0], OUTLINE)[0]
    # the same curve from the matrix of the uniform cubic B-spline, as a fine polyline
    matrix = np.array([[-1, 3, -3, 1], [3, -6, 3, 0], [-3, 0, 3, 0], [1, 4, 1, 0]]) / 6.0
    t = np.linspace(0, 1, 2001)
    powers = np.column_stack([t ** 3, t ** 2, t, np.ones_like(t)])
    around = sum(length(powers @ matrix @ np.asarray(control[k:k + 4])[:, :2], False) for k in range(n))
    check("periodic", len(outline) == 4, f"{len(outline)} points")
    check("periodic", near(area(outline), around * h, 1e-6) and near(length(outline), 2 * (around + h), 1e-6), f"around {area(outline) / h} for {around}")


def test_polygon_with_holes():
    outer = [(0, 0), (120, 0), (120, 40), (70, 40), (70, 80), (0, 80)]
    holes = [[(10, 10), (30, 10), (30, 30), (10, 30)], [(40 + 8 * math.cos(a), 55 + 8 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 48, endpoint=False)]]
    turn = some_turn(3)
    loops = [np.column_stack([np.asarray(l, float), np.zeros(len(l))]) @ turn.T + (500, -200, 90) for l in [outer] + holes]
    result = run([planar(loops)])
    clean(result, "polygon with holes")
    part = result["parts"][0]
    check("polygon with holes", len(lines(part, OUTLINE)) == 1 and len(lines(part, HOLE)) == 2, "loops")
    check("polygon with holes", len(lines(part, OUTLINE)[0]) == 6 and len(lines(part, HOLE)[0]) == 4, "points of straight loops")
    exact = area(outer) - area(holes[0]) - area(holes[1])
    check("polygon with holes", near(material(part), exact, 1e-6), f"area {material(part)} for {exact}")
    check("polygon with holes", area(lines(part, OUTLINE)[0]) > 0 > area(lines(part, HOLE)[0]), "directions")
    # the same polygon as a trimmed plane surface
    patch = surface((1, 1), [0, 0, 1, 1], [0, 0, 1, 1], [[(0, 0, 0, 1), (0, 100, 0, 1)], [(150, 0, 0, 1), (150, 100, 0, 1)]],
                    loops=[[[x / 150, y / 100] for x, y in l] for l in [outer] + holes])
    result = run([patch])
    clean(result, "trimmed plane")
    check("trimmed plane", near(material(result["parts"][0]), exact, 1e-6), "area")
    bent = [list(p) for p in loops[0]]
    bent[2] = (np.asarray(bent[2]) + turn[:, 2] * 0.5).tolist()
    check("polygon out of its plane", run([planar([bent])])["faces"][0]["state"] == BAD_FACE, "accepted")


def box_faces(a, b, c):
    p = [(0, 0, 0), (a, 0, 0), (a, b, 0), (0, b, 0), (0, 0, c), (a, 0, c), (a, b, c), (0, b, c)]
    quads = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    return [planar([[p[i] for i in q]]) for q in quads], quads


def joints_of(quads):
    """Every pair of loop edges with the same two corners."""
    edges, joints = {}, []
    for f, q in enumerate(quads):
        for k in range(len(q)):
            key = frozenset((q[k], q[(k + 1) % len(q)]))
            if key in edges:
                joints.append([*edges[key], 2, f, 0, k, 2])
            else:
                edges[key] = (f, 0, k)
    return joints


def test_box():
    a, b, c = 30.0, 50.0, 20.0
    faces, quads = box_faces(a, b, c)
    result = run(faces, joints_of(quads))
    clean(result, "box")
    check("box", len(result["parts"]) == 1, f"{len(result['parts'])} parts")
    part = result["parts"][0]
    surface_area = 2 * (a * b + b * c + a * c)
    check("box", near(material(part), surface_area, 1e-9) and len(lines(part, OUTLINE)) == 1, f"area {material(part)} for {surface_area}")
    check("box", len(lines(part, CREASE)) == 5 and all(len(l) == 2 for l in lines(part, CREASE)), f"{len(lines(part, CREASE))} creases")
    alone = run(faces, joints_of(quads), separate=True)
    check("box, faces alone", len(alone["parts"]) == 6 and near(sum(material(p) for p in alone["parts"]), surface_area, 1e-9), "parts")
    boxes = [np.asarray(lines(p, OUTLINE)[0]) for p in alone["parts"]]
    check("box, faces alone", all(boxes[k][:, 0].max() < boxes[k + 1][:, 0].min() for k in range(5)) and all(near(q[:, 1].min(), 0, 0, 1e-9) for q in boxes), "row")


def test_folded_plate():
    """Four strips folded up and down along parallel creases: one rectangle when flat."""
    width, long = [30.0, 45.0, 25.0, 40.0], 200.0
    angles = [0.5, -0.7, 0.9, -0.4]
    y = z = 0.0
    profile = [(0.0, 0.0)]
    for w, a in zip(width, angles):
        y, z = y + w * math.cos(a), z + w * math.sin(a)
        profile.append((y, z))
    faces = [planar([[(0, *profile[k]), (long, *profile[k]), (long, *profile[k + 1]), (0, *profile[k + 1])]]) for k in range(4)]
    joints = [[k, 0, 2, 2, k + 1, 0, 0, 2] for k in range(3)]
    result = run(moved(faces, turn=some_turn(5), shift=(10, 20, 30)), joints)
    clean(result, "folded plate")
    part = result["parts"][0]
    ring = lines(part, OUTLINE)[0]
    check("folded plate", len(result["parts"]) == 1 and len(ring) == 4, f"{len(result['parts'])} parts, {len(ring)} points")
    check("folded plate", near(area(ring), long * sum(width), 1e-9) and near(length(ring), 2 * (long + sum(width)), 1e-9), "rectangle")
    check("folded plate", len(lines(part, CREASE)) == 3 and all(near(length(l, False), long, 1e-9) for l in lines(part, CREASE)), "creases")


def test_cylinder_with_caps():
    """Wall and two round caps: a round edge does not stay joined to a straight flat edge."""
    r, h, n = 20.0, 60.0, 96
    disc = [(r * math.cos(2 * math.pi * k / n), r * math.sin(2 * math.pi * k / n)) for k in range(n)]
    faces = [cylinder(r, h), planar([[(x, y, 0.0) for x, y in disc[::-1]]]), planar([[(x, y, h) for x, y in disc]])]
    joints = [[0, 0, 0, 2, 1, 0, 0, n + 1], [0, 0, 2, 2, 2, 0, 0, n + 1]]
    result = run(faces, joints)
    check("cylinder with caps", len(result["parts"]) == 3 and all(f["state"] == UNROLLED for f in result["faces"]), f"{len(result['parts'])} parts")
    check("cylinder with caps", not any(lines(p, CREASE) for p in result["parts"]), "crease")


def test_curved_fold():
    """A cylinder cut by a slanted plane, the upper piece mirrored in that plane: a curved crease. Flat, the two
    pieces are the uncut cylinder again, and the crease is the sine curve."""
    r, low, slope, h = 25.0, 40.0, 0.6, 100.0
    n = 90 if QUICK else 360
    lower, upper = cylinder(r, h), cylinder(r, h)
    lower["loops"] = [cut_cylinder_loop(r, h, low, slope, n)]
    upper["loops"] = [cut_cylinder_loop(r, h, low, slope, n, upper=True)]
    normal = np.array([-slope, 0, 1]) / math.hypot(slope, 1)
    p = np.asarray(upper["points"], float)
    p[:, :3] -= 2 * np.outer((p[:, :3] - (0, 0, low)) @ normal, normal)
    upper["points"] = p.tolist()
    joints = [[0, 0, 2, n + 1, 1, 0, 0, n + 1]]
    result = run([lower, upper], joints, tolerance=1e-4, join_tolerance=2e-3)
    clean(result, "curved fold", 1e-4)
    check("curved fold", len(result["parts"]) == 1, f"{len(result['parts'])} parts")
    part = result["parts"][0]
    ring = lines(part, OUTLINE)[0]
    check("curved fold", len(ring) <= 6 and near(area(ring), 2 * math.pi * r * h, 1e-5), f"{len(ring)} points, area {area(ring)}")
    creases = lines(part, CREASE)
    check("curved fold", len(creases) == 1 and len(creases[0]) > 20, "crease")
    check("curved fold", length(creases[0], False) > 2 * math.pi * r, "crease shorter than the circle")
    # not mirrored, the upper piece is the same cylinder: it lies on again as well
    upper["points"] = lower["points"]
    check("cut cylinder, joined again", len(run([lower, upper], joints, tolerance=1e-4, join_tolerance=2e-3)["parts"]) == 1, "parts")
    # an upper piece cut at another slant has another flat edge: the two part
    upper["loops"] = [cut_cylinder_loop(r, h, low, 0.5 * slope, n, upper=True)]
    check("cut cylinder, other slant", len(run([lower, upper], joints, tolerance=1e-4, join_tolerance=2e-3)["parts"]) == 2, "joined")


def shell_plate(r_outer, r_inner, angle, h, inset=0.0):
    """A bent plate: outer and inner cylinder face and four sides. inset > 0 makes the inner face shorter along the
    axis: slanted sides."""
    outer, inner = cylinder(r_outer, h, angle, 2), cylinder(r_inner, h - 2 * inset, angle, 2)
    p = np.asarray(inner["points"], float)
    p[:, 2] += inset
    inner["points"] = p.tolist()
    end = lambda k: surface((2, 1), outer["knots_u"], [0, 0, 1, 1], [[a[k], b[k]] for a, b in zip(np.asarray(outer["points"]).reshape(-1, 2, 4),
                                                                                             np.asarray(inner["points"]).reshape(-1, 2, 4))])
    ends = [end(0), end(1)]
    side = lambda a: planar([[(r_inner * math.cos(a), r_inner * math.sin(a), inset), (r_outer * math.cos(a), r_outer * math.sin(a), 0.0),
                              (r_outer * math.cos(a), r_outer * math.sin(a), h), (r_inner * math.cos(a), r_inner * math.sin(a), h - inset)]])
    faces = [outer, inner, ends[0], ends[1], side(0.0), side(angle)]
    for f in faces:
        f["plate"] = 0
    return faces


def test_plate():
    r_outer, r_inner, angle, h = 110.0, 100.0, 1.2, 300.0
    result = run(shell_plate(r_outer, r_inner, angle, h))
    states = [f["state"] for f in result["faces"]]
    check("plate", states == [UNROLLED] + [IN_PLATE] * 5 and len(result["parts"]) == 1, f"states {states}")
    part = result["parts"][0]
    ring = lines(part, OUTLINE)[0]
    middle = 0.5 * (r_outer + r_inner) * angle
    check("plate", near(part["thickness"], r_outer - r_inner, 1e-7), f"thickness {part['thickness']}")
    check("plate", len(ring) == 4 and near(area(ring), middle * h, 1e-8) and near(length(ring), 2 * (middle + h), 1e-8), f"width {area(ring) / h} for {middle}")
    check("plate", not lines(part, SECOND_FACE), "second face given although it does not differ")
    check("plate", near(result["faces"][0]["area"], middle * h, 1e-8), "area of the middle surface")

    slanted = run(shell_plate(r_outer, r_inner, angle, h, inset=8.0))
    part = slanted["parts"][0]
    second = lines(part, SECOND_FACE)
    check("plate with slanted sides", len(second) == 1 and len(second[0]) == 4, f"{len(second)} second faces")
    if second:
        check("plate with slanted sides", near(abs(area(second[0])), middle * (h - 16.0), 1e-7), f"area {abs(area(second[0]))} for {middle * (h - 16.0)}")
    check("plate with slanted sides", near(area(lines(part, OUTLINE)[0]), middle * h, 1e-8), "outline")

    wedge = shell_plate(r_outer, r_inner, angle, h)
    p = np.asarray(wedge[1]["points"], float)
    p[:, 0] += 3.0                              # the inner face pushed aside: no constant thickness
    wedge[1]["points"] = p.tolist()
    check("no plate", run(wedge)["faces"][1]["state"] == NO_PLATE and not run(wedge)["parts"], "taken as a plate")
    lone = cylinder(50, 50)
    lone["plate"] = 3
    check("no plate, one face", run([lone])["faces"][0]["state"] == NO_PLATE, "taken as a plate")


def test_sphere():
    result = run([sphere(40.0)])
    f = result["faces"][0]
    check("sphere", f["state"] == DOUBLE_CURVED and f["part"] == -1 and not result["parts"], f"state {f['state']}")
    check("sphere", near(f["total_curvature"], 4 * math.pi, 1e-6) and near(f["area"], 4 * math.pi * 40.0 ** 2, 1e-8), f"curvature {f['total_curvature']}, area {f['area']}")
    check("sphere", f["closure"] > 1.0 and f["ruling_bend"] > 1.0, f"closure {f['closure']}")
    half = sphere(40.0, math.pi / 2)
    check("half sphere", near(run([half])["faces"][0]["total_curvature"], 2 * math.pi, 1e-6), "curvature")
    # a cylinder with a slight belly: refused by default, unrolled when the caller allows the error, which is reported
    belly = cylinder(30.0, 80.0)
    p = np.asarray(belly["points"], float).reshape(9, 2, 4)
    grid = [[tuple(p[i, 0]), (p[i, 0, 0] * 1.004, p[i, 0, 1] * 1.004, 40.0, p[i, 0, 3]), tuple(p[i, 1])] for i in range(9)]
    belly = surface((2, 2), belly["knots_u"], [0, 0, 0, 1, 1, 1], grid)
    refused, allowed = run([belly])["faces"][0], run([belly], curvature_limit=0.1)
    check("belly", refused["state"] == DOUBLE_CURVED and 1e-3 < refused["total_curvature"] < 0.1, f"curvature {refused['total_curvature']}")
    check("belly", allowed["faces"][0]["state"] == UNROLLED and len(allowed["parts"]) == 1 and allowed["faces"][0]["closure"] > 1e-4, "not unrolled when allowed")


def signature(result):
    """What must not change when a body is moved: counts, areas and lengths."""
    out = []
    for part in result["parts"]:
        out.append((len(part["lines"]), material(part), sum(length(l) for l in lines(part, OUTLINE)), sum(length(l, False) for l in lines(part, CREASE))))
    return sorted(out)


def test_same_in_every_position():
    faces, quads = box_faces(30.0, 50.0, 20.0)
    curve, slope = cubic([(0, 0, 0), (30, 50, 10), (70, 40, 60), (100, 0, 80)])
    bodies = {"box": (faces, joints_of(quads)), "cone": ([cone(30.0, 40.0)], []), "tangent surface": ([bezier_patch(tangent_point(curve, slope), 3, 1)], []),
              "plate": (shell_plate(110.0, 100.0, 1.2, 300.0, 8.0), [])}
    for name, (body, joints) in bodies.items():
        base = signature(run(body, joints))
        for label, scale, turn, shift in [("m", 0.001, None, (0, 0, 0)), ("inches", 1 / 25.4, None, (0, 0, 0)), ("turned", 1.0, some_turn(11), (0, 0, 0)),
                                          ("far away", 1.0, some_turn(12), (4e5, -7e5, 2e5)), ("large", 1000.0, some_turn(13), (0, 0, 0))]:
            other = signature(run(moved(body, scale, turn, shift), joints))
            same = len(other) == len(base) and all(a[0] == b[0] and near(a[1], b[1] * scale ** 2, 2e-5) and near(a[2], b[2] * scale, 2e-5)
                                                    and near(a[3], b[3] * scale, 2e-5, 1e-12) for a, b in zip(other, base))
            check(f"{name}, {label}", same, f"{other} against {base}")


def reparametrised(face, reverse_u=False, reverse_v=False, swap=False):
    """The same surface with a parameter direction reversed or the two exchanged; the loop is the whole surface."""
    grid = np.asarray(face["points"], float).reshape(face["count"][0], face["count"][1], 4)
    knots_u, knots_v = list(face["knots_u"]), list(face["knots_v"])
    degree = list(face["degree"])
    if reverse_u:
        grid, knots_u = grid[::-1], [knots_u[0] + knots_u[-1] - k for k in reversed(knots_u)]
    if reverse_v:
        grid, knots_v = grid[:, ::-1], [knots_v[0] + knots_v[-1] - k for k in reversed(knots_v)]
    if swap:
        grid, knots_u, knots_v, degree = grid.transpose(1, 0, 2), knots_v, knots_u, degree[::-1]
    return surface(degree, knots_u, knots_v, grid)


def test_parameter_directions():
    curve, slope = cubic([(0, 0, 0), (30, 50, 10), (70, 40, 60), (100, 0, 80)])
    for name, face in [("cylinder", cylinder(30.0, 80.0)), ("cone", cone(30.0, 40.0)), ("tangent surface", bezier_patch(tangent_point(curve, slope), 3, 1))]:
        base = run([face])
        turns = []
        for ru, rv, sw in [(1, 0, 0), (0, 1, 0), (1, 1, 0), (0, 0, 1), (1, 0, 1)]:
            other = run([reparametrised(face, ru, rv, sw)])
            clean(other, f"{name} reversed {ru}{rv}{sw}")
            a, b = signature(base)[0], signature(other)[0]
            check(f"{name} reversed {ru}{rv}{sw}", near(a[1], b[1], 2e-5) and near(a[2], b[2], 2e-5), f"{b} against {a}")
            turns.append(len(lines(other["parts"][0], OUTLINE)[0]))
        check(f"{name}, points", max(turns) <= 1.05 * min(turns) + 2, f"{turns}")


def test_carried():
    """A helix on a cylinder is a straight line when flat; a point keeps its distances."""
    r, h = 30.0, 80.0
    face = cylinder(r, h, math.pi, 2)
    helix = [(r * math.cos(a), r * math.sin(a), 10 + 60 * a / 3.0) for a in np.linspace(0, 3.0, 200)]
    mark, lifted = (r * math.cos(1.0), r * math.sin(1.0), 40.0), (1.2 * r * math.cos(1.0), 1.2 * r * math.sin(1.0), 40.0)
    result = run([face, sphere(20.0)], carried=[(0, helix), (0, [mark]), (0, [lifted]), (1, [mark]), (7, [mark])])
    line = result["carried"][0]
    check("carried helix", len(line) == 2 and near(length(line, False), math.hypot(3.0 * r, 60.0), 1e-8), f"{len(line)} points, length {length(line, False)}")
    ring = np.asarray(lines(result["parts"][0], OUTLINE)[0])
    inside = all(ring[:, k].min() - 1e-9 < p[k] < ring[:, k].max() + 1e-9 for p in line for k in (0, 1))
    check("carried helix", inside, "outside its part")
    check("carried point", len(result["carried"][1]) == 1 and near(np.linalg.norm(np.subtract(result["carried"][1][0], result["carried"][2][0])), 0, 0, 1e-6), "point above the face lands elsewhere")
    start = np.linalg.norm(np.subtract(result["carried"][1][0], line[0]))
    check("carried point", near(start, math.hypot(r * 1.0, 30.0), 1e-8), f"distance to the start of the helix {start}")
    check("carried on a refused face", result["carried"][3] == [] and result["carried"][4] == [], "not empty")
    # marks on the edges and inside a long face, far from the coarse grid the search for the nearest point starts from
    r, h, angle = 10000.0, 9000.0, 2.0
    places = [(a, z) for a in (0.0, 0.0337, 0.6, 0.999, 1.001, 1.7, 1.9663, 2.0) for z in (0.0, 3100.0, h)]
    marks = [(r * math.cos(a), r * math.sin(a), z) for a, z in places]
    flat = run([cylinder(r, h, angle, 2)], carried=[(0, [m]) for m in marks], tolerance=0.01)["carried"]
    worst = max(abs(np.linalg.norm(np.subtract(flat[i][0], flat[0][0])) - math.hypot(r * a, z)) for i, (a, z) in enumerate(places))
    check("carried marks on a long face", worst < 1e-3, f"{worst:.3g} off")
    # on a plate, what is drawn on any of its faces lands on the flat part
    plate = shell_plate(110.0, 100.0, 1.2, 300.0)
    on_inner = (100.0 * math.cos(0.6), 100.0 * math.sin(0.6), 150.0)
    result = run(plate, carried=[(1, [on_inner]), (0, [(110.0 * math.cos(0.6), 110.0 * math.sin(0.6), 150.0)])])
    check("carried on a plate", len(result["carried"][0]) == 1 and near(np.linalg.norm(np.subtract(result["carried"][0][0], result["carried"][1][0])), 0, 0, 1e-8), "inner and outer mark differ")


def test_odd_input():
    face = cylinder(30.0, 80.0)
    check("no faces", run([]) == {"parts": [], "faces": [], "carried": []}, "not empty")
    check("no settings", io.create_raw(lib, [face], settings=None) is None, "accepted")
    check("wrong settings size", io.create_raw(lib, [face], struct_size=8) is None, "accepted")
    thin = dict(face, loops=[[[0, 0], [1, 1]]])
    check("loop of two points", run([thin])["faces"][0]["state"] == BAD_FACE, "accepted")
    empty = dict(face, loops=[[[0, 0], [0.5, 0], [1, 0]]])
    check("loop without area", run([empty])["faces"][0]["state"] == BAD_FACE, "accepted")
    backwards = dict(face, knots_u=face["knots_u"][::-1])
    check("knots backwards", run([backwards])["faces"][0]["state"] == BAD_FACE, "accepted")
    check("degree above count", io.create_raw(lib, [dict(face, degree=[9, 1])]) is None, "accepted")
    outside = dict(face, loops=[[[-1, -1], [2, -1], [2, 2], [-1, 2]]])
    check("loop outside the surface", near(run([outside])["faces"][0]["area"], 2 * math.pi * 30 * 80, 1e-9), "not cut to the surface")
    joints = [[0, 0, 0, 2, 5, 0, 0, 2], [0, 3, 0, 2, 0, 0, 9, 2], [0, 0, 0, 99, 0, 0, 0, 2]]
    check("joints that name nothing", len(run([face, cylinder(10.0, 5.0)], joints)["parts"]) == 2, "parts")


def test_fold_inside_a_face():
    """A face folded along a knot line, as a polyline pulled straight gives it: it unfolds about that line. The fold
    runs at a slant across the face, so the frame meets it at different angles on the two sides."""
    grid = [[(0, 0, 0, 1), (10, 50, 0, 1)], [(40, 0, 0, 1), (50, 50, 0, 1)], [(40, 0, 30, 1), (50, 50, 30, 1)]]
    for name, face in [("fold in u", surface((1, 1), [0, 0, 0.5, 1, 1], [0, 0, 1, 1], grid)),
                       ("fold in v", surface((1, 1), [0, 0, 1, 1], [0, 0, 0.5, 1, 1], np.asarray(grid, float).transpose(1, 0, 2)))]:
        result = run([face])
        clean(result, name)
        ring = np.asarray(lines(result["parts"][0], OUTLINE)[0])
        slant = math.hypot(10, 50)              # length of the fold; the piece behind it is 30 wide at a right angle
        check(name, len(ring) == 6 and near(abs(area(ring)), 40.0 * 50.0 + 30.0 * slant, 1e-9), f"{len(ring)} points, area {area(ring)}")
        sides = sorted(np.linalg.norm(np.roll(ring, -1, axis=0) - ring, axis=1))
        check(name, np.allclose(sides, [30, 30, 40, 40, slant, slant], rtol=1e-9), f"sides {sides}")
        across = [np.linalg.norm(ring[i] - ring[j]) for i in range(6) for j in range(i)]
        check(name, min(abs(d - slant) for d in across) < 1e-9, "the fold has another length")


def test_shapes(folder):
    for path in sorted(Path(folder).glob("*_s*s.json")):
        faces, joints = io.read(path, plates=path.stem.endswith("_solids"))
        result = run(faces, joints)
        done = [f for f in result["faces"] if f["state"] == UNROLLED]
        states = [sum(f["state"] == s for f in result["faces"]) for s in range(6)]
        worst = lambda key: max((f[key] for f in done), default=0.0)
        print(f"  {path.stem}: {len(faces)} faces, states {states}, {len(result['parts'])} parts, curvature {worst('total_curvature'):.1e}, "
              f"closure {worst('closure'):.1e}, length {worst('length_error'):.1e}, area {worst('area_error'):.1e}")
        check(path.stem, bool(result["parts"]), "nothing unrolled")


TESTS = [test_cylinder, test_cut_cylinder, test_cone, test_cone_round_its_tip, test_free_cylinder, test_tangent_surface, test_periodic,
         test_polygon_with_holes, test_box, test_folded_plate, test_cylinder_with_caps, test_curved_fold, test_plate, test_sphere,
         test_same_in_every_position, test_parameter_directions, test_carried, test_odd_input, test_fold_inside_a_face]

if __name__ == "__main__":
    check("core version", lib.on_core_version() >= 11, str(lib.on_core_version()))
    for test in TESTS:
        before = bad
        test()
        print(("ok   " if bad == before else "FAIL ") + test.__name__[5:].replace("_", " "))
    if SHAPES:
        test_shapes(SHAPES)
    print("unroll:", "passed" if not bad else f"{bad} FAILED")
    sys.exit(1 if bad else 0)
