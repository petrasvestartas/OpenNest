"""Makes the four samples annen_plates.obj, .svg, .dxf and .json from annen_solids.obj.

    python make_annen_plates.py <the library nfp_nest that the build made>

A plate becomes one outline: the union of its top and its bottom side, in the plane of the plate, with the holes that go
through. OpenNest's core finds it (on_bodies in on_core_capi.h). Only needed when the samples change. Needs shapely 2.1.
"""

import ctypes
import json
import sys
from ctypes import c_double, c_int, c_void_p
from pathlib import Path

import shapely

FOLDER = Path(__file__).resolve().parent
CREDIT = (
    "16 plates of the timber arch of the Annen head office, in millimetres. Research: IBOIS, EPFL"
)
TOLERANCE = 0.1
SHEET_WIDTH, SHEET_HEIGHT, SHEET_COUNT = 5000, 2000, 3
SPACING = 10


def read_solids(file):
    """All positions one after the other, and per object the corners of its triangles."""
    positions, solids = [], []

    for words in map(str.split, file.read_text(encoding="utf-8").splitlines()):
        if words[0] == "v":
            positions += map(float, words[1:4])
        elif words[0] == "o":
            solids.append([])
        elif words[0] == "f":
            corners = [int(word) - 1 for word in words[1:]]

            for i in range(2, len(corners)):
                solids[-1] += [corners[0], corners[i - 1], corners[i]]

    return positions, solids


def lay_flat(library, positions, solids):
    """Per plate its rings (the outline first), and the move from the model to them: 4 x 4 numbers, row by row."""
    core = ctypes.CDLL(library)
    core.on_bodies_new.restype = core.on_bodies_solve.restype = c_void_p
    bodies = c_void_p(core.on_bodies_new())
    xyz = (c_double * len(positions))(*positions)

    for corners in solids:
        core.on_bodies_add_mesh(
            bodies,
            len(positions) // 3,
            xyz,
            len(corners) // 3,
            (c_int * len(corners))(*corners),
            c_double(TOLERANCE),
        )

    whole_body, start, gap = 0, c_double(0), c_double(100)
    plates = c_void_p(
        core.on_bodies_solve(
            bodies, None, c_double(TOLERANCE), c_double(TOLERANCE), whole_body, start, start, gap
        )
    )

    counts = (c_int * 4)()  # parts, thicknesses, rings, points
    core.on_plates_counts(plates, counts)
    assert counts[0] == len(solids), "Two plates are equal: write their number into the samples."
    ring_counts, sizes = (c_int * counts[0])(), (c_int * counts[2])()
    xy, moves, part_of = (
        (c_double * (2 * counts[3]))(),
        (c_double * (16 * len(solids)))(),
        (c_int * len(solids))(),
    )
    core.on_plates_parts(plates, None, None, ring_counts, sizes, None, None, xy, None)
    core.on_plates_solids(plates, None, part_of, None, moves)
    core.on_plates_destroy(plates)
    core.on_bodies_destroy(bodies)

    points, ring_sizes = iter(zip(xy[::2], xy[1::2])), iter(sizes)
    parts = [
        [[next(points) for _ in range(next(ring_sizes))] for _ in range(count)]
        for count in ring_counts
    ]

    return [parts[part_of[i]] for i in range(len(solids))], [
        moves[16 * i : 16 * i + 16] for i in range(len(solids))
    ]


def sheets():
    """Rectangles side by side above the plates, which the core lays from 0 downwards."""

    for i in range(SHEET_COUNT):
        x, y = i * (SHEET_WIDTH + 200), 200
        yield [
            (x, y),
            (x + SHEET_WIDTH, y),
            (x + SHEET_WIDTH, y + SHEET_HEIGHT),
            (x, y + SHEET_HEIGHT),
        ]


def write(name, lines):
    (FOLDER / name).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def write_svg(plates):
    def path(rings):  # SVG counts y downwards
        return "".join("M" + " ".join(f"{x:.2f},{-y:.2f}" for x, y in ring) + "Z" for ring in rings)

    points = [point for rings in [*plates, list(sheets())] for ring in rings for point in ring]
    left, top = min(x for x, _ in points), -max(y for _, y in points)
    width, height = max(x for x, _ in points) - left, -min(y for _, y in points) - top
    write(
        "annen_plates.svg",
        [
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{width:.0f}mm" viewBox="{left:.0f} {top:.0f} {width:.0f} {height:.0f}">',
            f"<!-- {CREDIT} -->",
            '<g id="sheet" fill="none" stroke="gray">',
            *(f'<path d="{path([ring])}"/>' for ring in sheets()),
            "</g>",
            '<g id="plates" fill-rule="evenodd">',
            *(f'<path d="{path(rings)}"/>' for rings in plates),
            "</g>",
            "</svg>",
        ],
    )


def write_dxf(plates):
    def polyline(ring, layer):
        pairs = [(0, "LWPOLYLINE"), (8, layer), (90, len(ring)), (70, 1)]

        for x, y in ring:
            pairs += [(10, f"{x:.2f}"), (20, f"{y:.2f}")]

        return pairs

    millimetres = [(0, "SECTION"), (2, "HEADER"), (9, "$INSUNITS"), (70, 4), (0, "ENDSEC")]
    pairs = [(999, CREDIT), *millimetres, (0, "SECTION"), (2, "ENTITIES")]

    for ring in sheets():
        pairs += polyline(ring, "sheet")

    for rings in plates:
        for ring in rings:
            pairs += polyline(ring, "plates")

    pairs += [(0, "ENDSEC"), (0, "EOF")]
    write("annen_plates.dxf", [f"{code}\n{value}" for code, value in pairs])


def write_json(plates):
    def rounded(ring):
        return [[round(x, 2), round(y, 2)] for x, y in ring]

    parts = [
        {
            "name": f"plate {i}",
            "outer": rounded(rings[0]),
            "holes": [rounded(ring) for ring in rings[1:]],
        }
        for i, rings in enumerate(plates, 1)
    ]
    sheet = {
        "count": SHEET_COUNT,
        "outer": [[0, 0], [SHEET_WIDTH, 0], [SHEET_WIDTH, SHEET_HEIGHT], [0, SHEET_HEIGHT]],
    }
    write(
        "annen_plates.json",
        [
            '{ "schema": "opennest.job/1", "units": "mm", "name": ' + json.dumps(CREDIT) + ",",
            f'  "spacing": {SPACING}, "margin": {SPACING}, "sheets": [{json.dumps(sheet)}],',
            '  "parts": [',
            ",\n".join("    " + json.dumps(part) for part in parts),
            "  ]",
            "}",
        ],
    )


def write_obj(plates, moves):
    """Every plate as a flat face in its place in the arch. In the texture the plates lie in a square of 4 x 4 cells."""
    boxes = [shapely.Polygon(rings[0]).bounds for rings in plates]
    cell = 1.02 * max(max(box[2] - box[0], box[3] - box[1]) for box in boxes)
    lines = [
        f"# {CREDIT}",
        "# One flat face per plate: the union of its two sides. Made by make_annen_plates.py",
    ]
    count = 0

    for i, (rings, move, box) in enumerate(zip(plates, moves, boxes)):
        lines.append(f"o plate_{i + 1:02d}")
        numbers = {}

        for x, y in (point for ring in rings for point in ring):
            # back into the model: the move turns and shifts, so its turn is undone by the
            # transposed matrix
            shifted = [x - move[3], y - move[7], -move[11]]
            position = [
                sum(move[4 * row + axis] * shifted[row] for row in range(3)) for axis in range(3)
            ]
            u, v = (i % 4 + (x - box[0]) / cell) / 4, (i // 4 + (y - box[1]) / cell) / 4
            lines += ["v " + " ".join(f"{value:.3f}" for value in position), f"vt {u:.7f} {v:.7f}"]
            count += 1
            numbers[x, y] = count

        for triangle in shapely.constrained_delaunay_triangles(
            shapely.Polygon(rings[0], rings[1:])
        ).geoms:
            corners = [
                numbers[point]
                for point in shapely.geometry.polygon.orient(triangle).exterior.coords[:3]
            ]
            lines.append("f " + " ".join(f"{corner}/{corner}" for corner in corners))

    write("annen_plates.obj", lines)


def main():
    plates, moves = lay_flat(
        str(Path(sys.argv[1]).resolve()), *read_solids(FOLDER / "annen_solids.obj")
    )
    write_svg(plates)
    write_dxf(plates)
    write_json(plates)
    write_obj(plates, moves)


main()
