"""Data of the page "Nest in a given order": the job of order_job.py, nested in several orders and without an order, all by the real solver."""

import hashlib
import json
import math
import os

import core
import geo
import ghx
import order_job as job

from examples import grid
from examples import moved
from examples import nfp

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
Q = 10  # units per mm in the data


def by_sheet(places):
    out = {}

    for p in places:
        out.setdefault(p[4], []).append(p[0])

    return out


def check_rule(parts, sheets, places, order, name, gap):
    """Input order: every part lies on the first sheet on which it still found room beside the parts before it.
    For each part on a later sheet, the solver is asked to put it alone into every earlier sheet with only the parts before it as keep-outs."""
    at = {p[0]: p for p in places}
    gap += 0.02  # mm: an exact fit is a matter of rounding
    tried, top, fills, late = 0, 0, [], []

    for k, i in enumerate(order):
        s = at[i][4]
        assert s >= 0, f"{name}: part {i + 1} left out"
        assert s <= top + 1, f"{name}: part {i + 1} skips a sheet"

        if s < top:
            fills.append(i + 1)

        top = max(top, s)

        for e in range(s):
            taken = [
                geo.rings(geo.placed(geo.shape(parts[j]), at[j]))[0]
                for j in order[:k]
                if at[j][4] == e
            ]
            tried += 1

            if (
                geo.solve(
                    nfp(1, job.ROTATIONS, 1, job.SEED, 0),
                    [grown(parts[i], gap / 2)],
                    [[shrunk(sheets[e][0], gap / 2)] + [grown([t], gap / 2)[0] for t in taken]],
                    rotations=job.ROTATIONS,
                )[0][4]
                >= 0
            ):
                late.append((i + 1, e + 1))

    return tried, fills, late


def widest(rings):
    """Middle and radius of the largest circle in a part, on a grid that gets finer: the place for its number."""

    def inside(x, y):
        hit, near = False, 1e9

        for r in rings:
            for (x1, y1), (x2, y2) in zip(r, r[1:] + r[:1]):
                if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
                    hit = not hit

                t = max(
                    0,
                    min(
                        1,
                        ((x - x1) * (x2 - x1) + (y - y1) * (y2 - y1))
                        / ((x2 - x1) ** 2 + (y2 - y1) ** 2),
                    ),
                )
                near = min(near, math.hypot(x1 + t * (x2 - x1) - x, y1 + t * (y2 - y1) - y))

        return near if hit else -near

    xs, ys = [p[0] for p in rings[0]], [p[1] for p in rings[0]]
    cx, cy, w, h, best = (
        (min(xs) + max(xs)) / 2,
        (min(ys) + max(ys)) / 2,
        max(xs) - min(xs),
        max(ys) - min(ys),
        None,
    )

    for _ in range(5):
        best = max(
            (
                round(inside(cx + w * i / 24, cy + h * j / 24), 6),
                -abs(i) - abs(j),
                cx + w * i / 24,
                cy + h * j / 24,
            )
            for i in range(-12, 13)
            for j in range(-12, 13)
        )
        cx, cy, w, h = best[2], best[3], w / 8, h / 8

    return round(cx, 1), round(cy, 1), round(best[0], 1)


def grown(rings, d):
    return geo.rings(geo.shape(rings).buffer(d, quad_segs=8, join_style="round").simplify(1e-3))


def shrunk(ring, d):
    return geo.rings(geo.shape([ring]).buffer(-d, join_style="mitre"))[0]


def make(out, fig, libs):
    # The parts and settings come out of the example file, so that the page shows what the file
    # gives.
    nodes, _ = ghx.read(
        os.path.join(ROOT, "docs", "components", "files", "fixed_order", "fixed_order.ghx")
    )
    tree = {}

    for path, g in next(x for x in nodes if x.nick.startswith("Parts")).data():
        tree.setdefault(path, []).append(geo.ring(g))

    parts, sheet = list(tree.values()), [job.box(*job.SHEET)]
    assert len(parts) == len(job.PARTS) and all(
        len(a) == len(b) and abs(geo.shape(a).area - geo.shape(b).area) < 1e-3
        for a, b in zip(parts, job.PARTS)
    )
    on = next(
        x.options for x in nodes if x.name == "OpenNest2"
    )  # the page also shows the same nest with the option off
    assert int(on["input_order"]) == 1 and (
        int(on["num_of_rotations"]),
        int(on["seed"]),
        int(on["placement_type"]),
    ) == (job.ROTATIONS, job.SEED, 1)
    sheets, gap = [moved(sheet, *m) for m in grid(sheet, job.SHEETS, job.GAP)], 2 * job.OFFSET
    area = [geo.shape(p).area for p in parts]
    n = list(range(len(parts)))
    centre = [
        (
            (min(x for x, _ in p[0]) + max(x for x, _ in p[0])) / 2,
            (min(y for _, y in p[0]) + max(y for _, y in p[0])) / 2,
        )
        for p in parts
    ]

    def run(order, keep):
        # the core library, called like the Grasshopper component calls it
        places = core.nest(
            libs,
            [parts[i] for i in order],
            sheets,
            job.ROTATIONS,
            job.SEED,
            job.ITERATIONS,
            keep,
            job.OFFSET,
            job.OFFSET,
            limit=job.ROTATIONS,
        )
        places = [(order[p[0]], *p[1:]) for p in places]
        geo.check(parts, sheets, places, gap, gap, f"fixed_order {order[:3]}")

        return places

    def pack(places):
        rows = [None] * len(parts)

        for i, x, y, a, s in places:
            cx, cy = centre[i]
            rows[i] = [
                s,
                round(Q * (cx * math.cos(a) - cy * math.sin(a) + x - sheets[s][0][0][0])),
                round(Q * (cx * math.sin(a) + cy * math.cos(a) + y)),
                round(math.remainder(a, 2 * math.pi) * 1e5),
            ]

        return rows

    orders = [
        ("1, 2, 3 …", n),
        ("Largest first", sorted(n, key=lambda i: -area[i])),
        ("Smallest first", sorted(n, key=lambda i: area[i])),
        ("Backwards", n[::-1]),
    ]
    data = {
        "sheet": [v * Q for v in job.SHEET],
        "scale": Q,
        "copies": job.SHEETS,
        "options": {
            "spacing": gap,
            "edge": gap,
            "rotations": job.ROTATIONS,
            "seed": job.SEED,
            "generations": job.ITERATIONS,
        },
        "foot": f"Results of the real solver. Parts of the example file, here {gap} mm apart.",
        "parts": [],
        "orders": [],
    }

    for p, (cx, cy) in zip(parts, centre):
        x, y, r = widest(p)
        flat = [[(round(Q * (a - cx)), round(Q * (b - cy))) for a, b in ring] for ring in p]
        xs, ys = [a for a, _ in flat[0]], [b for _, b in flat[0]]
        data["parts"].append(
            {
                "r": [
                    [
                        *f[0],
                        *(
                            v
                            for i in range(1, len(f))
                            for v in (f[i][0] - f[i - 1][0], f[i][1] - f[i - 1][1])
                        ),
                    ]
                    for f in flat
                ],
                "w": max(xs) - min(xs),
                "h": max(ys) - min(ys),
                "t": [round(Q * (x - cx)), round(Q * (y - cy)), round(Q * min(100, 1.25 * r))],
            }
        )

    for name, order in orders:
        places = run(order, True)
        tried, fills, late = check_rule(parts, sheets, places, order, name, gap)
        print(
            f"  {name}: {len(by_sheet(places))} sheets, gaps filled by {fills}, {tried} earlier sheets tried again"
            + (f", ROOM FOUND {late}" if late else ", none had room"),
            flush=True,
        )
        assert not late
        data["orders"].append({"name": name, "order": order, "on": pack(places)})

    free = run(n, False)
    print("  free:", {s + 1: [i + 1 for i in v] for s, v in sorted(by_sheet(free).items())})
    data["off"] = pack(free)
    text = json.dumps(data, separators=(",", ":"), ensure_ascii=False)
    open(os.path.join(out, "fixed_order_page.json"), "w", encoding="utf-8").write(text)
    mark = hashlib.sha1(text.encode()).hexdigest()[:8]
    open(os.path.join(fig, "order_page.html"), "w", encoding="utf-8").write(
        f'<div class="gh-player gh-order" data-order="fixed_order_page.json?{mark}" style="min-height:62rem">\n<noscript><img src="../../assets/players/fixed_order_page.webp" alt="26 numbered parts placed on sheets in the order 1, 2, 3" loading="lazy"></noscript>\n</div>\n'
    )
    print(f"fixed_order_page: {len(text) / 1024:.0f} KB")
