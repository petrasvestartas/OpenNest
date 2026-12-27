"""Public comparison jobs for the part-by-part solver: generated cases and public strip instances.

    python jobs.py OUT_DIR [--instances-py tools/validation/instances.py] [--strips DIR_WITH_JSON]

Writes one JSON file per job: {name, units, spacing, margin, rotations, mirror, holes, order, sheets, parts}.
sheets: [{outer, holes, count}], parts: [{outer, holes, qty, rotations}] in the order of the input (rank = index).
Everything is seeded; nothing here comes from a customer.
"""

import argparse
import importlib.util
import json
import math
import random
from pathlib import Path


def rect(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def disc(r, n=32, x=0.0, y=0.0):
    return [(x + r * math.cos(2 * math.pi * i / n), y + r * math.sin(2 * math.pi * i / n)) for i in range(n)]


def star(rng, n, r0, r1):
    return [(rng.uniform(r0, r1) * math.cos(2 * math.pi * i / n), rng.uniform(r0, r1) * math.sin(2 * math.pi * i / n)) for i in range(n)]


def ell(w, h, t):
    return [(0, 0), (w, 0), (w, t), (t, t), (t, h), (0, h)]


def slot(length, r, n=12):
    """A rounded slot: two half circles joined by straight lines."""
    right = [(length / 2 + r * math.cos(-math.pi / 2 + math.pi * i / n), r * math.sin(-math.pi / 2 + math.pi * i / n)) for i in range(n + 1)]
    return right + [(-x, -y) for x, y in right]


def gear(r, teeth, depth, n):
    """A wavy disc with n points."""
    return [
        ((r + depth * math.sin(teeth * 2 * math.pi * i / n)) * math.cos(2 * math.pi * i / n), (r + depth * math.sin(teeth * 2 * math.pi * i / n)) * math.sin(2 * math.pi * i / n))
        for i in range(n)
    ]


def guillotine(rng, w, h, count):
    cells = [(0.0, 0.0, float(w), float(h))]
    while len(cells) < count:
        cells.sort(key=lambda c: c[2] * c[3])
        x, y, cw, ch = cells.pop()
        f = round(rng.uniform(0.35, 0.65), 2)
        cells += [(x, y, cw * f, ch), (x + cw * f, y, cw * (1 - f), ch)] if cw > ch else [(x, y, cw, ch * f), (x, y + ch * f, cw, ch * (1 - f))]
    return cells


def job(name, parts, sheets, spacing=0.0, margin=0.0, units="mm", **options):
    out = {"name": name, "units": units, "spacing": spacing, "margin": margin, "rotations": 8, "mirror": 0, "holes": 1, "order": 0}
    out.update(options)
    out["parts"] = [
        {"outer": [list(p) for p in q["outer"]], "holes": [[list(p) for p in h] for h in q.get("holes", [])], "qty": q.get("qty", 1), "rotations": q.get("rotations", 0)}
        for q in parts
    ]
    out["sheets"] = [{"outer": [list(p) for p in s["outer"]], "holes": [[list(p) for p in h] for h in s.get("holes", [])], "count": s.get("count", 1)} for s in sheets]
    return out


def mixed(rng, count, size):
    parts = []
    for _ in range(count):
        w, h, t = rng.uniform(0.4, 1.0) * size, rng.uniform(0.3, 0.9) * size, rng.uniform(0.12, 0.25) * size
        parts.append(
            {
                "outer": rng.choice(
                    (rect(w, h), ell(w, h, t), [(0, 0), (w, 0), (0, h)], star(rng, 9, 0.3 * size, 0.6 * size), disc(0.4 * w, 24), [(0, 0), (w, 0), (w * 0.8, h), (w * 0.2, h)])
                )
            }
        )
    return parts


def generated():
    rng = random.Random("opennest-compare-1")
    cells = guillotine(rng, 600, 400, 12)
    yield job("exact_cut", [{"outer": rect(w, h), "rotations": 4} for _, _, w, h in cells], [{"outer": rect(600, 400), "count": 3}])
    yield job("exact_grid", [{"outer": rect(100, 100), "qty": 24}], [{"outer": rect(600, 400), "count": 3}])
    yield job("exact_two_sheets", [{"outer": rect(200, 100), "qty": 12}, {"outer": rect(100, 100), "qty": 24}], [{"outer": rect(600, 400), "count": 4}])
    yield job("many_sheets", mixed(rng, 60, 300), [{"outer": rect(700, 500), "count": 40}], 4, 5)
    offcuts = [
        {"outer": rect(420, 300)},
        {"outer": rect(500, 260)},
        {"outer": [(0, 0), (600, 0), (600, 250), (300, 250), (300, 500), (0, 500)]},
        {"outer": rect(1000, 700), "count": 3},
    ]
    yield job("offcuts_first", mixed(rng, 36, 150), offcuts, 4, 5)
    yield job(
        "sheet_shapes",
        mixed(rng, 30, 150),
        [
            {"outer": disc(450, 48, 450, 450)},
            {"outer": [(0, 0), (1000, 0), (800, 600), (150, 600)], "count": 2},
            {"outer": rect(1000, 700), "holes": [disc(90, 32, 500, 350)], "count": 2},
        ],
        4,
        5,
    )
    ordered = mixed(rng, 22, 220)
    yield job("order_loose", ordered, [{"outer": rect(900, 600), "count": 12}], 4, 5, order=1)
    yield job("order_strict", ordered, [{"outer": rect(900, 600), "count": 12}], 4, 5, order=2)
    limits = [{"outer": ell(200, 120, 40), "rotations": n, "qty": 3} for n in (1, 2, 4, 6, 36)]
    limits += [{"outer": star(rng, 10, 40, 110), "rotations": n} for n in (1, 1, 2, 3, 4, 8, 0, 0)]
    limits += [{"outer": [(0, 0), (260, 30), (250, 90), (-10, 60)], "rotations": n, "qty": 2} for n in (1, 4, 0)]
    yield job("rotation_limits", limits, [{"outer": rect(900, 600), "count": 4}], 4, 5)
    frame = {"outer": rect(300, 300), "holes": [rect(230, 230, 35, 35)], "qty": 4}
    yield job("frames16", [frame, {"outer": rect(100, 100), "qty": 16}], [{"outer": rect(700, 700), "count": 4}], 4, 5)
    yield job("frames16_holes_off", [frame, {"outer": rect(100, 100), "qty": 16}], [{"outer": rect(700, 700), "count": 6}], 4, 5, holes=0)
    rings = [
        {"outer": disc(150, 64), "holes": [disc(118, 64)], "qty": 4},
        {"outer": disc(52, 32), "qty": 8},
        {"outer": rect(330, 240), "holes": [rect(120, 150, 20, 20), rect(120, 150, 180, 20)], "qty": 3},
        {"outer": rect(100, 60), "qty": 10},
        {"outer": star(rng, 9, 20, 40), "qty": 8},
    ]
    yield job("holes_rich", rings, [{"outer": rect(1000, 700), "count": 4}], 4, 8)
    zero = [
        {"outer": ell(180, 120, 60), "qty": 8},
        {"outer": [(0, 0), (160, 0), (0, 120)], "qty": 10},
        {"outer": rect(120, 80), "qty": 8},
        {"outer": [(0, 0), (200, 0), (160, 80), (40, 80)], "qty": 6},
    ]
    yield job("zero_distance", zero, [{"outer": rect(800, 600), "count": 4}])

    def inch(ring):
        return [(x / 25.4, y / 25.4) for x, y in ring]

    yield job("inches", [{"outer": inch(p["outer"])} for p in mixed(rng, 26, 200)], [{"outer": inch(rect(1219.2, 609.6)), "count": 6}], 0.125, 0.25, "in")

    def metre(ring):
        return [(x / 1000, y / 1000) for x, y in ring]

    yield job("metres", [{"outer": metre(p["outer"])} for p in mixed(rng, 26, 200)], [{"outer": metre(rect(1250, 625)), "count": 6}], 0.004, 0.005, "m")
    yield job("parts_320", [dict(p, qty=4) for p in mixed(rng, 80, 110)], [{"outer": rect(2000, 1000), "count": 6}], 3, 5)
    fine = [{"outer": gear(180, 9, 14, 2000), "qty": 3}, {"outer": gear(110, 7, 9, 2000), "qty": 3}, {"outer": gear(70, 5, 6, 500), "qty": 6}, {"outer": rect(150, 90), "qty": 6}]
    yield job("points_2000", fine, [{"outer": rect(1200, 800), "count": 4}], 4, 5)
    curved = [{"outer": disc(rng.uniform(40, 110), 48)} for _ in range(12)] + [{"outer": slot(rng.uniform(80, 260), rng.uniform(20, 45)), "qty": 2} for _ in range(10)]
    curved += [{"outer": disc(120, 64), "holes": [disc(70, 48)], "qty": 3}, {"outer": gear(90, 6, 10, 96), "qty": 5}]
    yield job("curved", curved, [{"outer": rect(1200, 800), "count": 4}], 4, 5)


def suite(path):
    """The generated jobs of constructive_suite (tools/validation/instances.py)."""
    spec = importlib.util.spec_from_file_location("instances", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    for name in module.CASES:
        j = module.build(name)
        yield job("suite_" + name, j["parts"], j["sheets"], j["spacing"], j["margin"], j["units"])


def strips(folder, names=("swim", "trousers", "shirts", "albano", "jakobs1", "mao")):
    """Public strip instances as parts for sheets of the strip's height; the sheet is as long as half the material."""
    for name in names:
        data = json.loads((Path(folder) / (name + ".json")).read_text())
        parts, material = [], 0.0
        for item in data["items"]:
            ring = item["shape"]["data"]
            if ring[0] == ring[-1]:
                ring = ring[:-1]
            area = abs(0.5 * sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:] + ring[:1])))
            if 0.5 * sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:] + ring[:1])) < 0:
                ring = ring[::-1]
            angles = item.get("orientation", {}).get("rotation", {}).get("angles") or item.get("allowed_orientations") or [0]
            parts.append({"outer": ring, "qty": item["demand"], "rotations": {1: 1, 2: 2, 4: 4}.get(len(angles), 0)})
            material += area * item["demand"]
        height = data["strip_height"]
        length = math.ceil(material / height / 0.75 / 2)
        longest = max(max(max(p[0] for p in q["outer"]) - min(p[0] for p in q["outer"]), max(p[1] for p in q["outer"]) - min(p[1] for p in q["outer"])) for q in parts)
        yield job("strip_" + name, parts, [{"outer": rect(max(length, math.ceil(longest * 1.05)), height), "count": 6}])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--instances-py")
    ap.add_argument("--strips")
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    jobs = list(generated()) + (list(suite(a.instances_py)) if a.instances_py else []) + (list(strips(a.strips)) if a.strips else [])
    for j in jobs:
        (out / (j["name"] + ".json")).write_text(json.dumps(j))
        print(
            f"{j['name']:<28}{sum(p['qty'] for p in j['parts']):>5} parts {len(j['parts']):>4} kinds "
            f"{max(len(p['outer']) for p in j['parts']):>5} points  {sum(s['count'] for s in j['sheets'])} sheets"
        )


if __name__ == "__main__":
    main()
