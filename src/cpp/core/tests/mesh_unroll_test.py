"""Tests of unrolling a mesh in the OpenNest core (part of the nfp_nest library).

    python mesh_unroll_test.py path/to/nfp_nest.so [--quick]

Solids, tubes, saddles and spheres are laid flat. Measured apart from the core: every face has its shape, no two overlap
(Shapely), the lines bound the same area as the faces. Then the limits: faces, angle, sheet, edges to cut. Then meshes
that go wrong easily: faces turned over, warped or concave, holes, more than two faces at an edge, a Moebius band, parts
apart, corners at the same place. Last boundary first flattening: exact where a surface unrolls, angles kept elsewhere.
"""

import math
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mesh_unroll_io as io

ARGS = [a for a in sys.argv[1:] if not a.startswith("--")]
QUICK = "--quick" in sys.argv
lib = io.load(ARGS[0])
bad = 0


def check(name, ok, note=""):
    global bad

    if not ok:
        bad += 1
        print(f"  FAIL {name} {note}")


# ---- meshes --------------------------------------------------------------------------------------


def grid(place, n, m, close_u=False, close_v=False):
    """Quads over the unit square."""
    rows, columns = n + (not close_u), m + (not close_v)
    points = [place(i / n, j / m) for i in range(rows) for j in range(columns)]
    faces = []

    for i in range(n):
        for j in range(m):
            a, b = i % rows * columns, (i + 1) % rows * columns
            faces.append([a + j, b + j, b + (j + 1) % columns, a + (j + 1) % columns])

    return points, faces


def triangles(mesh):
    points, faces = mesh

    return points, [[f[0], f[k], f[k + 1]] for f in faces for k in range(1, len(f) - 1)]


def cube():
    points = [(x, y, z) for x in (0, 1) for y in (0, 1) for z in (0, 1)]

    return points, [
        [0, 1, 3, 2],
        [4, 6, 7, 5],
        [0, 4, 5, 1],
        [2, 3, 7, 6],
        [0, 2, 6, 4],
        [1, 5, 7, 3],
    ]


def tube(n, m, radius=1.0, top=1.0):
    def place(u, v):
        r = radius + (top - radius) * v
        return r * math.cos(2 * math.pi * u), r * math.sin(2 * math.pi * u), 3 * v

    return grid(place, n, m, True)


def torus(n, m):
    def place(u, v):
        r = 3 + math.cos(2 * math.pi * v)
        return (
            r * math.cos(2 * math.pi * u),
            r * math.sin(2 * math.pi * u),
            math.sin(2 * math.pi * v),
        )

    return grid(place, n, m, True, True)


def saddle(n):
    return grid(
        lambda u, v: (2 * u - 1, 2 * v - 1, 0.6 * ((2 * u - 1) ** 2 - (2 * v - 1) ** 2)), n, n
    )


def dome(n):
    return grid(
        lambda u, v: (
            2 * u - 1,
            2 * v - 1,
            0.8 * math.cos(1.5 * (u - 0.5)) * math.cos(1.5 * (v - 0.5)),
        ),
        n,
        n,
    )


def sphere(rings, sectors):
    """A closed sphere: triangles at the poles, quads between."""
    points = [(0.0, 0.0, 1.0)]

    for i in range(1, rings):
        t = math.pi * i / rings
        points += [
            (
                math.sin(t) * math.cos(2 * math.pi * k / sectors),
                math.sin(t) * math.sin(2 * math.pi * k / sectors),
                math.cos(t),
            )
            for k in range(sectors)
        ]

    points.append((0.0, 0.0, -1.0))
    last = len(points) - 1
    faces = []

    for k in range(sectors):
        n = (k + 1) % sectors
        faces.append([0, 1 + k, 1 + n])

        for i in range(rings - 2):
            a, b = 1 + i * sectors, 1 + (i + 1) * sectors
            faces.append([a + k, b + k, b + n, a + n])

        faces.append([last, last - sectors + n, last - sectors + k])

    return points, faces


def flat_ring():
    """A square with a square hole, as four quads."""
    points = [
        (x, y, 0) for x, y in ((0, 0), (3, 0), (3, 3), (0, 3), (1, 1), (2, 1), (2, 2), (1, 2))
    ]

    return points, [[k, (k + 1) % 4, 4 + (k + 1) % 4, 4 + k] for k in range(4)]


# ---- what must hold for every result -------------------------------------------------------------


def newell(points):
    p = np.asarray(points, float)
    n = sum(np.cross(p[k] - p[0], p[k + 1] - p[0]) for k in range(1, len(p) - 1))

    return float(np.linalg.norm(n)) / 2


def ring_area(ring):
    x, y = np.asarray(ring).T

    return 0.5 * float(x @ np.roll(y, -1) - y @ np.roll(x, -1))


def overlapping(polygons):
    """The largest area two of them share."""
    from shapely import STRtree
    from shapely.geometry import Polygon

    shapes = [Polygon(p) for p in polygons]
    worst = 0.0

    for i, j in STRtree(shapes).query(shapes).T:
        if i < j:
            worst = max(worst, shapes[i].intersection(shapes[j]).area)

    return worst


def check_unfolded(name, mesh, exact=True, off=0.0, **options):
    """Unfolds a mesh and checks it. exact: every face is flat, so it must keep all its distances."""
    points, faces = mesh
    flat = io.mesh_unroll(lib, points, faces, **options)
    size = float(np.linalg.norm(np.ptp(np.asarray(points, float), axis=0)))
    near = 1e-9 * size + off
    shapes = [flat["points"][f] for f in flat["faces"]]

    if exact:
        for face, shape in zip(faces, shapes):
            p = np.asarray(points, float)[face]

            for step in range(1, len(face) // 2 + 1):
                real = np.linalg.norm(p - np.roll(p, step, axis=0), axis=1)
                laid = np.linalg.norm(shape - np.roll(shape, step, axis=0), axis=1)

                if abs(real - laid).max() > near:
                    check(name, False, f"a face changed by {abs(real - laid).max()}")
                    return flat

    area = sum(abs(ring_area(s)) for s in shapes)  # a face turned over is clockwise
    shared = overlapping(shapes)
    rings = sum(
        ring_area(line["points"])
        for piece in flat["pieces"]
        for line in piece["lines"]
        if line["kind"] in (io.OUTLINE, io.HOLE)
    )
    check(name, shared <= 1e-4 * size * size / len(faces) + size * off, f"overlap {shared}")
    check(name, abs(rings - area) <= 1e-3 * area, f"lines {rings}, faces {area}")
    check(
        name,
        sorted(f for p in flat["pieces"] for f in p["faces"]) == list(range(len(faces))),
        "faces",
    )
    check(
        name,
        all(sum(line["kind"] == io.OUTLINE for line in p["lines"]) == 1 for p in flat["pieces"]),
        "one outline per piece",
    )
    piece_of = {f: k for k, p in enumerate(flat["pieces"]) for f in p["faces"]}

    for edge in flat["edges"]:
        if edge["state"] == io.FOLD:
            check(
                name, piece_of[edge["face_a"]] == piece_of[edge["face_b"]], "a fold between pieces"
            )

    return flat


def test_solids():
    flat = check_unfolded("cube", cube())
    states = [e["state"] for e in flat["edges"]]
    check("cube", len(flat["pieces"]) == 1)
    check("cube", states.count(io.FOLD) == 5 and states.count(io.CUT) == 7, str(states))
    check("cube", all(abs(abs(e["angle"]) - math.pi / 2) < 1e-12 for e in flat["edges"]))
    kinds = {line["kind"] for line in flat["pieces"][0]["lines"]}
    check("cube", len(kinds) == 2, f"all folds alike: {kinds}")
    outline = flat["pieces"][0]["lines"][0]["points"]
    border = np.linalg.norm(outline - np.roll(outline, 1, axis=0), axis=1).sum()
    check("cube", abs(border - 14) < 1e-9, f"outline {border}")
    points, faces = cube()
    inside = io.mesh_unroll(lib, points, [f[::-1] for f in faces])
    signs = {e["angle"] > 0 for e in flat["edges"] + inside["edges"]}
    check("cube", len(signs) == 2, "from behind mountains are valleys")


def test_surfaces():
    for name, mesh, most in (
        ("tube", tube(24, 6), 1),
        ("cone", tube(24, 6, 1.0, 0.3), 1),
        ("dome", dome(20), 1),
        ("saddle", saddle(20), 16),
        ("torus", torus(40, 16), 1),
        ("sphere", sphere(16, 24), 1),
    ):
        # a saddle bends its quads: they become triangles
        for weight in range(6):
            flat = check_unfolded(
                f"{name}, weight {weight}",
                mesh,
                name not in ("saddle", "dome"),
                2e-4,
                weight=weight,
            )

            if weight == 0:
                check(name, len(flat["pieces"]) <= most, f"{len(flat['pieces'])} pieces")

        check_unfolded(f"{name} of triangles", triangles(mesh), off=2e-4)


def test_places():
    points, faces = sphere(12, 16)
    base = len(io.mesh_unroll(lib, points, faces)["pieces"])
    turn, _ = np.linalg.qr(np.random.default_rng(1).normal(size=(3, 3)))

    for scale in (1e-3, 1e3):
        moved = np.asarray(points) @ turn.T * scale + 100 * scale
        flat = io.mesh_unroll(lib, moved, faces)
        check("size and place", len(flat["pieces"]) <= base + 1, f"{scale}: {len(flat['pieces'])}")
        first = io.mesh_unroll(lib, moved, faces)
        check("same again", np.array_equal(first["points"], flat["points"]))


# ---- limits --------------------------------------------------------------------------------------


def test_limits():
    mesh = tube(24, 6)
    flat = check_unfolded("max faces", mesh, max_faces=10)
    check("max faces", max(len(p["faces"]) for p in flat["pieces"]) <= 10)
    flat = check_unfolded("max angle", cube(), max_angle=1.0)
    check("max angle", len(flat["pieces"]) == 6)
    flat = check_unfolded("sheet", mesh, sheet_width=2.0, sheet_height=1.2)
    check("sheet", all(p["fits"] for p in flat["pieces"]) and len(flat["pieces"]) >= 8)

    for piece in flat["pieces"]:
        outline = piece["lines"][0]["points"]
        angles = np.linspace(0, math.pi, 721)
        x = outline @ np.array([np.cos(angles), np.sin(angles)])
        y = outline @ np.array([-np.sin(angles), np.cos(angles)])
        wide, high = np.ptp(x, axis=0), np.ptp(y, axis=0)
        check("sheet", bool(((wide <= 2.02) & (high <= 1.22)).any()), "too large")

    flat = io.mesh_unroll(lib, *cube(), sheet_width=0.5, sheet_height=0.5)
    check("sheet", len(flat["pieces"]) == 6 and not any(p["fits"] for p in flat["pieces"]))


def test_wishes():
    points, faces = cube()
    flat = io.mesh_unroll(lib, points, faces, [(0, 1, -1.0), (0, 2, 0.0)])
    state = {
        frozenset((faces[e["face_a"]][e["side_a"]], faces[e["face_a"]][(e["side_a"] + 1) % 4])): e[
            "state"
        ]
        for e in flat["edges"]
    }
    check("wishes", state[frozenset((0, 1))] == io.CUT and state[frozenset((0, 2))] == io.FOLD)
    points, faces = grid(lambda u, v: (4 * u, 4 * v, 0), 4, 4)
    flat = check_unfolded("slit", (points, faces), wishes=[(7, 12, -1.0)])
    kinds = [line["kind"] for line in flat["pieces"][0]["lines"]]
    check("slit", kinds.count(io.SLIT) == 1 and kinds.count(io.FLAT) == 23, str(kinds))


# ---- shapes ---------------------------------------------------------------------------------------


def fill(piece):
    """The share of its smallest rectangle that an outline fills."""
    from shapely.geometry import Polygon

    outline = Polygon(piece["lines"][0]["points"])

    return outline.area / outline.minimum_rotated_rectangle.area


def test_strips():
    flat = check_unfolded("torus in strips", torus(40, 16), shape=1)
    check("torus in strips", len(flat["pieces"]) == 40)
    check("torus in strips", all(len(p["faces"]) == 16 for p in flat["pieces"]))

    for piece in flat["pieces"]:
        wide, high = np.ptp(piece["lines"][0]["points"], axis=0)
        check("torus in strips", wide > 9 * high, f"lies across: {wide} x {high}")

    for shape in (1, 2, 3):
        for name, mesh in (("saddle", triangles(saddle(16))), ("sphere", sphere(16, 24))):
            loose = check_unfolded(
                f"{name}, shape {shape}", mesh, False, 2e-4, shape=shape, regular=0.7
            )
            strict = check_unfolded(
                f"{name}, shape {shape}", mesh, False, 2e-4, shape=shape, regular=0.95, min_faces=1
            )
            check(f"{name}, shape {shape}", len(loose["pieces"]) <= len(strict["pieces"]))

            if shape == 3:
                large = [p for p in strict["pieces"] if len(p["faces"]) > 1]
                check("blocks", min(map(fill, large)) > 0.94, f"{min(map(fill, large))}")

    # an arc of quads is one curved strip, and several straight ones
    def arc(u, v):
        r = 10 + v
        return r * math.cos(3 * u), r * math.sin(3 * u), 0.3 * math.sin(40 * u)

    mesh = grid(arc, 40, 1)
    counts = [len(io.mesh_unroll(lib, *mesh, shape=k)["pieces"]) for k in (1, 2)]
    check("arc", counts[1] == 1 < counts[0], f"{counts}")
    flat = check_unfolded(
        "strips, flattened", triangles(saddle(16)), False, 2e-4, shape=1, method=1
    )
    check("strips, flattened", len(flat["pieces"]) > 4)


def test_best_shape():
    size = {"sheet_width": 7.0, "sheet_height": 4.5}

    for name, mesh in (("torus", torus(40, 16)), ("dome", dome(12))):
        found = {}

        for straightness in (0.0, 1.0):
            flat = check_unfolded(
                f"{name}, best shape", mesh, False, 2e-4, shape=4, straightness=straightness, **size
            )
            tries = flat["tries"]
            taken = [t for t in tries if t["taken"]]
            check("best shape", len(tries) == 16 and len(taken) == 1)
            check("best shape", taken[0]["pieces"] == len(flat["pieces"]))
            check("best shape", all(p["fits"] for p in flat["pieces"]))
            area = sum(abs(ring_area(flat["points"][f])) for f in flat["faces"])
            check(
                "best shape",
                all(t["sheets"] * 31.5 >= 0.99 * area for t in tries),
                "less than the area",
            )
            found[straightness] = taken[0]

        check("best shape", found[0.0]["sheets"] < tries[0]["sheets"] + 0.5, "worse than free")

    check("best shape", not io.create_raw(lib, *cube(), shape=4), "without a sheet")
    plate = grid(lambda u, v: (u, v, 0), 1, 1)

    for side in (1e-3, 1e-9):
        flat = io.mesh_unroll(lib, *plate, shape=4, sheet_width=side, sheet_height=side)
        check("tiny sheet", not flat["pieces"][0]["fits"])

    for wide, high in ((400, 400), (1000, 7), (3000, 2)):
        flat = io.mesh_unroll(
            lib,
            *grid(lambda u, v: (40 * u, 40 * v, 0), 40, 40),
            shape=4,
            max_faces=1,
            sheet_width=wide,
            sheet_height=high,
        )
        sheets = flat["tries"][0]["sheets"]
        least = 1600 / (wide * high)
        check("small pieces", least <= sheets <= max(1.0, 1.5 * least), f"{sheets} for {least}")


def test_blocks_flattened():
    mesh = triangles(saddle(12))
    flat = check_unfolded("blocks, flattened", mesh, False, 2e-4, method=1, shape=3, regular=0.85)
    large = [p for p in flat["pieces"] if len(p["faces"]) > 1]
    check("blocks, flattened", min(map(fill, large)) > 0.84, f"{min(map(fill, large))}")


# ---- meshes that go wrong easily -----------------------------------------------------------------


def test_no_loose_faces():
    """Strips and blocks leave no piece of one face, unless it is told to."""
    for name, mesh in (
        ("saddle", saddle(14)),
        ("saddle triangles", triangles(saddle(14))),
        ("torus", torus(40, 16)),
        ("sphere", triangles(sphere(16, 24))),
    ):
        for shape in (1, 2, 3):
            flat = check_unfolded(f"loose faces {name} {shape}", mesh, shape=shape)
            sizes = [len(p["faces"]) for p in flat["pieces"]]
            check(f"loose faces {name} {shape}", min(sizes) > 1, f"{sorted(sizes)[:5]}")

    loose = io.mesh_unroll(lib, *triangles(saddle(14)), shape=3, min_faces=1)
    check("loose faces", min(len(p["faces"]) for p in loose["pieces"]) == 1, "min_faces = 1")
    large = io.mesh_unroll(lib, *triangles(saddle(14)), shape=1, min_faces=6)
    small = sum(len(p["faces"]) < 6 for p in large["pieces"])
    check("loose faces", small <= 0.2 * len(large["pieces"]), f"{small} with fewer than 6 faces")


def space_area(points, faces):
    return sum(newell(np.asarray(points, float)[list(f)]) for f in faces)


def test_stripes():
    meshes = {
        "tube": (tube(24, 12), 0.03),
        "torus": (torus(40, 16), 0.05),
        "torus triangles": (triangles(torus(40, 16)), 0.05),
        "saddle": (triangles(saddle(14)), 0.03),
        "sphere": (sphere(16, 24), 0.05),
        "dome": (triangles(dome(14)), 0.03),
    }

    for name, (mesh, off) in meshes.items():
        area = space_area(*mesh)
        width = math.sqrt(area) / 16

        for direction in range(4):
            label = f"stripes {name} {direction}"
            flat = io.mesh_unroll(
                lib, *mesh, shape=5, stripe_direction=direction, stripe_width=width
            )
            points, faces = flat["stripes"]
            pieces = flat["pieces"]
            check(label, abs(space_area(points, faces) / area - 1) < off, "covers the mesh")
            check(label, max(p["length_error"] for p in pieces) < 1e-5, "keeps lengths")
            check(label, sorted(f for p in pieces for f in p["faces"]) == list(range(len(faces))))
            check(label, min(len(p["faces"]) for p in pieces) > 1, "a loose face")
            shared = overlapping([flat["points"][f] for f in flat["faces"]])
            check(label, shared < 1e-4 * width * width, f"overlap {shared}")
            mean = len(faces) / len(pieces)
            check(label, mean > 8, f"{mean:.1f} faces per piece")
            sides = {}

            for f in faces.tolist():
                for a, b in zip(f, f[1:] + f[:1]):
                    sides[min(a, b), max(a, b)] = sides.get((min(a, b), max(a, b)), 0) + 1

            closed = name in ("torus", "torus triangles", "sphere")
            opened = sum(n == 1 for n in sides.values()) / len(sides)
            many = sum(n > 2 for n in sides.values())
            check(label, many <= 0.01 * len(sides), f"{many} edges with three faces")
            check(label, opened < (0.01 if closed else 0.2), f"{opened:.1%} of the edges are open")

    # the sheet, also round flaps
    mesh = triangles(torus(40, 16))
    flat = io.mesh_unroll(
        lib, *mesh, shape=5, stripe_width=0.5, flaps=2, sheet_width=4, sheet_height=2
    )
    check("stripes on a sheet", all(p["fits"] for p in flat["pieces"]))

    # a guide turns the stripes: a flat square has no direction of its own
    square = triangles(grid(lambda u, v: (u, v, 0.0), 20, 20))

    for way in ((1, 0), (0, 1), (1, 1)):
        guide = [(0.5 + k * way[0], 0.5 + k * way[1], 0.0) for k in (-0.3, 0.0, 0.3)]
        flat = io.mesh_unroll(lib, *square, shape=5, stripe_width=0.1, guides=[guide])
        points, faces = flat["stripes"]
        fold = [e for e in flat["edges"] if e["state"] == io.CUT]
        ends = [
            points[faces[e["face_a"]][(e["side_a"] + 1) % 3]]
            - points[faces[e["face_a"]][e["side_a"]]]
            for e in fold
        ]
        unit = np.array([*way, 0]) / math.hypot(*way)
        share = sum(abs(e @ unit) for e in ends) / sum(np.linalg.norm(e) for e in ends)
        check(f"guide {way}", share > 0.85, f"{share:.2f} of the cuts run along it")


def test_flaps():
    plain = io.mesh_unroll(lib, *cube())
    cuts = sum(e["state"] == io.CUT for e in plain["edges"])
    area = ring_area(plain["pieces"][0]["lines"][0]["points"])

    for where, count in ((1, cuts), (2, 2 * cuts)):
        flat = io.mesh_unroll(lib, *cube(), flaps=where, flap_width=0.1, flap_angle=math.pi / 4)
        lines = flat["pieces"][0]["lines"]
        folds = [line for line in lines if line["kind"] == io.FLAP]
        check("flaps of a cube", len(folds) == count, f"{len(folds)} of {count}")
        side = np.linalg.norm(folds[0]["points"][1] - folds[0]["points"][0])
        more = ring_area(lines[0]["points"]) - area
        check("flaps of a cube", abs(more - count * 0.1 * (side - 0.1)) < 1e-9, f"area {more}")

    for name, mesh in (("saddle", triangles(saddle(14))), ("torus", torus(40, 16))):
        for shape in (0, 1, 5):
            flat = io.mesh_unroll(lib, *mesh, shape=shape, flaps=3)
            rings = [p["lines"][0]["points"] for p in flat["pieces"]]
            folds = sum(line["kind"] == io.FLAP for p in flat["pieces"] for line in p["lines"])
            check(f"flaps {name} {shape}", folds > 0)

            if shape == 5:  # the others may have slits, which touch themselves
                from shapely.geometry import Polygon

                valid = all(Polygon(ring).is_valid for ring in rings)
                check(f"flaps {name} {shape}", valid, "an outline crosses itself")


def rivets_of(flat):
    """Per rivet its holes as (piece, point)."""
    found = {}

    for n, piece in enumerate(flat["pieces"]):
        for line in piece["lines"]:
            if line["kind"] == io.RIVET:
                found.setdefault(line["carried"], []).append((n, line["points"][0]))

    return found


def test_rivets():
    """The two holes of a rivet lie at the same place beside the same cut."""
    from shapely.geometry import Point, Polygon

    size = 0.02
    meshes = (
        ("cube", cube(), {"flap_width": 0.2}),
        ("saddle", triangles(saddle(14)), {"shape": 5, "stripe_width": 0.3}),
        ("torus", torus(40, 16), {"shape": 5, "flaps": 2}),
        ("torus strips", torus(40, 16), {"shape": 1}),
        ("dome", triangles(dome(14)), {"method": 1, "shape": 1, "max_stretch": 0.05}),
    )

    for name, mesh, options in meshes:
        options = {"flaps": 1, "rivet_size": size, **options}
        flat = io.mesh_unroll(lib, *mesh, **options)
        rivets = rivets_of(flat)
        check(f"rivets {name}", len(rivets) > 4, f"{len(rivets)} rivets")
        points, faces = flat["points"], flat["faces"]
        cuts = []

        for e in flat["edges"]:
            if e["state"] != io.CUT:
                continue

            ends = []

            for side in ("a", "b"):
                face, k = faces[e[f"face_{side}"]], e[f"side_{side}"]
                ends.append((points[face[k]], points[face[(k + 1) % len(face)]]))

            cuts.append(ends)

        worst = 0.0

        for holes in rivets.values():
            check(f"rivets {name}", len(holes) == 2, "two holes")
            (_, one), (_, two) = holes
            off = math.inf

            for (p, q), (r, s) in cuts:
                for a, b in ((one, two), (two, one)):
                    for c, d in (((p, q), (s, r)), ((p, q), (r, s))):
                        first = abs(math.dist(a, c[0]) - math.dist(b, d[0]))
                        second = abs(math.dist(a, c[1]) - math.dist(b, d[1]))
                        near = math.dist(a, c[0]) + math.dist(a, c[1]) < 1.5 * math.dist(*c)
                        off = min(off, max(first, second) if near else math.inf)

            worst = max(worst, off)

        check(f"rivets {name}", worst < 1e-6, f"holes {worst} apart")

        for n, piece in enumerate(flat["pieces"]):
            ring = Polygon(piece["lines"][0]["points"]).buffer(0)
            at = [p for holes in rivets.values() for m, p in holes if m == n]
            free = [ring.exterior.distance(Point(p)) for p in at if ring.contains(Point(p))]
            check(f"rivets {name}", len(free) == len(at), "a hole outside its piece")
            check(f"rivets {name}", min(free, default=1) > 1.49 * size, "too near an edge")
            close = [math.dist(a, b) for k, a in enumerate(at) for b in at[:k]]
            check(f"rivets {name}", min(close, default=1) > 2.99 * size, "holes too near")

    none = io.mesh_unroll(lib, *cube(), flaps=1, flap_width=0.05, rivet_size=0.1)
    check("rivets without room", not rivets_of(none))
    check("no rivets", not rivets_of(io.mesh_unroll(lib, *cube(), flaps=1)))


def test_older_caller():
    """A program built before the last settings were added gets the same result, and no rivets."""
    older = io.Settings.rivet_size.offset
    now = io.mesh_unroll(lib, *cube(), flaps=1)
    before = io.mesh_unroll(lib, *cube(), flaps=1, struct_size=older, rivet_size=0.02)
    check("older caller", repr(before["pieces"]) == repr(now["pieces"]), "another result")

    handle = io.create_raw(lib, *cube(), struct_size=older - 8)
    check("too few settings", not handle, "accepted")


def test_odd_meshes():
    points, faces = tube(12, 3)
    turned = [f[::-1] if k % 3 == 0 else f for k, f in enumerate(faces)]
    mixed = io.mesh_unroll(lib, points, turned)
    check("turned faces", len(mixed["pieces"]) == 1)
    areas = {round(abs(ring_area(mixed["points"][f])), 9) for f in mixed["faces"]}
    check("turned faces", len(areas) == 1)

    flat = check_unfolded("hole", flat_ring())
    kinds = [line["kind"] for line in flat["pieces"][0]["lines"]]
    check("hole", kinds.count(io.HOLE) == 1 and len(flat["pieces"]) == 1, str(kinds))

    warped = ([(0, 0, 0), (1, 0, 0), (1, 1, 0.5), (0, 1, 0)], [[0, 1, 2, 3]])
    flat = check_unfolded("warped quad", warped, False)
    folds = [line["kind"] for line in flat["pieces"][0]["lines"]]
    check("warped quad", len(folds) == 2 and len(flat["edges"]) == 4, str(folds))

    concave = [(0, 0, 0), (4, 0, 0), (4, 3, 0), (2, 1, 0), (0, 3, 0)]
    beside = [(2, 1, 0), (4, 3, 0), (2, 4, 1), (0, 3, 0)]
    flat = check_unfolded("concave", (concave + beside, [[0, 1, 2, 3, 4], [5, 6, 7], [5, 7, 8]]))
    check("concave", len(flat["pieces"]) >= 1)

    book = (
        [(0, 0, 0), (0, 0, 1), (1, 0, 0), (0, 1, 0), (-1, -1, 0)],
        [[0, 1, 2], [0, 1, 3], [0, 1, 4]],
    )
    check("three at an edge", len(check_unfolded("three at an edge", book)["pieces"]) == 3)

    def band(u, v):
        a, w = 2 * math.pi * u, v - 0.5
        r = 3 + w * math.cos(a / 2)
        return r * math.cos(a), r * math.sin(a), w * math.sin(a / 2)

    points, faces = grid(band, 30, 1)
    twisted = check_unfolded("Moebius band", (points, faces), False)
    check("Moebius band", len(twisted["pieces"]) == 1)

    points, faces = cube()
    two = (
        points + [(x + 5, y, z) for x, y, z in points],
        faces + [[c + 8 for c in f] for f in faces],
    )
    check("two bodies", len(check_unfolded("two bodies", two)["pieces"]) == 2)

    loose = [points[c] for f in faces for c in f], [list(range(4 * k, 4 * k + 4)) for k in range(6)]
    check("loose corners", len(check_unfolded("loose corners", loose)["pieces"]) == 1)

    odd = io.mesh_unroll(lib, points, [*faces, [0, 0, 1], [], [0, 1], [0, 0, 1, 3, 3, 2]])
    check("faces without area", odd["faces"][6] == [-1] * 3 and odd["faces"][8] == [-1, -1])
    check("corners twice", odd["faces"][9][0] == odd["faces"][9][1] >= 0)
    check("nothing", io.mesh_unroll(lib, [], [])["pieces"] == [])


def carried_of(flat, k):
    return [line["points"] for p in flat["pieces"] for line in p["lines"] if line["carried"] == k]


def line_length(lines):
    return sum(np.linalg.norm(np.diff(line, axis=0), axis=1).sum() for line in lines)


def test_carried():
    """Lines and points on a mesh keep their lengths and their places on the faces."""
    points, faces = tube(24, 6)
    ring = [(math.cos(a), math.sin(a), 1.3) for a in np.linspace(0.1, 5.9, 80)]
    spiral = [(math.cos(a), math.sin(a), 0.2 + 0.4 * a) for a in np.linspace(0.05, 6.2, 400)]
    flat = io.mesh_unroll(lib, points, faces, carried=[ring, spiral, points[:7], [points[9]]])
    around = 24 * 2 * math.sin(math.pi / 24)  # the 24-gon in the unit circle
    laid = line_length(carried_of(flat, 0))
    check("ring on a tube", abs(laid - 5.8 / (2 * math.pi) * around) < 0.02, f"{laid}")
    laid = line_length(carried_of(flat, 1))
    exact = math.hypot(6.15 / (2 * math.pi) * around, 0.4 * 6.15)
    check("spiral on a tube", abs(laid / exact - 1) < 0.01, f"{laid} for {exact}")
    check("line along an edge", len(carried_of(flat, 2)) == 1)
    check("line along an edge", abs(line_length(carried_of(flat, 2)) - 3) < 1e-6)
    mark = carried_of(flat, 3)
    corner = [f[faces[k].index(9)] for k, f in enumerate(flat["faces"]) if 9 in faces[k]]
    near = min(np.linalg.norm(flat["points"][c] - mark[0][0]) for c in corner)
    check("point on a mesh", len(mark) == 1 and len(mark[0]) == 1 and near < 1e-6)

    # where the cube is cut the line parts
    square = [(1, 0.5, 0.5), (0.5, 1, 0.5), (0, 0.5, 0.5), (0.5, 0, 0.5), (1, 0.5, 0.5)]
    laid = carried_of(io.mesh_unroll(lib, *cube(), carried=[square]), 0)
    check("line round a cube", abs(line_length(laid) - 4) < 1e-3, f"{line_length(laid)}")
    curve = [
        (math.sin(t) * math.cos(5 * t), math.sin(t) * math.sin(5 * t), math.cos(t))
        for t in np.linspace(0.3, 2.8, 300)
    ]

    for method in (0, 1):
        flat = io.mesh_unroll(lib, *sphere(12, 16), carried=[curve], method=method, max_faces=60)
        check("curve on a sphere", outside(flat) < 1e-3, f"method {method}: {outside(flat)}")


def test_lines_past_the_mesh():
    plate = [(0, 0, 0), (4, 0, 0), (4, 4, 0), (0, 4, 0)], [[0, 1, 2, 3]]
    flat = io.mesh_unroll(lib, *plate, carried=[[(-10, -4, 0), (14, 8, 0)]])
    line = np.concatenate(carried_of(flat, 0))
    inside = (np.minimum(line, 4 - line) > 1e-3).all(axis=1)  # both ways off the border
    check("line past a plate", not inside.any(), f"{line[inside][:3]}")
    length = line_length(carried_of(flat, 0))
    # along the border to (0, 1), across to (4, 3), along the border
    check("line past a plate", abs(length - (2 + math.hypot(4, 2))) < 1e-3, f"{length}")

    points, faces = triangles(grid(lambda u, v: (2.6e6 + u, 1.2e6 + v, 0), 1, 2))
    line = [
        (2.6e6 + 0.1, 1.2e6 + 0.1, 0),
        (2.6e6 + 0.7, 1.2e6 + 0.5, 0),
        (2.6e6 + 0.9, 1.2e6 + 0.9, 0),
    ]
    flat = io.mesh_unroll(lib, points, faces, carried=[line], tolerance=1e-10)
    check("line far from the origin", len(carried_of(flat, 0)) < 9)
    far = io.create_raw(lib, *cube(), carried=[[(1e155, 0, 0)]])
    check("line too far away", not far)


def outside(flat):
    """The furthest a carried point lies outside of its piece."""
    from shapely.geometry import Point
    from shapely.geometry import Polygon

    return max(
        Polygon(piece["lines"][0]["points"]).distance(Point(p))
        for piece in flat["pieces"]
        for line in piece["lines"]
        if line["kind"] == io.CARRIED
        for p in line["points"]
    )


def test_found_by_review():
    """Meshes that once went wrong."""
    points = [(0, 0, 0), (5, 0, 0), (10, 0, 0), (10, 1, 0), (5, 1, 0), (0, 1, 0), (2.5, 1.3, 0)]
    long = points, [[0, 1, 2, 3, 4, 5], [5, 4, 6]]
    flat = io.mesh_unroll(lib, *long, method=1, sheet_width=5, sheet_height=5)
    check("long face beside a small one", len(flat["pieces"]) == 2)

    points = [(0, 0, 0), (2, 0, 0), (0, 1, 0), (0, 0, 1)]
    solid = points, [[0, 2, 1], [0, 1, 3], [1, 2, 3], [2, 0, 3]]
    flat = check_unfolded("one cut in a solid", solid, False, wishes=[(0, 1, -1.0)], method=1)
    check("one cut in a solid", all(p["length_error"] < 0.9 for p in flat["pieces"]))

    pole = [(0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 0), (0, 0, 1)], [[0, 1, 2, 3], [0, 2, 4]]
    warped = [(0, 0, 0), (1, 0, 0), (1, 1, 0.5), (0, 1, 0), (2, 2, 5)]

    for mesh in (pole, (warped, [[0, 1, 2, 3], [1, 3, 4], [0, 2, 4]])):
        for edge in io.mesh_unroll(lib, *mesh)["edges"]:
            check("sides", edge["side_a"] >= 0 and (edge["face_b"] < 0 or edge["side_b"] >= 0))

    flat = io.mesh_unroll(lib, warped[:4], [[0, 1, 2, 3]], sheet_width=0.9, sheet_height=0.9)
    check("large warped face", len(flat["pieces"]) == 1 and not flat["pieces"][0]["fits"])

    square = [
        (0, 0, 0),
        (3, 0, 0),
        (3, 3, 0),
        (0, 3, 0),
        (1, 1, 0),
        (1, 2, 0),
        (2, 2, 0),
        (2, 1, 0),
    ]
    for method in (0, 1):
        flat = io.mesh_unroll(lib, square, [[0, 1, 2, 3, 0, 4, 5, 6, 7, 4]], method=method)
        piece = flat["pieces"][0]
        check("bridge to a hole", len(flat["pieces"]) == 1 and piece["length_error"] < 1e-9)

    plate = grid(lambda u, v: (4 * u, 4 * v, 0), 4, 4)
    flat = io.mesh_unroll(lib, *plate, sheet_width=1.5)
    check("only a width", len(flat["pieces"]) == 4, f"{len(flat['pieces'])}")
    needle = io.mesh_unroll(
        lib, [(0, 0, 0), (1.3, 0, 0), (0.6, 0.01, 0)], [[0, 1, 2]], sheet_width=1, sheet_height=1
    )
    check("across the sheet", bool(needle["pieces"][0]["fits"]))
    twice = io.mesh_unroll(lib, [(0, 0, 0), (1, 0, 0), (0, 1, 0)], [[0, 1, 2], [2, 1, 0]], weight=4)
    check("two sides of a sheet", len(twice["pieces"]) == 1)
    thin = io.mesh_unroll(lib, [(0, 0, 0), (1, 0, 0), (0.5, 1.5e-5, 0)], [[0, 1, 2]])
    check("thin triangle", thin["pieces"][0]["lines"][0]["kind"] == io.OUTLINE)
    flat = io.mesh_unroll(lib, *cube(), tolerance=1e-30)
    check("no tolerance", len(flat["pieces"]) == 1)

    rng = np.random.default_rng(3)

    for _ in range(20 if QUICK else 200):
        n = int(rng.integers(5, 12))
        inner = [
            (math.cos(a), math.sin(a), rng.normal(0, 0.6)) for a in np.arange(n) * 2 * math.pi / n
        ]
        outer = [(2 * x, 2 * y, rng.normal(0, 0.6)) for x, y, _ in inner]
        ring = [[k, n + k, n + (k + 1) % n, (k + 1) % n] for k in range(n)]
        mesh = [*inner, *outer], [list(range(n)), *ring]

        for method in (0, 1):
            flat = io.mesh_unroll(lib, *mesh, method=method)
            sides = [d["face_b"] < 0 or d["side_b"] >= 0 for d in flat["edges"]]
            check("warped faces", all(sides) and np.isfinite(flat["points"]).all())


def test_bad_input():
    points, faces = cube()
    refused = [
        io.create_raw(lib, points, [[0, 1, 99]]),
        io.create_raw(lib, points, [[0, 1, -1]]),
        io.create_raw(lib, [(math.nan, 0, 0), *points], faces),
        io.create_raw(lib, points, faces, [(0, 99, 1.0)]),
        io.create_raw(lib, points, faces, [(0, 1, math.inf)]),
        io.create_raw(lib, points, faces, carried=[[(0, 0, math.nan)]]),
        io.create_raw(lib, points, faces, method=7),
        io.create_raw(lib, points, faces, weight=9),
        io.create_raw(lib, points, faces, tolerance=math.nan),
        io.create_raw(lib, points, faces, struct_size=8),
    ]
    check("bad input", not any(refused), str(refused))
    check("bad input", lib.on_mesh_unroll_counts(None, None) < 0)


# ---- boundary first flattening -------------------------------------------------------------------


def angle_error(mesh, flat):
    """Mean difference of the angles of the triangles in radians."""
    points, faces = np.asarray(mesh[0], float), mesh[1]
    off = []

    for face, laid in zip(faces, flat["faces"]):
        for p, sign in ((points[face], 1), (flat["points"][laid], -1)):
            sides = np.roll(p, -1, axis=0) - p
            unit = sides / np.linalg.norm(sides, axis=1)[:, None]
            off.append(sign * np.arccos(np.clip(-(unit * np.roll(unit, 1, axis=0)).sum(1), -1, 1)))

    return float(np.mean(np.abs(np.add(off[::2], off[1::2]))))


def test_flattening():
    for name, mesh in (
        ("tube", tube(24, 6)),
        ("cone", tube(24, 6, 1, 0.3)),
        ("plate", flat_ring()),
    ):
        flat = io.mesh_unroll(lib, *triangles(mesh), method=1)
        errors = [max(p["length_error"], p["area_error"]) for p in flat["pieces"]]
        check(f"flatten {name}", len(errors) == 1 and errors[0] < 1e-6, str(errors))

    before = None

    for n in (10, 20) if QUICK else (10, 20, 40):
        mesh = triangles(dome(n))
        flat = io.mesh_unroll(lib, *mesh, method=1)
        error = angle_error(mesh, flat)
        check("flatten dome", len(flat["pieces"]) == 1)
        check("flatten dome", before is None or error < 0.7 * before, f"{error} after {before}")
        before = error
        outline = flat["pieces"][0]["lines"][0]["points"]
        border = sum(
            math.dist(
                mesh[0][mesh[1][e["face_a"]][e["side_a"]]],
                mesh[0][mesh[1][e["face_a"]][(e["side_a"] + 1) % 3]],
            )
            for e in flat["edges"]
            if e["state"] == io.BORDER
        )
        laid = np.linalg.norm(outline - np.roll(outline, 1, axis=0), axis=1).sum()
        check("flatten dome", abs(laid / border - 1) < 0.01, f"border {laid}, in space {border}")

    for name, mesh in (("sphere", sphere(16, 24)), ("torus", torus(40, 16))):
        mesh = triangles(mesh)

        for limits in (
            {},
            {"max_faces": 40},
            {"max_stretch": 0.05},
            {"sheet_width": 1.5, "sheet_height": 1},
        ):
            flat = check_unfolded(f"flatten {name}, {limits}", mesh, False, method=1, **limits)
            stretched = max(p["length_error"] for p in flat["pieces"])
            check(f"flatten {name}", stretched <= limits.get("max_stretch", 9), f"{stretched}")
            check(f"flatten {name}", all(p["fits"] for p in flat["pieces"]), "too large")
            check(
                f"flatten {name}",
                max(len(p["faces"]) for p in flat["pieces"]) <= limits.get("max_faces", 9e9),
            )


def test_speed():
    mesh = torus(60, 30) if QUICK else torus(300, 100)

    for method in (0, 1):
        start = time.perf_counter()
        io.mesh_unroll(lib, *mesh, method=method, weight=1)
        took = time.perf_counter() - start
        print(f"  {len(mesh[1])} faces, method {method}: {took:.2f} s")
        check("speed", took < 30)


TESTS = [value for name, value in list(globals().items()) if name.startswith("test_")]

if __name__ == "__main__":
    for test in TESTS:
        test()

    print(f"{bad} failures" if bad else "mesh unroll: all good")
    sys.exit(1 if bad else 0)
