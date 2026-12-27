"""Seeded synthetic jobs (opennest.job/1) for the regression suite. Nothing here comes from customer data.

    python tools/validation/instances.py --list
    python tools/validation/instances.py CASE [CASE ...] --out DIR        # write the jobs as JSON

CASES maps a name to (builder, all_must_fit). all_must_fit: the sheets hold all parts with room to spare,
so an unplaced part is a failure. Coordinates are rounded to 1e-6, so a job is the same on every platform.
"""

import argparse
import json
import math
import random
from pathlib import Path


def ring(points, dx=0.0, dy=0.0):
    return [[round(x + dx, 6), round(y + dy, 6)] for x, y in points]


def rect(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def disc(r, n=32, x=0.0, y=0.0):
    return [
        (x + r * math.cos(2 * math.pi * k / n), y + r * math.sin(2 * math.pi * k / n))
        for k in range(n)
    ]


def star(rng, n, r0, r1):
    return [
        (r * math.cos(a), r * math.sin(a))
        for a, r in (
            (2 * math.pi * (k + 0.6 * rng.random()) / n, rng.uniform(r0, r1)) for k in range(n)
        )
    ]


def comb(teeth, pitch, slot, height, back):
    """A back plate with teeth; the slots between them are `slot` wide."""
    p = [(0, 0), (teeth * pitch - slot, 0)]

    for k in reversed(range(teeth)):
        x = k * pitch
        p += [(x + pitch - slot, height), (x, height)] + (
            [(x, back), (x - slot, back)] if k else []
        )

    return p


def channel(w, h, t):
    return [(0, 0), (w, 0), (w, h), (w - t, h), (w - t, t), (t, t), (t, h), (0, h)]


def ell(w, h, t):
    return [(0, 0), (w, 0), (w, t), (t, t), (t, h), (0, h)]


def job(name, parts, sheets, spacing, margin, units="mm"):
    return {
        "schema": "opennest.job/1",
        "name": name,
        "units": units,
        "spacing": spacing,
        "margin": margin,
        "parts": [
            {
                "id": f"{name}-{i}",
                "qty": p.get("qty", 1),
                "rotations": p.get("rotations", 0),
                "outer": ring(p["outer"], *p.get("at", (0, 0))),
                "holes": [ring(h, *p.get("at", (0, 0))) for h in p.get("holes", [])],
            }
            for i, p in enumerate(parts)
        ],
        "sheets": [
            {
                "id": f"S{i}",
                "count": s.get("count", 1),
                "outer": ring(s["outer"]),
                "holes": [ring(h) for h in s.get("holes", [])],
            }
            for i, s in enumerate(sheets)
        ],
    }


def concave(rng):
    parts = [{"outer": star(rng, 14, 30, 130)} for _ in range(14)]
    parts += [
        {"outer": comb(5, 40, 22, 160, 25), "qty": 6},
        {"outer": channel(200, 180, 25), "qty": 8},
        {"outer": ell(220, 160, 30), "qty": 6},
    ]

    return job("concave", parts, [{"outer": rect(1200, 800), "count": 3}], 4, 6)


def near_touching(rng):
    """Rectangles from a guillotine cut of one 800 x 500 sheet: with the spacing they fill it exactly, less
    0.05 per part. Two spare sheets; the shapes and gaps are what matters, not finding the cut."""
    gap, cells = 2.0, [(0.0, 0.0, 800 + 2.0, 500 + 2.0)]

    while len(cells) < 14:
        cells.sort(key=lambda c: c[2] * c[3])
        x, y, w, h = cells.pop()
        f = rng.uniform(0.35, 0.65)
        cells += (
            [(x, y, w * f, h), (x + w * f, y, w * (1 - f), h)]
            if w > h
            else [(x, y, w, h * f), (x, y + h * f, w, h * (1 - f))]
        )

    parts = [
        {"outer": rect(w - gap - 0.05, h - gap - 0.05), "rotations": 4} for _, _, w, h in cells
    ]

    return job("near_touching", parts, [{"outer": rect(800, 500), "count": 3}], gap, 0)


def thin(rng):
    parts = [{"outer": rect(rng.uniform(500, 1150), rng.uniform(2, 12))} for _ in range(16)]
    parts += [
        {"outer": [(0, 0), (900, 40), (900, 43), (0, 3)], "qty": 4},
        {"outer": [(0, 0), (700, 0), (350, 6)], "qty": 4},
        {"outer": ell(600, 500, 5), "qty": 2},
    ]

    return job("thin", parts, [{"outer": rect(1200, 600), "count": 2}], 3, 5)


def identical(rng):
    return job(
        "identical",
        [{"outer": ell(180, 140, 55), "qty": 36}],
        [{"outer": rect(1200, 800), "count": 3}],
        5,
        10,
    )


def holes(rng):
    frame = {
        "outer": rect(300, 260),
        "holes": [rect(110, 180, 40, 40), disc(45, 40, 215, 130)],
        "qty": 4,
    }
    ringp = {"outer": disc(140, 64), "holes": [disc(105, 64)[::-1]], "qty": 3}
    parts = [
        frame,
        ringp,
        {"outer": disc(38, 32), "qty": 6},
        {"outer": rect(90, 60), "qty": 8},
        {"outer": star(rng, 9, 25, 45), "qty": 4},
    ]

    return job("holes", parts, [{"outer": rect(1000, 700), "count": 3}], 4, 8)


def large_coordinates(rng):
    """Each part and each sheet is drawn far from the origin, as in a site model in millimetres."""

    def far():
        return round(rng.uniform(-9e6, 9e6), 3), round(rng.uniform(-9e6, 9e6), 3)

    parts = [{"outer": star(rng, 11, 40, 140), "at": far()} for _ in range(20)]
    parts += [
        {"outer": rect(150, 90), "qty": 8, "at": far()},
        {"outer": channel(180, 150, 30), "qty": 2, "at": far()},
    ]
    x, y = far()

    return job("large_coordinates", parts, [{"outer": rect(1000, 800, x, y), "count": 3}], 5, 10)


def long_sheet(rng):
    """A 30 m coil: far from sheet origin, single precision only resolves about 0.002 mm."""
    parts = [{"outer": star(rng, 12, 250, 700)} for _ in range(18)] + [
        {"outer": rect(2400, 500), "qty": 6}
    ]

    return job("long_sheet", parts, [{"outer": rect(30000, 1500), "count": 2}], 1, 1)


def tiny_tolerance(rng):
    """Metres: parts of 5 to 40 cm, 0.1 mm spacing, 0.2 mm margin."""
    parts = [{"outer": star(rng, 12, 0.05, 0.2)} for _ in range(12)] + [
        {"outer": rect(0.3, 0.12), "qty": 6}
    ]

    return job(
        "tiny_tolerance", parts, [{"outer": rect(1.5, 1.0), "count": 3}], 0.0001, 0.0002, "m"
    )


def rotations(rng):
    parts = [
        {"outer": star(rng, 10, 40, 120), "rotations": n}
        for n in 2 * (1, 1, 2, 2, 3, 4, 4, 8, 0, 0)
    ]
    parts += [{"outer": ell(200, 120, 40), "rotations": n, "qty": 4} for n in (1, 2, 4, 6)]

    return job("rotations", parts, [{"outer": rect(1000, 700), "count": 3}], 4, 5)


def mixed_sheets(rng):
    """Offcuts: a rectangle with keep-outs, an L-shaped sheet and a trapezoid."""
    parts = [{"outer": star(rng, 10, 40, 110)} for _ in range(24)]
    parts += [{"outer": rect(220, 90), "qty": 10}, {"outer": channel(170, 140, 30), "qty": 8}]
    sheets = [
        {
            "outer": rect(1000, 700),
            "holes": [disc(70, 32, 500, 350), rect(120, 80, 100, 500)],
            "count": 2,
        },
        {"outer": [(0, 0), (900, 0), (900, 350), (400, 350), (400, 800), (0, 800)]},
        {"outer": [(2000, 0), (3000, 0), (2800, 600), (2150, 600)], "count": 2},
    ]

    return job("mixed_sheets", parts, sheets, 5, 10)


def multi_sheet(rng, groups=5, name="multi_sheet"):
    """Big plates with fillers, about 0.45 sheet of material per group: the sheet count is not trivial."""
    parts = []

    for _ in range(groups):
        parts += [{"outer": star(rng, 12, 260, 330)}, {"outer": ell(620, 480, 190)}]
        parts += [{"outer": rect(rng.uniform(150, 420), rng.uniform(90, 200))} for _ in range(5)]
        parts += [{"outer": star(rng, 8, 40, 90)} for _ in range(4)]

    return job(name, parts, [{"outer": rect(1500, 1000), "count": groups + 4}], 8, 12)


def multi_sheet_large(rng):
    return multi_sheet(rng, 10, "multi_sheet_large")


def over_capacity(rng):
    """More material than sheet: unplaced parts are expected and must be reported as such."""
    parts = [{"outer": rect(rng.uniform(200, 380), rng.uniform(150, 300))} for _ in range(18)]

    return job("over_capacity", parts, [{"outer": rect(800, 600), "count": 2}], 5, 5)


CASES = {
    "concave": (concave, True),
    "near_touching": (near_touching, True),
    "thin": (thin, True),
    "identical": (identical, True),
    "holes": (holes, True),
    "large_coordinates": (large_coordinates, True),
    "long_sheet": (long_sheet, True),
    "tiny_tolerance": (tiny_tolerance, True),
    "rotations": (rotations, True),
    "mixed_sheets": (mixed_sheets, True),
    "multi_sheet": (multi_sheet, True),
    "multi_sheet_large": (multi_sheet_large, True),
    "over_capacity": (over_capacity, False),
}


MM = {"mm": 1.0, "m": 1000.0}  # length of one unit


def build(name):
    return CASES[name][0](random.Random(f"opennest-{name}-1"))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("cases", nargs="*", choices=[[], *CASES])
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--out", type=Path)
    a = ap.parse_args()

    for name in a.cases or CASES:
        j = build(name)
        print(
            f"{name:18s} {sum(p['qty'] for p in j['parts']):3d} parts, {sum(s['count'] for s in j['sheets'])} sheets"
        )

        if a.out and not a.list:
            a.out.mkdir(parents=True, exist_ok=True)
            (a.out / f"{name}.json").write_text(json.dumps(j))


if __name__ == "__main__":
    main()
