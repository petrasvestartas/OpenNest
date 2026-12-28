"""Tests of "group & fill" of OpenNestCollision: leftover parts go into holes, spare sheets stay empty.

    python groups_test.py path/to/nest_physics.so
"""

import ctypes as C
import sys

from near_fit_test import Params
from shapely import affinity
from shapely.geometry import Polygon

GROUP_AND_FILL = 3


def rectangle(width, height, margin=0):
    return [
        (margin, margin),
        (width - margin, margin),
        (width - margin, height - margin),
        (margin, height - margin),
    ]


def numbers(kind, values):
    return (kind * len(values))(*values)


def coordinates(rings):
    return numbers(C.c_double, [value for ring in rings for point in ring for value in point])


def nest(lib, parts, holes, sheets, seed):
    """The sheet of every part, and the largest overlap of two parts. One hole or None per part."""
    count = len(parts)
    tx, ty, angle = ((C.c_double * count)() for _ in range(3))
    sheet, used = (C.c_int * count)(), C.c_int()
    rings = [hole for hole in holes if hole]
    params = Params(
        num_rotations=4,
        seed=seed,
        iter_budget=600,
        iter_mode=1,
        max_sheets=len(sheets),
        n_starts=1,
        part_holes_mode=1,
        pole_max=16,
        fit_mode=GROUP_AND_FILL,
        n_threads=2,
    )
    code = lib.np_nest(
        count,
        numbers(C.c_int, [len(part) for part in parts]),
        coordinates(parts),
        None,
        len(sheets),
        numbers(C.c_int, [4] * len(sheets)),
        coordinates([rectangle(*size) for size in sheets]),
        None,
        None,
        None,
        numbers(C.c_int, [int(hole is not None) for hole in holes]),
        numbers(C.c_int, [len(ring) for ring in rings]),
        coordinates(rings or [[(0, 0)]]),
        C.byref(params),
        tx,
        ty,
        angle,
        sheet,
        C.byref(used),
    )

    if code:
        raise RuntimeError(f"code {code}")

    placed = []

    for i, (part, hole) in enumerate(zip(parts, holes)):
        shape = Polygon(part, [hole] if hole else [])
        turned = affinity.rotate(shape, angle[i], origin=(0, 0), use_radians=True)
        placed.append(affinity.translate(turned, tx[i], ty[i]))

    overlap = max(
        (
            placed[i].intersection(placed[k]).area
            for i in range(count)
            for k in range(i)
            if sheet[i] == sheet[k] >= 0
        ),
        default=0.0,
    )

    return list(sheet), overlap


def main():
    lib = C.CDLL(sys.argv[1])
    results = []

    # Beside the frame there is no room for a square, only in its hole.
    frame, squares = rectangle(900, 600), [rectangle(100, 100)] * 6
    hole = rectangle(900, 600, margin=120)

    for seed in (1, 2, 3):
        sheet, overlap = nest(lib, [frame, *squares], [hole] + [None] * 6, [(1000, 700)], seed)
        on_sheet = sum(s == 0 for s in sheet)
        results.append((f"{on_sheet} of 7 parts on the sheet", on_sheet == 7 and overlap < 0.5))

    # The large plates need the large sheets, which have room for the squares too.
    plates, sizes = [rectangle(700, 650)] * 2, [(800, 600), (1000, 700)] * 2

    for seed in (1, 2, 3):
        sheet, overlap = nest(lib, plates + squares, [None] * 8, sizes, seed)
        results.append((f"sheets in use: {sorted(set(sheet))}", set(sheet) == {1, 3}))
        results.append(("no part overlaps another", overlap < 0.5))

    for name, ok in results:
        print("ok  " if ok else "FAIL", name)

    return 0 if all(ok for _, ok in results) else 1


if __name__ == "__main__":
    sys.exit(main())
