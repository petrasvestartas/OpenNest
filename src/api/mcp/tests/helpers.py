"""Shapes and an own check for the tests. Uses Shapely only, nothing from opennest_mcp."""

import math

from shapely import affinity
from shapely.geometry import Polygon

L_SHAPE = [[0, 0], [300, 0], [300, 80], [80, 80], [80, 220], [0, 220]]
SQUARE_HOLE = [[30, 30], [120, 30], [120, 120], [30, 120]]
PARTS = [
    {"name": "plate", "width": 200, "height": 100, "copies": 6},
    {"name": "disc", "diameter": 60, "copies": 5},
    {"name": "angle", "outline": L_SHAPE, "copies": 4, "rotations": 2},
    {
        "name": "frame",
        "width": 150,
        "height": 150,
        "holes": [SQUARE_HOLE],
        "copies": 3,
        "rotations": 1,
    },
]
SHEETS = [{"width": 1000, "height": 500, "count": 3}]


def polygon(part: dict) -> Polygon:
    if "outline" in part:
        ring = part["outline"]
    elif "diameter" in part:
        return Polygon(
            [
                (
                    part["diameter"] / 2 * math.cos(a / 100 * math.tau),
                    part["diameter"] / 2 * math.sin(a / 100 * math.tau),
                )
                for a in range(100)
            ]
        )
    else:
        ring = [(0, 0), (part["width"], 0), (part["width"], part["height"]), (0, part["height"])]

    return Polygon(ring, part.get("holes", []))


def placed_polygons(parts: list[dict], result: dict) -> dict[int, list[Polygon]]:
    sheets: dict[int, list[Polygon]] = {}

    for p in result["placements"]:
        shape = affinity.translate(
            affinity.rotate(polygon(parts[p["part"] - 1]), p["angle"], origin=(0, 0)),
            p["x"],
            p["y"],
        )
        sheets.setdefault(p["sheet"], []).append(shape)

    return sheets


def assert_good(
    parts: list[dict],
    result: dict,
    width: float,
    height: float,
    spacing: float,
    margin: float,
    tol: float = 2e-3,
) -> None:
    """Every copy at most once, inside the sheet with its margin, and all parts far enough apart."""
    keys = [(p["part"], p["copy_number"]) for p in result["placements"]]
    assert len(set(keys)) == len(keys) == result["placed"]
    assert result["placed"] + sum(n["copies"] for n in result["not_placed"]) == result["total"]

    for p in result["placements"]:
        limit = parts[p["part"] - 1].get("rotations")

        if limit:
            step = 360 / limit
            assert abs(p["angle"] / step - round(p["angle"] / step)) < 1e-4

    for shapes in placed_polygons(parts, result).values():
        for i, a in enumerate(shapes):
            x0, y0, x1, y1 = a.bounds
            assert min(x0, y0, width - x1, height - y1) >= margin - tol

            for b in shapes[:i]:
                if spacing:
                    assert a.distance(b) >= spacing - tol

                assert a.intersection(b).area <= tol * a.length
