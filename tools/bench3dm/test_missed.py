"""Tests of missed.py on layouts with places left free on purpose. Needs g++, numpy and shapely."""

import math
import random
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import missed  # noqa: E402


def rect(w, h, x=0.0, y=0.0):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


def turned(ring, degrees):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return [[c * x - s * y, s * x + c * y] for x, y in ring]


def job(parts, w=1000.0, h=600.0, spacing=0.0, margin=0.0, count=2):
    return {
        "schema": "opennest.job/1",
        "measure": "sheets",
        "spacing": spacing,
        "margin": margin,
        "sheets": [{"count": count, "outer": rect(w, h), "holes": []}],
        "parts": [
            {"id": k, "qty": 1, "rotations": n, "outer": o, "holes": hs}
            for k, (o, hs, n) in enumerate(parts)
        ],
    }


def at(part, sheet, x, y, degrees=0.0):
    return {
        "part": part,
        "copy": 0,
        "sheet": sheet,
        "angle": math.radians(degrees),
        "tx": x,
        "ty": y,
    }


def slot(width, spacing, rotations, tilt=0.0):
    """Two plates with a slot of `width` between them; the part of 100 x 600 lies on sheet 2."""
    gap = width + 2 * spacing
    parts = [
        (rect(400, 600), [], 0),
        (rect(600 - gap, 600), [], 0),
        (turned(rect(100, 600), tilt), [], rotations),
    ]

    return job(parts, spacing=spacing), [at(0, 0, 0, 0), at(1, 0, 400 + gap, 0), at(2, 1, 400, 0)]


def fits(j, placements):
    return missed.Layout(j, placements).fits()


def test_a_slot_of_the_exact_width():
    for spacing in (0.0, 5.0):
        for tilt in (0.0, 37.3, 90.0):
            j, p = slot(100.0, spacing, 0, tilt)
            assert len(fits(j, p)) == 1, (spacing, tilt)

        assert not fits(*slot(100.0 - 0.02, spacing, 0)), "too narrow by 0.02"

    assert (
        len(fits(*slot(100.0, 5.0, 4, 90.0))) == 1 and len(fits(*slot(100.0, 5.0, 2, 180.0))) == 1
    )
    assert not fits(*slot(100.0, 5.0, 2, 90.0)), "half turns only"


def test_a_place_in_a_hole():
    ring = (rect(500, 580), [rect(200, 100, 150, 200)], 0)

    for spacing, size, found in ((0.0, 100.0, True), (4.0, 92.0, True), (4.0, 92.1, False)):
        j = job(
            [
                ring,
                (rect(size, 2 * size + (0 if spacing == 0 else 8)), [], 0),
                (rect(490, 590), [], 0),
            ],
            w=1000.0,
            h=600.0,
            spacing=spacing,
        )
        p = [at(0, 0, 0, 0), at(2, 0, 505, 5), at(1, 1, 0, 0)]
        assert bool(fits(j, p)) == found, (spacing, size)

    # the hole of the moved part goes around a placed part
    j = job([(rect(100, 100), [], 0), (rect(1000, 600), [rect(120, 120, 440, 240)], 1)])
    assert len(fits(j, [at(0, 0, 450, 250), at(1, 1, 0, 0)])) == 1
    assert not fits(j, [at(0, 0, 400, 250), at(1, 1, 0, 0)])


def test_a_whole_sheet_and_a_front_part():
    j = job([(rect(400, 600), [], 4), (rect(300, 300), [], 4), (rect(300, 300), [], 4)])
    row = missed.examine(j, [at(0, 0, 0, 0), at(1, 1, 0, 0), at(2, 1, 300, 0)])
    assert row["sheets"] == [2, 1] and row["valid"] == [True, True] and row["emptied"] == 1, row
    strip = dict(j, measure="length", sheets=[{"count": 1, "outer": rect(3000, 600), "holes": []}])
    row = missed.examine(strip, [at(0, 0, 0, 0), at(1, 0, 400, 0), at(2, 0, 700, 0)])
    assert row["shortened"] == 1 and row["valid"][1] and row["filled"][2] > row["filled"][0] + 5, (
        row
    )


def test_every_removed_part_is_found_again():
    """Parts at any angle, close together: each one is taken out, put on a second sheet at angle 0 and must fit again."""
    import shapely
    from shapely import affinity

    r, parts, places, shapes = random.Random(5), [], [], []

    for _ in range(4000):
        if len(parts) == 25:
            break

        n, size = r.randint(3, 9), r.uniform(40, 160)
        ring = [
            [
                size * r.uniform(0.4, 1) * math.cos(2 * math.pi * k / n),
                size * r.uniform(0.4, 1) * math.sin(2 * math.pi * k / n),
            ]
            for k in range(n)
        ]
        a, x, y = r.uniform(0, 360), r.uniform(0, 1000), r.uniform(0, 600)
        s = affinity.translate(affinity.rotate(shapely.Polygon(ring), a, origin=(0, 0)), x, y)

        if (
            s.is_valid
            and shapely.box(3, 3, 997, 597).contains(s)
            and all(s.distance(t) >= 3 for t in shapes)
        ):
            (
                parts.append((ring, [], 0)),
                shapes.append(s),
                places.append(at(len(parts) - 1, 0, x, y, a)),
            )

    assert len(parts) == 25
    j = job(parts, spacing=3.0, margin=3.0)

    for k in range(25):
        other = [dict(p, sheet=1) if i == k else dict(p) for i, p in enumerate(places)]
        x = missed.Layout(j, other)
        found = x.fits()
        assert len(found) == 1, k
        x.at[k].update(
            sheet=0, angle=math.radians(found[0]["angle"]), tx=found[0]["tx"], ty=found[0]["ty"]
        )
        assert x.measure()["valid"], k


def test_agrees_with_a_plain_search():
    """At one angle, against shapely on a fine grid of moves: a place on the grid must be found, and what is found is valid."""
    import shapely
    from shapely import affinity

    r, yes, no = random.Random(8), 0, 0

    for case in range(60):
        blocks = [(rect(r.uniform(140, 200), r.uniform(120, 200)), [], 1) for _ in range(9)]
        places = [at(k, 0, 200 * (k % 3) + r.uniform(0, 40), 200 * (k // 3), 0) for k in range(9)]
        w, h, t = r.uniform(60, 260), r.uniform(60, 260), r.uniform(20, 50)
        part = [[0, 0], [w, 0], [w, t], [t, t], [t, h], [0, h]]
        j = job(blocks + [(part, [], 1)], w=640, h=600)

        if not missed.bench.measure(j, places + [at(9, -1, 0, 0)])["valid"]:
            continue

        solid = shapely.union_all(
            [
                affinity.translate(shapely.Polygon(b[0]), p["tx"], p["ty"])
                for b, p in zip(blocks, places)
            ]
        )
        shape, grid = shapely.Polygon(part), False

        for x in range(0, int(640 - w), 4):
            for y in range(0, int(600 - h), 4):
                if not grid and not affinity.translate(shape, x, y).intersects(solid):
                    grid = True

        x = missed.Layout(j, places + [at(9, 1, 0, 0)])
        found = x.fits()
        assert bool(found) or not grid, case

        if found:
            x.at[-1].update(sheet=0, tx=found[0]["tx"], ty=found[0]["ty"])
            assert x.measure()["valid"], case

        yes, no = yes + bool(found), no + (not found)

    assert yes > 5 and no > 5, (yes, no)


if __name__ == "__main__":
    if not shutil.which("g++"):
        print("not run: no g++")
        sys.exit(0)

    for name, test in list(globals().items()):
        if name.startswith("test_") and (len(sys.argv) < 2 or sys.argv[1] in name):
            test()
            print("ok", name[5:].replace("_", " "), flush=True)
