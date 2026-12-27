"""Outlines with holes out of OBJ, PLY and JSON files, see on_polygons_read.

python polygon_file_test.py path/to/nfp_nest.so
"""

import ctypes as C
import json
import pathlib
import struct
import sys
import tempfile

lib = C.CDLL(str(pathlib.Path(sys.argv[1]).resolve()))
ROOT = pathlib.Path(__file__).resolve().parents[4]
FOLDER = pathlib.Path(tempfile.mkdtemp())
lib.on_polygons_read.restype = C.c_void_p
lib.on_polygons_read.argtypes = [C.c_char_p, C.c_double]
lib.on_polygons_error.restype = lib.on_polygons_name.restype = C.c_char_p
lib.on_polygons_error.argtypes = lib.on_polygons_destroy.argtypes = [C.c_void_p]
lib.on_polygons_name.argtypes = [C.c_void_p, C.c_int]
lib.on_polygons_counts.argtypes = [C.c_void_p, C.c_void_p]
lib.on_polygons_get.argtypes = [C.c_void_p] * 4
bad = 0


def check(ok, name):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", name)


def read(path):
    """[(name, rings)], or the error as text."""
    file = lib.on_polygons_read(str(path).encode(), 0)

    try:
        if error := lib.on_polygons_error(file).decode():
            return error

        counts = (C.c_int * 3)()
        lib.on_polygons_counts(file, counts)
        rings, sizes, xy = (
            (C.c_int * counts[0])(),
            (C.c_int * counts[1])(),
            (C.c_double * (2 * counts[2]))(),
        )
        lib.on_polygons_get(file, rings, sizes, xy)
        points, sizes = iter(zip(xy[::2], xy[1::2])), iter(sizes)
        names = [lib.on_polygons_name(file, i).decode() for i in range(counts[0])]

        return [
            (name, [[next(points) for _ in range(next(sizes))] for _ in range(n)])
            for name, n in zip(names, rings)
        ]
    finally:
        lib.on_polygons_destroy(file)


def read_text(name, content):
    path = FOLDER / name
    path.write_bytes(content if isinstance(content, bytes) else content.encode())

    return read(path)


def area(ring):
    return abs(sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(ring, ring[1:] + ring[:1]))) / 2


def areas(result):
    """Per polygon the areas of its rings, or the error."""
    return (
        result
        if isinstance(result, str)
        else [[round(area(r), 6) for r in rings] for _, rings in result]
    )


def fails(result, words):
    return isinstance(result, str) and words in result


def box(x, y, z, w, d, h, first=1):
    """Points and faces with four corners of a box, for OBJ."""
    points = [
        (x + i * w, y + j * d, z + k * h)
        for k in (0, 1)
        for i, j in ((0, 0), (1, 0), (1, 1), (0, 1))
    ]
    faces = [(3, 2, 1, 0), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]

    return "".join("v %g %g %g\n" % p for p in points) + "".join(
        "f " + " ".join(str(first + c) for c in f) + "\n" for f in faces
    )


SQUARES = "v 0 0 0\nv 10 0 0\nv 10 10 0\nv 0 10 0\nv 2 2 0\nv 4 2 0\nv 4 4 0\nv 2 4 0\n"
# a square with a square hole, as faces around the hole
FRAME = SQUARES + "f 1 2 6 5\nf 2 3 7 6\nf 3 4 8 7\nf 4 1 5 8\n"

# ---- OBJ
result = read_text(
    "lines.obj",
    "# two\no first part \n"
    + SQUARES
    + "l 1 2 3 4 1\nl 5 6 7 8 5\no second\nv 20 0 0\nv 25 0 0\nv 20 4 0\nl -3 -2 -1 -3\n",
)
check(
    areas(result) == [[100, 4], [10]] and [n for n, _ in result] == ["first part", "second"],
    "obj: closed lines, holes, names, numbers from the end",
)
check(min(p[0] for p in result[1][1][0]) == 20, "obj: flat parts keep their place")
check(areas(read_text("faces.obj", "o a\n" + FRAME)) == [[100, 4]], "obj: border of faces")
windows = FRAME.replace("\n", "\r\n").replace("f 1 2 6 5", "f 1/1 2/2/2 \\\r\n 6//3 5")
check(
    areas(read_text("crlf.OBJ", windows)) == [[100, 4]],
    "obj: Windows lines, slashes, a line that goes on",
)
island = SQUARES + "v 2.5 2.5 0\nv 3 2.5 0\nv 3 3 0\nl 1 2 3 4 1\nl 5 6 7 8 5\nl 9 10 11 9\n"
check(
    sorted(areas(read_text("unnamed.obj", island))) == [[0.125], [100, 4]],
    "obj: a part inside a hole is a part",
)
concave = "o c\nv 0 0 0\nv 10 0 0\nv 10 10 0\nv 5 1 0\nv 0 10 0\nf 1 2 3 4 5\n"
check(areas(read_text("concave.obj", concave)) == [[55]], "obj: a concave face with many corners")
check(
    areas(read_text("box.obj", "o plate\n" + box(5, 5, 5, 3, 20, 30))) == [[600]],
    "obj: a standing plate lies on its largest side",
)
check(
    sorted(areas(read_text("two.obj", box(0, 0, 0, 1, 20, 30) + box(50, 0, 0, 40, 20, 2, 9))))
    == [[600], [800]],
    "obj: solids without names",
)
top = "".join(
    f"v {x} {y} {z}\n" for z in (0, 2) for x, y in ((0, 0), (10, 0), (10, 10), (5, 1), (0, 10))
)
sides = "".join(f"f {i + 1} {(i + 1) % 5 + 1} {(i + 1) % 5 + 6} {i + 6}\n" for i in range(5))
check(
    areas(read_text("prism.obj", "o p\n" + top + "f 5 4 3 2 1\nf 6 7 8 9 10\n" + sides)) == [[55]],
    "obj: a solid with concave faces",
)
plates = read(ROOT / "examples/cpp_files/data/annen_plates.obj")
check(len(plates) == 16 and all(rings for _, rings in plates), "obj: 16 plates in space")
solids = read(ROOT / "examples/cpp_files/data/annen_solids.obj")
check(len(solids) == 16, "obj: 16 solids")
check(
    all(abs(area(a[1][0]) - area(b[1][0])) < 1e-3 * area(a[1][0]) for a, b in zip(plates, solids)),
    "obj: plates and solids have the same outlines",
)
parts = read(ROOT / "examples/hello/parts.obj")
check(
    len(parts) == 71 and all(area(r[0]) > sum(map(area, r[1:])) for _, r in parts),
    "obj: the example has 71 parts",
)

# ---- PLY
header = (
    "ply\nformat {} 1.0\ncomment x\nelement vertex 8\nproperty float x\nproperty double y\nproperty float z\nproperty uchar red\n"
    "element face 4\nproperty list uchar int vertex_indices\nend_header\n"
)
corners = [(0, 0), (10, 0), (10, 10), (0, 10), (2, 2), (4, 2), (4, 4), (2, 4)]
faces = [(0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
text = "".join(f"{x} {y} 0 255\n" for x, y in corners) + "".join(
    "4 %d %d %d %d\n" % f for f in faces
)
check(areas(read_text("ascii.ply", header.format("ascii") + text)) == [[100, 4]], "ply: ascii")

for order, name in (("<", "binary_little_endian"), (">", "binary_big_endian")):
    data = b"".join(struct.pack(order + "fdfB", x, y, 0, 255) for x, y in corners) + b"".join(
        struct.pack(order + "B4i", 4, *f) for f in faces
    )
    check(
        areas(read_text("binary.ply", header.format(name).encode() + data)) == [[100, 4]],
        "ply: " + name,
    )
    check(
        fails(read_text("short.ply", header.format(name).encode() + data[:-3]), "ends too early"),
        "ply: a file that ends too early",
    )

edges = (
    "ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\n"
    "element edge 4\nproperty int vertex1\nproperty int vertex2\nend_header\n"
)
check(
    areas(read_text("edges.ply", edges + "0 0 0\n10 0 0\n10 10 0\n0 10 0\n0 1\n1 2\n2 3\n3 0\n"))
    == [[100]],
    "ply: edges",
)
check(
    fails(
        read_text("index.ply", edges + "0 0 0\n10 0 0\n10 10 0\n0 10 0\n0 1\n1 2\n2 3\n3 9\n"),
        "not there",
    ),
    "ply: an edge to nowhere",
)

# ---- JSON
square, hole = [[0, 0], [10, 0], [10, 10], [0, 10]], [[2, 2], [4, 2], [4, 4], [2, 4], [2, 2]]
part = {"name": "a", "outline": square, "holes": [hole]}
result = read_text(
    "parts.json", json.dumps({"sheets": [square], "parts": [part, {**part, "copies": 2}]})
)
check(areas(result) == [[100, 4]] * 3 and result[0][0] == "a", "json: parts with holes and copies")
check(
    areas(read_text("job.json", json.dumps({"parts": [{"id": "b", "outer": square, "qty": 1}]})))
    == [[100]],
    "json: a job of the command line",
)
check(
    areas(read_text("lists.json", json.dumps([square, [square, hole]]))) == [[100], [100, 4]],
    "json: bare lists",
)
line = {
    "dtype": "compas.geometry/Polyline",
    "data": {"points": [[*p, 3.5] for p in square + square[:1]]},
}
polygon = {"dtype": "compas.geometry/Polygon", "data": {"points": hole}}
check(
    areas(read_text("compas.json", json.dumps([line, polygon, [line, line]])))
    == [[100], [4], [100, 100]],
    "json: COMPAS",
)
check(
    fails(read_text("space.json", json.dumps([[[0, 0, 0], [1, 0, 0], [1, 1, 5]]])), "not flat"),
    "json: an outline in space",
)

# ---- faults
check(fails(read(FOLDER / "none.obj"), "cannot be opened"), "no such file")
check(fails(read_text("a.stl", "solid"), "Only .obj"), "another format")
check(
    fails(
        read_text("open.obj", "o part 7\n" + SQUARES + "l 1 2 3 4\n"),
        '"part 7" has lines that cross or do not close',
    ),
    "an open line",
)
check(
    fails(read_text("cross.obj", "o x\n" + SQUARES + "l 1 3 2 4 1\n"), "cross"),
    "a line that crosses itself",
)
check(
    fails(read_text("index.obj", SQUARES + "l 1 2 9\n"), "Line 9: point 9 is not there"),
    "a point that is not there",
)
check(fails(read_text("empty.obj", ""), "no faces"), "an empty file")
check(fails(read_text("bad.json", "[1"), "JSON parse error"), "damaged JSON")
check(fails(read_text("bad.ply", "obj"), "damaged"), "damaged PLY")
check(areas(read_text("žąsis ü.obj", FRAME)) == [[100, 4]], "a path with other letters")

print("FAILED" if bad else "all passed", f"({bad} faults)" if bad else "")
sys.exit(bool(bad))
