"""Seeded synthetic jobs whose large parts must be grouped and turned right to fit.

    python puzzle_jobs.py OUT_DIR

Writes puzzle_1.json to puzzle_6.json (schema opennest.job/1, sheet 3000 x 1500, spacing 8, margin 12).
Every sheet of a job is designed: a rectangle that covers 92 % by 94 % of the usable sheet is cut by slanted
chords into a few large convex pieces, one of them is cut further into small ones, every piece is shrunk by
half the spacing and then drawn in its own rotation (a quarter turn for half of the pieces, any angle for
the others). The pieces of one design therefore fit on one sheet, in one known way among others, and the
parts of a job fill about 82.5 % of its sheets. Each large piece covers at least a tenth of a sheet.

Used to judge "large parts first" of OpenNestConstructive (value 65536 of NcParams.flags) through
constructive_suite.py. Everything here is generated.
"""

import json
import math
import random
import sys
from pathlib import Path

W, H, MARGIN, SPACING = 3000.0, 1500.0, 12.0, 8.0
# (seed, sheets, numbers of large pieces a sheet may have)
PLAN = [
    (1, 3, (3, 4)),
    (2, 3, (3, 4)),
    (3, 4, (3,)),
    (4, 4, (2, 3)),
    (5, 5, (2, 3)),
    (6, 5, (2, 3)),
]


def area(p):
    return 0.5 * sum(
        p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1] for i in range(len(p))
    )


def cut(poly, rng, lo=0.25, hi=0.75):
    """Split a convex polygon by a chord between points on its two longest edges."""
    n = len(poly)
    order = sorted(range(n), key=lambda i: -math.dist(poly[i], poly[(i + 1) % n]))
    i, j = sorted(order[:2])

    def point(k):
        t = rng.uniform(lo, hi)
        a, b = poly[k], poly[(k + 1) % n]

        return (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]))

    p, q = point(i), point(j)

    return [p] + poly[i + 1 : j + 1] + [q], [q] + poly[j + 1 :] + poly[: i + 1] + [p]


def shrink(poly, d):
    """Inward offset of a convex counter-clockwise polygon; None when an edge vanishes."""
    n = len(poly)
    lines = []

    for i in range(n):
        a, b = poly[i], poly[(i + 1) % n]
        ex, ey = b[0] - a[0], b[1] - a[1]
        length = math.hypot(ex, ey)
        lines.append((a[0] - ey / length * d, a[1] + ex / length * d, ex, ey))

    out = []

    for i in range(n):
        x1, y1, dx1, dy1 = lines[i - 1]
        x2, y2, dx2, dy2 = lines[i]
        den = dx1 * dy2 - dy1 * dx2

        if abs(den) < 1e-9:
            return None

        t = ((x2 - x1) * dy2 - (y2 - y1) * dx2) / den
        out.append((x1 + t * dx1, y1 + t * dy1))

    for i in range(n):
        a, b = poly[i], poly[(i + 1) % n]
        c, e = out[i], out[(i + 1) % n]

        if (b[0] - a[0]) * (e[0] - c[0]) + (b[1] - a[1]) * (e[1] - c[1]) <= 0:
            return None

    return out if area(out) > 0 else None


def drawn(poly, angle):
    c, s = math.cos(angle), math.sin(angle)
    r = [(x * c - y * s, x * s + y * c) for x, y in poly]
    mx, my = min(x for x, _ in r), min(y for _, y in r)

    return [[round(x - mx, 6), round(y - my, 6)] for x, y in r]


def job(name, seed, sheets, large_per_sheet, cover=(0.92, 0.94)):
    rng = random.Random(seed)
    parts = []
    large = 0
    uw, uh = W - 2 * MARGIN, H - 2 * MARGIN

    for _ in range(sheets):
        while True:
            w, h = uw * cover[0], uh * cover[1]
            pieces = [[(0.0, 0.0), (w, 0.0), (w, h), (0.0, h)]]
            k = rng.choice(large_per_sheet) + 1  # one of them becomes the small pieces

            while len(pieces) < k:
                pieces.sort(key=area)
                a, b = cut(pieces.pop(), rng)
                pieces += [a, b]

            pieces.sort(key=area)
            small = [pieces.pop(0)]

            while max(area(p) for p in small) > 0.035 * W * H:
                small.sort(key=area)
                a, b = cut(small.pop(), rng, 0.3, 0.7)
                small += [a, b]

            done = [shrink(p, SPACING / 2 + 0.5) for p in pieces + small]

            if (
                all(done)
                and all(area(p) >= 0.1 * W * H for p in done[: len(pieces)])
                and all(area(p) > 0.004 * W * H for p in done)
            ):
                break

        large += len(pieces)

        for p in done:
            angle = (
                rng.choice([0, 1, 2, 3]) * math.pi / 2
                if rng.random() < 0.5
                else rng.uniform(0, 2 * math.pi)
            )
            parts.append(drawn(p, angle))

    rng.shuffle(parts)

    return {
        "schema": "opennest.job/1",
        "name": name,
        "units": "mm",
        "spacing": SPACING,
        "margin": MARGIN,
        "parts": [
            {"id": f"{name}-{i}", "qty": 1, "rotations": 0, "outer": p, "holes": []}
            for i, p in enumerate(parts)
        ],
        "sheets": [
            {
                "id": "S0",
                "count": sheets,
                "outer": [[0.0, 0.0], [W, 0.0], [W, H], [0.0, H]],
                "holes": [],
            }
        ],
    }, large


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)

    for seed, sheets, per in PLAN:
        made, large = job(f"puzzle_{seed}", 7000 + seed, sheets, per)
        total = sum(area([tuple(q) for q in p["outer"]]) for p in made["parts"]) / (W * H)
        (out / f"puzzle_{seed}.json").write_text(json.dumps(made))
        print(
            f"puzzle_{seed}: {sheets} sheets, {len(made['parts'])} parts, {large} large, area {total:.3f} sheets ({total / sheets:.3f} of the sheets)"
        )


if __name__ == "__main__":
    main()
