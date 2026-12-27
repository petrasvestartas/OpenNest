"""Tests of the flat plates of the OpenNest core (part of the nfp_nest library), checked with Shapely.

    python plates_test.py path/to/nfp_nest.so [--quick]

Solids are built from known outlines, turned and moved at random, in mm and in m, also far from the origin. The plate has
to come back with its outline, thickness and copies, and the move has to put the solid flat onto its outline. Then
solids that are no plates, slanted edges, odd input, and time.
"""

import ctypes as C
import math
import random
import sys
import time

import numpy as np
from shapely import affinity
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.geometry.polygon import orient

ARGS = [a for a in sys.argv[1:] if not a.startswith("--")]
QUICK = "--quick" in sys.argv
PLATE, SLANTED, NO_FACES, NOT_FLAT, POCKET, CUT_IN_EDGE, BAR = range(7)
bad = 0

lib = C.CDLL(ARGS[0])
lib.on_plates_create.restype = C.c_void_p
lib.on_plates_create.argtypes = (
    [C.c_int]
    + [C.c_void_p] * 9
    + [C.c_double, C.c_double, C.c_int, C.c_double, C.c_double, C.c_double]
)

for name in ("on_plates_destroy", "on_plates_counts", "on_plates_solids", "on_plates_parts"):
    getattr(lib, name).argtypes = [C.c_void_p] * {
        "destroy": 1,
        "counts": 2,
        "solids": 5,
        "parts": 9,
    }[name.split("_")[-1]]


def check(name, ok, note=""):
    global bad

    if not ok:
        bad += 1
        print(f"  FAIL {name} {note}")


def ints(v):
    return np.asarray(v, dtype=np.int32)


def dbls(v):
    return np.concatenate([np.asarray(a, float).reshape(-1) for a in v]) if len(v) else np.zeros(0)


# A face: (planar, loops, points, normals). A solid: a list of faces.
def run(solids, tolerance=0.01, equal=0.1, turn=False, at=(0, 0), gap=10, kinds=None):
    faces = [f for s in solids for f in s]
    loops = [curve for f in faces for curve in f[1]]
    a = [
        ints([len(s) for s in solids]),
        ints([f[0] for f in faces]),
        ints([len(f[1]) for f in faces]),
        ints([len(curve) for curve in loops]),
        dbls(loops),
        ints([len(f[2]) for f in faces]),
        dbls([f[2] for f in faces]),
        dbls([f[3] for f in faces]),
    ]
    a = [np.append(v, v.dtype.type(0)) for v in a]
    h = lib.on_plates_create(
        len(solids),
        *[v.ctypes.data for v in a],
        None if kinds is None else ints(kinds).ctypes.data_as(C.c_void_p),
        tolerance,
        equal,
        int(turn),
        at[0],
        at[1],
        gap,
    )

    if not h:
        return None

    n4 = ints([0] * 4)
    lib.on_plates_counts(h, n4.ctypes.data)
    parts, groups, rings, points = (int(v) for v in n4)
    n = len(solids)
    state, part, thick, move = ints([0] * n), ints([0] * n), np.zeros(n), np.zeros((n, 4, 4))
    lib.on_plates_solids(
        h, state.ctypes.data, part.ctypes.data, thick.ctypes.data, move.ctypes.data
    )
    group, twin, counts = ints([0] * parts), ints([0] * parts), ints([0] * parts)
    sizes, face, loop, xy, each = (
        ints([0] * rings),
        ints([0] * rings),
        ints([0] * rings),
        np.zeros((points, 2)),
        np.zeros(groups),
    )
    lib.on_plates_parts(
        h, *[v.ctypes.data for v in (group, twin, counts, sizes, face, loop, xy, each)]
    )
    lib.on_plates_destroy(h)
    out, r, p, src = [], 0, 0, []

    for c in counts:
        own = []

        for _ in range(c):
            own.append(xy[p : p + sizes[r]])
            src.append((face[r], loop[r]))
            p += sizes[r]
            r += 1

        out.append(Polygon(own[0], own[1:]))

    return dict(
        state=state,
        part=part,
        thickness=thick,
        move=move,
        group=group,
        twin=twin,
        polygons=out,
        source=src,
        counts=counts,
        groups=each,
    )


def turned(axis, angle):
    x, y, z = axis / np.linalg.norm(axis)
    c, s = math.cos(angle), math.sin(angle)
    k = np.array([[0, -z, y], [z, 0, -x], [-y, x, 0]])

    return np.eye(3) + s * k + (1 - c) * k @ k


def anywhere(rng, reach, scale=1.0, mirror=False):
    r = (
        turned(np.array([rng.gauss(0, 1) for _ in range(3)]), rng.uniform(-math.pi, math.pi))
        * scale
    )

    if mirror:
        r = r @ np.diag([1, 1, -1])

    return r, np.array([rng.uniform(-reach, reach) for _ in range(3)])


def moved(solid, how):
    r, t = how
    n = r / abs(np.linalg.det(r)) ** (1 / 3)

    return [(f[0], [curve @ r.T + t for curve in f[1]], f[2] @ r.T + t, f[3] @ n.T) for f in solid]


# Loops of a polygon as (points, smooth): smooth ones get one curved face as their wall.
def smooth(ring):
    p = np.array(ring.coords)[:-1]

    if len(p) < 12:
        return False

    d = np.roll(p, -1, 0) - p
    a = np.arctan2(d[:, 1], d[:, 0])

    return bool(
        np.max(np.abs((np.diff(np.append(a, a[0])) + math.pi) % (2 * math.pi) - math.pi)) < 0.3
    )


def inward(r, d):
    """The ring moved into the material, which lies on its left, point by point."""
    a, b = r - np.roll(r, 1, 0), np.roll(r, -1, 0) - r
    a, b = a / np.linalg.norm(a, axis=1)[:, None], b / np.linalg.norm(b, axis=1)[:, None]
    n = np.column_stack([-a[:, 1] - b[:, 1], a[:, 0] + b[:, 0]])

    return r + 2 * d * n / np.sum(n * n, axis=1)[:, None]


def plate(polygon, t, rng=None, inset_top=0.0):
    """Solid of a polygon from z = -t to 0; inset_top > 0 slants the edges all around."""
    polygon = orient(polygon)
    low = [np.array(r.coords)[:-1] for r in [polygon.exterior, *polygon.interiors]]
    rings = [low, [inward(r, inset_top) for r in low]]
    is_smooth = [smooth(r) for r in [polygon.exterior, *polygon.interiors]]

    if rng:
        for k in range(len(rings[0])):
            s = rng.randrange(len(rings[0][k]))
            rings[0][k], rings[1][k] = (
                np.roll(rings[0][k], s, 0),
                np.roll(rings[1][k], s, 0) if inset_top else np.roll(rings[0][k], s, 0),
            )

    def lift(r, z):
        return np.column_stack([r, np.full(len(r), z)])

    up = np.array([[0, 0, 1.0]])
    faces = [
        (1, [lift(r, 0.0) for r in rings[1]], lift(rings[1][0][:1], 0.0), up),
        (1, [lift(r, -t) for r in rings[0]], lift(rings[0][0][:1], -t), -up),
    ]

    for low, high, curved in zip(*rings, is_smooth):
        a, b = lift(low, -t), lift(high, 0.0)
        a2, b2 = np.roll(a, -1, 0), np.roll(b, -1, 0)
        n = np.cross(a2 - a, b - a)
        n /= np.linalg.norm(n, axis=1)[:, None]

        if curved:
            faces.append(
                (0, [np.vstack([a, a[:1], b[:1], b[::-1]])], (a + a2 + b + b2)[::7] / 4, n[::7])
            )
        else:
            faces += [
                (1, [np.array([a[i], a2[i], b2[i], b[i]])], a[i : i + 1], n[i : i + 1])
                for i in range(len(a))
            ]

    if rng:
        main, walls = faces[:2], faces[2:]
        rng.shuffle(walls)
        faces = walls[: len(walls) // 2] + main + walls[len(walls) // 2 :]

    return faces


def ring(x, y, r, n=96):
    return [
        (x + r * math.cos(2 * math.pi * i / n), y + r * math.sin(2 * math.pi * i / n))
        for i in range(n)
    ]


def ellipse(a, b, n=240):
    return Polygon(
        [(a * math.cos(2 * math.pi * i / n), b * math.sin(2 * math.pi * i / n)) for i in range(n)]
    )


L = Polygon([(0, 0), (300, 0), (300, 80), (90, 80), (90, 200), (0, 200)])
SHAPES = {
    "rectangle": box(0, 0, 400, 150),
    "square": box(0, 0, 200, 200),
    "L": L,
    "L with holes": Polygon(L.exterior, [ring(40, 40, 15), ring(40, 160, 15), ring(250, 40, 8)]),
    "disc": Polygon(ring(0, 0, 120, 160)),
    "disc with a hole beside": Polygon(ring(0, 0, 120, 160), [ring(60, 0, 20)]),
    "disc with 3 holes": Polygon(
        ring(0, 0, 120, 160),
        [
            ring(70 * math.cos(a), 70 * math.sin(a), 12)
            for a in (0.1, 0.1 + 2 * math.pi / 3, 0.1 + 4 * math.pi / 3)
        ],
    ),
    "ellipse": ellipse(200, 90),
    "square, hole beside": Polygon(box(0, 0, 200, 200).exterior, [ring(60, 100, 20)]),
    "finger joints": Polygon(
        [(0, 0)]
        + [
            p
            for i in range(8)
            for p in ((20 * i, 0 if i % 2 else 18), (20 * i + 20, 0 if i % 2 else 18))
        ]
        + [(160, 0), (160, 120), (0, 120)]
    ).buffer(0),
    "strip": box(0, 0, 900, 19),
    "smooth": Polygon(
        [
            (
                (150 + 30 * math.cos(3 * a) + 12 * math.sin(2 * a)) * math.cos(a),
                (150 + 30 * math.cos(3 * a) + 12 * math.sin(2 * a)) * math.sin(a),
            )
            for a in (2 * math.pi * i / 360 for i in range(360))
        ]
    ),
}


def on_its_outline(name, solid, k, r, polygon, scale, slack, straight=True):
    m = r["move"][k]
    check(
        name,
        abs(np.linalg.det(m[:3, :3]) - 1) < 1e-9
        and np.allclose(m[:3, :3] @ m[:3, :3].T, np.eye(3), atol=1e-9),
        "the move bends or mirrors",
    )
    pts = np.vstack([curve for f in solid for curve in f[1]]) @ m[:3, :3].T + m[:3, 3]
    t = r["thickness"][k]
    check(
        name,
        abs(pts[:, 2].min()) < slack and abs(pts[:, 2].max() - t) < slack,
        f"not on z 0: {pts[:, 2].min()} {pts[:, 2].max()} t {t}",
    )
    outline = r["polygons"][r["part"][k]]
    on = [p[:2] for p in pts[:: max(1, len(pts) // 90)]]
    outside = max(outline.distance(Point(p)) for p in on)
    check(name, outside <= slack, f"{outside / scale} outside its outline")

    if straight:
        away = max(outline.boundary.distance(Point(p)) for p in on)
        check(name, away <= slack, f"{away / scale} away from the lines")

    area = polygon.area * scale * scale
    check(
        name,
        abs(outline.area - area) <= slack * outline.length,
        f"area {outline.area} instead of {area}",
    )


def known_solids(rng):
    for scale, tol, unit in ((1.0, 0.01, "mm"), (0.001, 0.0001, "m")):
        for reach in (0.0, 1e4, 1e6):
            solids, want, what = [], [], []

            for name, polygon in SHAPES.items():
                for t in (18.0, 6.0):
                    for _ in range(2 if QUICK else 4):
                        # turned over in space: still the same solid
                        solids.append(moved(plate(polygon, t, rng), anywhere(rng, reach, scale)))
                        want.append((t, name))
                        what.append(polygon)

            order = list(range(len(solids)))
            rng.shuffle(order)
            solids, want, what = (
                [solids[i] for i in order],
                [want[i] for i in order],
                [what[i] for i in order],
            )
            r = run(solids, tol, 0.1 * scale, at=(7 * scale, -3 * scale), gap=10 * scale)
            tag = f"{unit} {reach:g}"
            check(
                tag,
                all(s == PLATE for s in r["state"]),
                [w for s, w in zip(r["state"], want) if s != PLATE],
            )
            check(
                tag,
                len(r["groups"]) == 2
                and np.allclose(
                    r["groups"], [6 * scale, 18 * scale], atol=1e-6 * scale + 1e-9 * reach
                ),
                r["groups"],
            )
            together = {}

            for w, p in zip(want, r["part"]):
                together.setdefault(w, set()).add(int(p))

            check(
                tag,
                len(r["polygons"]) == len(together) and all(len(v) == 1 for v in together.values()),
                {k: v for k, v in together.items() if len(v) != 1},
            )

            for k in range(0, len(solids), 3):
                on_its_outline(
                    f"{tag} {want[k]}", solids[k], k, r, what[k], scale, 0.03 * scale + 1e-8 * reach
                )

            check(
                tag,
                all(s[0] >= 0 for s in r["source"]),
                "an outline that is not taken from the solid",
            )
            lay = r["polygons"]
            check(
                tag,
                all(a.distance(b) > 9.9 * scale for i, a in enumerate(lay) for b in lay[:i]),
                "parts on each other",
            )
            check(
                tag,
                min(p.bounds[0] for p in lay) > 6.99 * scale
                and max(p.bounds[3] for p in lay) < -2.99 * scale,
                "not at the given place",
            )


def mirrored(rng):
    for name in ("L", "L with holes", "disc with a hole beside", "square, hole beside"):
        polygon = SHAPES[name]
        same_mirrored = name.startswith(("disc", "square"))
        a = plate(polygon, 18, rng)
        b = plate(affinity.scale(polygon, -1, 1), 18, rng)
        solids = [
            moved(a, anywhere(rng, 1000)),
            moved(b, anywhere(rng, 1000)),
            moved(a, anywhere(rng, 1000)),
        ]
        r = run(solids)
        check(
            "mirrored " + name,
            len(r["polygons"]) == (1 if same_mirrored else 2),
            f"{len(r['polygons'])} parts",
        )
        check("mirrored " + name, list(r["twin"]) == ([0] if same_mirrored else [0, 1]), r["twin"])
        r = run(solids, turn=True)
        check("turned over " + name, len(r["polygons"]) == 1, f"{len(r['polygons'])} parts")

        for k in range(3):
            on_its_outline("turned over " + name, solids[k], k, r, polygon, 1, 0.03)


def nearly_equal(rng):
    base = SHAPES["L with holes"]
    other = {
        "hole moved by 1": Polygon(
            L.exterior, [ring(41, 40, 15), ring(40, 160, 15), ring(250, 40, 8)]
        ),
        "hole wider by 0.5": Polygon(
            L.exterior, [ring(40, 40, 15.5), ring(40, 160, 15), ring(250, 40, 8)]
        ),
        "one hole less": Polygon(L.exterior, [ring(40, 40, 15), ring(40, 160, 15)]),
        "longer by 1": Polygon(
            [(0, 0), (301, 0), (301, 80), (90, 80), (90, 200), (0, 200)], base.interiors
        ),
    }

    for name, polygon in other.items():
        r = run([moved(plate(p, 18, rng), anywhere(rng, 1000)) for p in (base, polygon)])
        check(name, len(r["polygons"]) == 2, "taken for equal")

    r = run(
        [moved(plate(base, 18, rng), anywhere(rng, 1000)) for _ in range(4)], kinds=[0, 0, 1, 0]
    )
    check("kinds", list(r["part"]) == [0, 0, 1, 0], r["part"])
    r = run([moved(plate(base, t, rng), anywhere(rng, 1000)) for t in (18, 18.05, 18.6, 19)])
    check(
        "thickness",
        len(r["groups"]) == 3 and list(r["part"]) == [0, 0, 1, 2],
        (r["groups"], r["part"]),
    )


def slanted(rng):
    for name in ("rectangle", "L", "L with holes", "disc"):
        polygon = SHAPES[name]
        solids = [
            moved(plate(polygon, 18, rng, inset_top=6), anywhere(rng, 1000)) for _ in range(3)
        ]
        r = run(solids)
        check(
            "slanted " + name,
            all(s == SLANTED for s in r["state"]) and len(r["polygons"]) == 1,
            (r["state"], r["part"]),
        )

        if len(r["polygons"]) == 1:
            on_its_outline("slanted " + name, solids[1], 1, r, polygon, 1, 0.05, straight=False)

        both = run(solids + [moved(plate(polygon, 18, rng), anywhere(rng, 1000))])
        check("slanted and straight " + name, len(both["polygons"]) == 2)

    # both ends cut at the same slant: longer than either face
    section = [(0, 0), (400, 0), (418, 18), (18, 18)]
    r = run([moved(across(section, 100), anywhere(rng, 1000))])
    check(
        "mitred both ways",
        r["state"][0] == SLANTED and abs(r["polygons"][0].area - 41800) < 1,
        (r["state"], [p.area for p in r["polygons"]]),
    )


def across(section, width):
    """Solid of a section in x,z, straight along y."""
    s = orient(Polygon(section))
    p = np.array(s.exterior.coords)[:-1]
    a, b = (
        np.column_stack([p[:, 0], np.zeros(len(p)), p[:, 1]]),
        np.column_stack([p[:, 0], np.full(len(p), float(width)), p[:, 1]]),
    )
    faces = [(1, [a], a[:1], np.array([[0, -1.0, 0]])), (1, [b], b[:1], np.array([[0, 1.0, 0]]))]

    for i in range(len(p)):
        j = (i + 1) % len(p)
        d = p[j] - p[i]
        faces.append(
            (
                1,
                [np.array([a[i], a[j], b[j], b[i]])],
                a[i : i + 1],
                np.array([[d[1], 0, -d[0]]]) / np.hypot(*d),
            )
        )

    return faces


def drilled(kind):
    """Plate 300 x 200 x 18 with a blind hole: flat floor, or the cone of a drill."""
    faces = plate(box(0, 0, 300, 200), 18)
    r = np.array(ring(100, 90, 10))
    top, low = np.column_stack([r, np.zeros(len(r))]), np.column_stack([r, np.full(len(r), -10.0)])
    faces[0] = (1, [faces[0][1][0], top], faces[0][2], faces[0][3])
    out = np.column_stack([np.array([100, 90]) - r, np.zeros(len(r))]) / 10
    faces.append((0, [np.vstack([top, top[:1], low[:1], low[::-1]])], top[::8], out[::8]))

    if kind == "floor":
        faces.append((1, [low], low[:1], np.array([[0, 0, 1.0]])))
    else:
        cone = (low + np.array([100, 90, -15])) / 2
        faces.append((0, [low], cone[::8], (out + np.array([0, 0, 2.0]))[::8] / math.sqrt(5)))

    return faces


def side_hole():
    faces = plate(box(0, 0, 300, 200), 18)
    a = np.linspace(0, 2 * math.pi, 48, endpoint=False)
    mouth = np.column_stack([np.zeros(48), 100 + 4 * np.cos(a), -9 + 4 * np.sin(a)])
    end = mouth + np.array([30, 0, 0])
    inward = -np.column_stack([np.zeros(48), np.cos(a), np.sin(a)])
    faces.append(
        (
            0,
            [np.vstack([mouth, mouth[:1], end[:1], end[::-1]])],
            np.vstack([mouth, end])[::5],
            np.vstack([inward, inward])[::5],
        )
    )
    faces.append((1, [end], end[:1], np.array([[-1.0, 0, 0]])))

    return faces


def no_plates(rng):
    ball = [
        np.array([math.sin(b) * math.cos(a), math.sin(b) * math.sin(a), math.cos(b)])
        for a in np.linspace(0, 6, 9)
        for b in np.linspace(0, 3.1, 9)
    ]
    half = [(200 + 9 * math.sin(a), 9 * math.cos(a)) for a in np.linspace(math.pi, 0, 13)]
    bullnose = across([(0, -9), *half, (0, 9)], 100)
    arc = np.array([(x, 0, z) for x, z in half])
    bullnose = [f for f in bullnose if not (abs(f[3][0][1]) < 0.5 and f[3][0][0] > 1e-6)]
    bullnose.append(
        (0, [np.vstack([arc, arc[::-1] + [0, 100, 0]])], arc + [0, 50, 0], (arc - [200, 0, 0]) / 9)
    )
    cases = {
        "ball": ([(0, [], 50 * np.array(ball), np.array(ball))], NO_FACES),
        "rod": (plate(Polygon(ring(0, 0, 10)), 300), BAR),
        "angle": (across([(0, 0), (100, 0), (100, 5), (5, 5), (5, 60), (0, 60)], 1000), POCKET),
        "bent by 45": (
            across(
                [
                    (0, 0),
                    (200, 0),
                    (300, 100),
                    (300 - 5 / math.sqrt(2), 100 + 5 / math.sqrt(2)),
                    (200 - 5 * math.tan(math.pi / 8), 5),
                    (0, 5),
                ],
                300,
            ),
            NOT_FLAT,
        ),
        "groove": (
            across(
                [(0, 0), (300, 0), (300, 18), (160, 18), (160, 10), (140, 10), (140, 18), (0, 18)],
                200,
            ),
            POCKET,
        ),
        "rebate": (across([(0, 0), (300, 0), (300, 9), (290, 9), (290, 18), (0, 18)], 200), POCKET),
        "V groove": (
            across([(0, 0), (300, 0), (300, 18), (160, 18), (150, 6), (140, 18), (0, 18)], 200),
            POCKET,
        ),
        "V in the edge": (
            across([(0, 0), (300, 0), (290, 9), (300, 18), (0, 18)], 200),
            CUT_IN_EDGE,
        ),
        "blind hole": (drilled("floor"), POCKET),
        "drilled": (drilled("cone"), POCKET),
        "hole in the edge": (side_hole(), CUT_IN_EDGE),
        "round edge": (bullnose, NOT_FLAT),
        "nothing": ([], NO_FACES),
    }
    r = run(
        [moved(s, anywhere(rng, 1000)) for s, _ in cases.values()]
        + [moved(plate(L, 18), anywhere(rng, 1000))]
    )

    for k, (name, (_, state)) in enumerate(cases.items()):
        check(
            name,
            r["state"][k] == state and r["part"][k] == -1 and r["thickness"][k] == 0,
            f"state {r['state'][k]}, not {state}",
        )

    check("the plate between them", r["state"][-1] == PLATE and len(r["polygons"]) == 1)


def split_front():
    """The front in two faces of one plane: still one outline."""
    faces = plate(box(0, 0, 400, 150), 18)
    a, b = (
        np.array([(0, 0, 0), (250, 0, 0), (250, 150, 0), (0, 150, 0.0)]),
        np.array([(250, 0, 0), (400, 0, 0), (400, 150, 0), (250, 150, 0.0)]),
    )
    up = np.array([[0, 0, 1.0]])
    r = run([[(1, [a], a[:1], up), (1, [b], b[:1], up)] + faces[1:], faces])
    check(
        "split front",
        list(r["state"]) == [0, 0]
        and list(r["part"]) == [0, 0]
        and abs(r["polygons"][0].area - 60000) < 1,
        (r["state"], r["part"]),
    )


def odd_input():
    good = plate(L, 18)
    check("no solids", len(run([])["polygons"]) == 0)
    check("tolerance 0", run([good], tolerance=0) is None)
    check("equal below 0", run([good], equal=-1) is None)
    broken = [(1, [np.array([[0, 0, math.nan]] * 4)], np.zeros((1, 3)), np.ones((1, 3)))]
    check("not a number", run([broken]) is None)
    dots = [
        (1, [np.zeros((1, 3))], np.zeros((1, 3)), np.array([[0, 0, 1.0]])),
        (1, [np.zeros((2, 3))], np.zeros((0, 3)), np.zeros((0, 3))),
    ]
    check("faces without area", run([dots])["state"][0] == NO_FACES)
    r1, r2 = run([good] * 3), run([good] * 3)
    check("the same twice", np.array_equal(r1["move"], r2["move"]))


def processor_time(solids):
    start = time.process_time()
    r = run(solids)

    return time.process_time() - start, r


def speed(rng):
    """Four times the plates may take about four times as long; a quadratic step takes sixteen times. Processor time, and the median
    of five pairs: both of a pair run right after each other, so a core that changes its speed spoils one pair and not the result."""
    n = 200 if QUICK else 500
    kinds = [
        Polygon(
            box(0, 0, 300 + 7 * i, 200).exterior,
            [ring(20 + 12 * k, 30 + 20 * (k % 5), 5) for k in range(i % 20)],
        )
        for i in range(50)
    ]
    solids = [
        moved(plate(kinds[i % 50], 18 if i % 3 else 12, rng), anywhere(rng, 5000)) for i in range(n)
    ]
    ratios, times = [], []

    for _ in range(5):
        quarter = processor_time(solids[::4])[0]
        took, r = processor_time(solids)
        ratios.append(took / quarter)
        times.append(took)

    ratio, took = float(np.median(ratios)), min(times)
    check(
        "time",
        ratio < 8 and took < 12,
        f"four times the plates take {ratio:.1f} times as long, {took:.2f} s",
    )
    print(
        f"  {n} plates, {len(r['polygons'])} parts: {took:.2f} s, {ratio:.1f} times a quarter of them"
    )
    sieve = Polygon(
        box(0, 0, 1010, 1010).exterior,
        [ring(10 + 20 * i, 10 + 20 * j, 5, 32) for i in range(50) for j in range(50)],
    )
    start = time.perf_counter()
    r = run([moved(plate(sieve, 3, rng), anywhere(rng, 100)) for _ in range(2)])
    took = time.perf_counter() - start
    check("sieve", len(r["polygons"]) == 1, r["state"])
    print(f"  2 plates with 2500 holes: {took:.2f} s")


if __name__ == "__main__":
    rng = random.Random(5)
    known_solids(rng)
    mirrored(rng)
    nearly_equal(rng)
    slanted(rng)
    no_plates(rng)
    split_front()
    odd_input()
    speed(rng)
    print("plates:", "all checks passed" if bad == 0 else f"{bad} failed")
    sys.exit(1 if bad else 0)
