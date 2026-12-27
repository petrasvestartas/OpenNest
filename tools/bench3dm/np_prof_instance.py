"""Write instance files for src/cpp/collision/bench/np_prof.cpp.

    python np_prof_instance.py --sparrow <dir>/swim.json --out swim.txt [--free] [--copies 2]
    python np_prof_instance.py --synthetic rect|ell|gear|mix --n 60 --out job.txt [--sheet 3000x1500]

--sparrow: the sheet is one strip, 3 x the part area long (as tools/bench3dm/bench.py), unless --sheet is given.
--synthetic: seeded shapes in millimetres: rect (rectangles), ell (L shapes), gear (curved outlines, 120 points),
mix (all three). Nothing here reads customer geometry.
"""

import argparse
import json
import math
import random
from pathlib import Path


def area(p):
    return 0.5 * abs(
        sum(
            p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1]
            for i in range(len(p))
        )
    )


def from_sparrow(path, free, copies):
    d = json.loads(Path(path).read_text())
    parts = []

    for it in d["items"]:
        pts = [tuple(q) for q in it["shape"]["data"]]

        if pts[0] == pts[-1]:
            pts = pts[:-1]

        rot = (it.get("orientation") or {}).get("rotation") or {"mode": "continuous"}
        n = {"continuous": 0, "fixed": 1, "none": 1}.get(rot["mode"])

        if n is None:
            n = len(rot["angles"])

        parts += [(0 if free else n, pts)] * (it["demand"] * copies)

    return parts, d["strip_height"]


def synthetic(kind, n, seed):
    rng = random.Random(seed)
    parts = []

    for i in range(n):
        k = kind if kind != "mix" else ("rect", "ell", "gear")[i % 3]
        w, h = rng.uniform(80, 400), rng.uniform(60, 250)

        if k == "rect":
            pts = [(0, 0), (w, 0), (w, h), (0, h)]
        elif k == "ell":
            a, b = w * rng.uniform(0.3, 0.6), h * rng.uniform(0.3, 0.6)
            pts = [(0, 0), (w, 0), (w, b), (a, b), (a, h), (0, h)]
        else:
            teeth, r0 = rng.randint(3, 7), 0.5 * h
            pts = [
                (
                    (r0 * (1 + 0.25 * math.sin(teeth * t))) * math.cos(t) * w / h,
                    (r0 * (1 + 0.25 * math.sin(teeth * t))) * math.sin(t),
                )
                for t in (2 * math.pi * j / 120 for j in range(120))
            ]

        parts.append((0, pts))

    return parts


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--sparrow")
    ap.add_argument("--synthetic")
    ap.add_argument("--out", required=True)
    ap.add_argument("--free", action="store_true")
    ap.add_argument("--copies", type=int, default=1)
    ap.add_argument("--n", type=int, default=40)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--sheet", help="WxH; default one long strip")
    a = ap.parse_args()

    if a.sparrow:
        parts, height = from_sparrow(a.sparrow, a.free, a.copies)
    else:
        parts, height = synthetic(a.synthetic, a.n, a.seed), 1500.0

    if a.sheet:
        width, height = map(float, a.sheet.lower().split("x"))
    else:
        diam = max(math.dist(p, q) for _, pts in parts for p in pts[:1] for q in pts)
        width = 3.0 * sum(area(p) for _, p in parts) / height + 2.0 * diam

    with open(a.out, "w") as f:
        f.write(f"{width!r} {height!r}\n")

        for rot, pts in parts:
            f.write(f"{rot} {len(pts)} " + " ".join(f"{x!r} {y!r}" for x, y in pts) + "\n")

    print(
        f"{a.out}: {len(parts)} parts, {sum(len(p) for _, p in parts)} points, sheet {width:.6g} x {height:.6g}"
    )


if __name__ == "__main__":
    main()
