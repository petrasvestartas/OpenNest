"""Generated jobs for sheets that hold only a few parts. Each one is made from a layout, so a number of sheets that suffices is known.

    cut      every sheet is cut into 4 to 6 irregular parts, most of them concave; `room` = share of the sheet left free
    strips   long thin strips, straight ones along the diagonal or curved ones side by side, 4 to 12 a sheet

Every part is then turned (any angle, or quarter turns with "turns": 4) and the parts are shuffled. `make` gives the job and
the layout it was made from.
"""

import math
import random

from puzzle_jobs import area
from puzzle_jobs import shrink

W, H = 1000.0, 700.0


def crossing(a, b, c, d):
    def side(p, q, r):
        return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])

    return side(a, b, c) * side(a, b, d) < 0 and side(c, d, a) * side(c, d, b) < 0


def inside(p, poly):
    return (
        sum(
            (a[1] > p[1]) != (b[1] > p[1])
            and p[0] < a[0] + (p[1] - a[1]) * (b[0] - a[0]) / (b[1] - a[1])
            for a, b in zip(poly, poly[1:] + poly[:1])
        )
        % 2
        == 1
    )


def off(p, a, b):
    """Distance of a point to a segment."""
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / (dx * dx + dy * dy)))

    return math.dist(p, (a[0] + t * dx, a[1] + t * dy))


def slim(poly, least):
    """Is a corner nearer than `least` to an edge it does not belong to?"""
    n = len(poly)

    return any(
        off(poly[i], poly[j], poly[(j + 1) % n]) < least
        for i in range(n)
        for j in range(n)
        if i not in (j, (j + 1) % n)
    )


def cut(poly, rng):
    """Two pieces of a simple polygon, divided by a line with up to two bends. None when the draw does not fit."""
    n, edges = len(poly), list(zip(poly, poly[1:] + poly[:1]))
    i, j = sorted(rng.choices(range(n), [math.dist(*e) for e in edges], k=2))

    if i == j:
        return None

    ends = [
        tuple(u + t * (v - u) for u, v in zip(*edges[k]))
        for k, t in ((i, rng.uniform(0.2, 0.8)), (j, rng.uniform(0.2, 0.8)))
    ]
    (px, py), (qx, qy) = ends
    bends = [
        (u + rng.uniform(-0.07, 0.07), rng.uniform(-0.28, 0.28))
        for u in rng.choice(([], [0.5], [0.5], [0.33, 0.67], [0.33, 0.67]))
    ]
    path = (
        [ends[0]]
        + [
            (px + u * (qx - px) - v * (qy - py), py + u * (qy - py) + v * (qx - px))
            for u, v in bends
        ]
        + [ends[1]]
    )

    if any(crossing(a, b, *e) for a, b in zip(path, path[1:]) for e in edges):
        return None

    pieces = path + poly[j + 1 :] + poly[: i + 1], path[::-1] + poly[i + 1 : j + 1]

    return None if any(area(p) < 0.25 * area(poly) or slim(p, 45.0) for p in pieces) else pieces


def cut_sheet(rng, spec):
    """[(outline, holes)] of one sheet, in place."""
    gap, k = spec.get("spacing", 0.0) / 2, math.sqrt(1.0 - spec["room"])
    # with a gap the free room counts from the sheet that is larger by half a gap on every side, as
    # the parts are
    w, h = (W + 2 * gap) * k, (H + 2 * gap) * k

    while True:
        pieces, count = (
            [[(-gap, -gap), (w - gap, -gap), (w - gap, h - gap), (-gap, h - gap)]],
            rng.choice((4, 5, 5, 6)) - bool(spec.get("holes")),
        )

        for _ in range(400):
            if len(pieces) == count:
                break

            pieces.sort(key=area)
            two = cut(pieces[-1], rng)
            pieces[-1:] = two or pieces[-1:]

        pieces.sort(key=area)
        big, holes, extra = pieces[-1], [], []

        if spec.get("holes"):  # a part that lies in a hole of the largest one
            x, y = (sum(p[i] for p in big) / len(big) for i in (0, 1))
            a, r = rng.uniform(0, 6.28), rng.uniform(70, 95)
            ring = [
                (x + r * f * math.cos(a + b), y + r * f * math.sin(a + b))
                for f, b in zip((1, 0.75, 1, 0.8, 0.9), (0, 1.3, 2.5, 3.8, 5.0))
            ]

            if (
                not all(inside(p, big) for p in ring)
                or min(off(p, *e) for p in ring for e in zip(big, big[1:] + big[:1])) < 25
            ):
                continue

            holes, extra = [shrink(ring, -gap)[::-1]], [(shrink(ring, gap), [])]

        done = [(shrink(p, gap) if gap else p, holes if p is big else []) for p in pieces]

        if len(pieces) == count and all(p for p, _ in done):
            return done + extra


def straight(rng, gap):
    """Strips along the diagonal, the first one across the middle, up to where a strip gets shorter than 0.7 of the lower side."""
    a, out = math.atan2(H, W), []
    c, s = math.cos(a), math.sin(a)

    def free(t):  # where the line at distance t from the diagonal is on the sheet
        return max(t * s / c, -t * c / s), min((W + t * s) / c, (H - t * c) / s)

    start = rng.uniform(20, 60)

    for way in (1, -1):
        t = -start if way > 0 else -start - gap

        while True:
            w = rng.uniform(45, 95)
            ends = [free(t), free(t + way * w)]
            lo, hi = max(e[0] for e in ends), min(e[1] for e in ends)
            length = (hi - lo) * rng.uniform(0.95, 0.99)

            if length < 0.7 * H:
                break

            t0, t1 = sorted((t, t + way * w))
            out.append(
                (
                    [
                        (u * c - v * s, u * s + v * c)
                        for u, v in ((lo, t0), (lo + length, t0), (lo + length, t1), (lo, t1))
                    ],
                    [],
                )
            )
            t += way * (w + gap)

    return out


def curved(rng, gap):
    """Rings about one centre below the sheet, from the top down, each as long as the sheet allows."""
    below, out = rng.uniform(150, 900), []
    top, gap = below + H, gap + 0.6  # the outlines are polygons: they need 0.6 between two arcs

    while True:
        r1 = top
        r0 = r1 - rng.uniform(45, 95)
        half = min(
            math.asin(min(1.0, W / 2 / r1)), math.acos(min(1.0, below / r0)) if r0 > below else 0.0
        ) * rng.uniform(0.93, 0.99)

        if 2 * half * r0 < 0.7 * H:
            return out

        n = math.ceil(2 * half / math.sqrt(8 * 0.25 / r1))
        arc = [math.pi / 2 - half + 2 * half * k / n for k in range(n + 1)]
        out.append(
            (
                [(W / 2 + r1 * math.cos(a), r1 * math.sin(a) - below) for a in arc]
                + [(W / 2 + r0 * math.cos(a), r0 * math.sin(a) - below) for a in arc[::-1]],
                [],
            )
        )
        top = r0 - gap


def make(spec):
    """(parts, sheet, spacing, the layout)."""
    rng, gap, found = random.Random(spec["seed"]), spec.get("spacing", 0.0), []

    for k in range(spec["sheets"]):
        if spec["kind"] == "cut":
            made = cut_sheet(rng, spec)
        else:
            made = {"straight": straight, "curved": curved}[
                spec["shape"] if spec["shape"] != "both" else ("straight", "curved")[k % 2]
            ](rng, gap)

        found += [(k, *p) for p in made]

    rng.shuffle(found)
    parts, layout = [], []

    for i, (sheet, outer, holes) in enumerate(found):
        a = rng.randrange(4) * math.pi / 2 if spec.get("turns") else rng.uniform(0, 2 * math.pi)
        c, s = math.cos(a), math.sin(a)

        def turn(ring):
            return [(x * c - y * s, x * s + y * c) for x, y in ring]

        mx, my = (min(p[k] for p in turn(outer)) for k in (0, 1))
        rings = [
            [[round(x - mx, 6), round(y - my, 6)] for x, y in turn(r)] for r in [outer] + holes
        ]
        parts.append(
            {
                "id": i,
                "qty": 1,
                "rotations": spec.get("turns", 0),
                "outer": rings[0],
                "holes": rings[1:],
            }
        )
        layout.append(
            {
                "part": i,
                "copy": 0,
                "sheet": sheet,
                "angle": -a,
                "tx": mx * c + my * s,
                "ty": my * c - mx * s,
            }
        )

    return parts, [[0.0, 0.0], [W, 0.0], [W, H], [0.0, H]], gap, layout
