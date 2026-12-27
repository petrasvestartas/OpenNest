"""Sheets that are not rectangles and are filled without waste by their parts, with all three solvers.

    python cut_sheets_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE [--quick]

The layouts are checked by tools/validation/layout_validator.py: overlaps, spacing, margin, angles.
"""

import os
import sys
from pathlib import Path

os.environ.update(NFP_THREADS="1", NP_THREADS="1", NP_WORKERS="1")
sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools" / "bench3dm"))
import cut_sheets  # noqa: E402
from shapely import affinity  # noqa: E402
from shapely.geometry import box  # noqa: E402

LIBRARIES = [a for a in sys.argv[1:] if not a.startswith("--")]
failed = 0

L = box(0, 0, 1000, 300) | box(0, 0, 400, 800)
CASES = {  # sheet, parts
    "a part as wide as the arm of an L": (L, [box(0, 0, 400, 500)]),
    "two bars": (L, [box(0, 0, 1000, 300), box(0, 0, 400, 500)]),
    "an arm of two halves": (L, [box(0, 0, 400, 800), box(0, 0, 600, 150), box(0, 0, 600, 150)]),
    "an L in an L": (L, [L]),
    "a part with an inner corner on the corner of a hole": (
        box(0, 0, 1200, 600) - box(330, 170, 510, 360),
        [box(0, 0, 870, 360) - box(0, 0, 180, 190)],
    ),
    "a frame round a hole": (
        box(0, 0, 1000, 800) - box(300, 200, 700, 500),
        [box(0, 0, 1000, 200), box(0, 0, 300, 300), box(0, 0, 300, 300), box(0, 0, 1000, 300)],
    ),
}
# Many parts on one sheet or a few: found by the search without gaps (full_sheets.h), the first
# three with 26, 18 and 23 parts.
CUT = [
    "L-right-0-0",
    "U-right-free-2",
    "hole-right-90-1",
    "L-right-90-0",
    "U-right-90-0",
    "hole-slanted-90-0",
    "slant-slanted-90-0",
    "L-slanted-90-0",
    "U-slanted-90-1",
    "hole-right-90-0",
    "slant-right-90-0",
]


def job(sheet, parts, spacing=0.0, margin=0.0):
    return {
        "schema": "opennest.job/1",
        "spacing": spacing,
        "margin": margin,
        "turns": 1,
        "known": 1,
        "exact_stock": True,
        "parts": [
            {"id": i, "qty": 1, "rotations": 1, "outer": cut_sheets.points(p.exterior), "holes": []}
            for i, p in enumerate(parts)
        ],
        "sheets": [
            {
                "id": "S",
                "count": 1,
                "outer": cut_sheets.points(sheet.exterior),
                "holes": [cut_sheets.points(r) for r in sheet.interiors],
            }
        ],
    }


def check(name, made, **settings):
    global failed

    for solver in cut_sheets.SOLVERS:
        found = cut_sheets.judge(
            made,
            cut_sheets.solve(
                LIBRARIES,
                made,
                solver,
                rounds=1000,
                restarts=2 if solver == "constructive" else 0,
                **settings,
            ),
        )
        failed += not found["solved"]
        print(
            "ok   " if found["solved"] else "FAIL ",
            f"{name}, {solver}",
            "" if found["solved"] else found,
        )


for name, (sheet, parts) in CASES.items():
    check(name, job(sheet, parts), fewer_sheets=0)
    turned = [affinity.rotate(p, 30, origin=(0, 0)) for p in (sheet, *parts)]
    check(name + ", slanted", job(turned[0], turned[1:]), fewer_sheets=0)

# The margin was computed on a grid of 5e-6, and with these numbers the sheet became smaller than
# the part.
check(
    "a part as large as the sheet inside its margin",
    job(box(0, 0, 1005, 655), [box(0, 0, 995, 645)], spacing=5.0, margin=5.0),
)
# Alone on its sheet it stood out by 0.015 with Collision, which moved only two parts and more to the
# edge at its end.
check(
    "a single bar as long as the sheet",
    job(box(0, 0, 1200, 600), [box(0, 0, 1200, 170)]),
    fewer_sheets=0,
)
# Inches: the margin is half the spacing up to rounding.
check(
    "a margin of half the spacing",
    job(box(0, 0, 96, 48), [box(0, 0, 90, 40)], spacing=0.78740157, margin=0.39370079),
)

for name in CUT[:3] if "--quick" in sys.argv else CUT:
    check(name, cut_sheets.make(name))

sys.exit(failed)
