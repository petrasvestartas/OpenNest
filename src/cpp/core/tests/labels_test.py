"""Tests of the label functions of the OpenNest core (part of the nfp_nest library), checked with Shapely.

    python labels_test.py path/to/nfp_nest.so [--quick]

Every label is checked against the same rules: inside the material, a quarter of the text height clear of edges and
holes, readable from the left or from the right, never higher than wanted, and no place found by trial has room for a
much larger one. Then moved and mirrored parts, markings, labels beside small parts, odd input, and time.
"""

import ctypes as C
import math
import random
import sys

from fair_time import Clock
from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.geometry import box

ARGS = [a for a in sys.argv[1:] if not a.startswith("--")]
QUICK = "--quick" in sys.argv
NO_ROOM, INSIDE, BESIDE = 0, 1, 2
MARGIN = 0.25
bad = 0


class Label(C.Structure):
    _fields_ = [(n, C.c_double) for n in ("x", "y", "dx", "dy", "height")] + [
        ("state", C.c_int),
        ("reserved", C.c_int),
    ]


class Placement(C.Structure):
    _fields_ = [(n, C.c_double) for n in ("m00", "m01", "m10", "m11", "tx", "ty", "tz")]


lib = C.CDLL(ARGS[0])


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def dbls(v):
    return (C.c_double * max(1, len(v)))(*v)


def check(ok, name):
    global bad

    if not ok:
        bad += 1

    print(("ok    " if ok else "FAIL  ") + name)


def arrays(parts, markings=()):
    """parts: polygons. markings: per part a list of open lines."""
    counts, sizes, xy, kinds = [], [], [], []

    for i, p in enumerate(parts):
        lines = [(0, list(p.exterior.coords)[:-1])] + [
            (0, list(r.coords)[:-1]) for r in p.interiors
        ]
        lines += [(1, m) for m in (markings[i] if markings else [])]
        counts.append(len(lines))

        for kind, line in lines:
            kinds.append(kind)
            sizes.append(len(line))
            xy += [v for q in line for v in q[:2]]

    return ints(counts), ints(sizes), dbls(xy), ints(kinds)


def place(parts, texts, height=0.0, least=0.0, markings=()):
    counts, sizes, xy, kinds = arrays(parts, markings)
    out, heights = (Label * max(1, len(parts)))(), (C.c_double * 2)()
    n = lib.on_place_labels(
        len(parts),
        counts,
        sizes,
        xy,
        kinds,
        dbls([v for t in texts for v in t]),
        C.c_double(height),
        C.c_double(least),
        out,
        heights,
    )

    return n, list(out)[: len(parts)], tuple(heights)


def frame(label, text, margin=0.0):
    w, h = (text[0] / 2 + margin) * label.height, (text[1] / 2 + margin) * label.height
    return Polygon(
        [
            (
                label.x + a * w * label.dx - b * h * label.dy,
                label.y + a * w * label.dy + b * h * label.dx,
            )
            for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))
        ]
    )


def bend(inner, outer, start, end, n=60):
    at = [start + (end - start) * i / n for i in range(n + 1)]
    return Polygon(
        [(outer * math.cos(a), outer * math.sin(a)) for a in at]
        + [(inner * math.cos(a), inner * math.sin(a)) for a in reversed(at)]
    )


def crescent(r, shift):
    return Point(0, 0).buffer(r, 64).difference(Point(shift, 0).buffer(r, 64))


SHAPES = {
    "plate": box(0, 0, 200, 100),
    "ring": Point(0, 0).buffer(100, 64).difference(Point(0, 0).buffer(80, 64)),
    "thin ring": Point(0, 0).buffer(100, 64).difference(Point(0, 0).buffer(97, 64)),
    "thin L": Polygon([(0, 0), (300, 0), (300, 12), (12, 12), (12, 200), (0, 200)]),
    "crescent": crescent(100, 40),
    "thin crescent": crescent(100, 8),
    "arc": bend(90, 100, 0.3, 2.6),
    "triangle": Polygon([(0, 0), (120, 0), (30, 90)]),
    "sharp triangle": Polygon([(0, 0), (300, 90), (292, 118)]),
    "hole in the middle": Polygon(
        box(0, 0, 100, 100).exterior, [Point(50, 50).buffer(35).exterior]
    ),
    "perforated": Polygon(
        box(0, 0, 100, 60).exterior,
        [Point(10 + 20 * i, 10 + 20 * j).buffer(6).exterior for i in range(5) for j in range(3)],
    ),
    "long bar": box(0, 0, 2000, 15),
    "upright bar": box(0, 0, 15, 800),
    "leaning bar": affinity.rotate(box(0, 0, 400, 12), 37),
    "falling bar": affinity.rotate(box(0, 0, 400, 12), -62),
    "comb": Polygon(
        [
            (0, 0),
            (100, 0),
            (100, 60),
            (90, 60),
            (90, 10),
            (70, 10),
            (70, 60),
            (60, 60),
            (60, 10),
            (40, 10),
            (40, 60),
            (30, 60),
            (30, 10),
            (10, 10),
            (10, 60),
            (0, 60),
        ]
    ),
    "star": Polygon(
        [
            (
                (100 if i % 2 == 0 else 25) * math.cos(i * math.pi / 7),
                (100 if i % 2 == 0 else 25) * math.sin(i * math.pi / 7),
            )
            for i in range(14)
        ]
    ),
    "U": Polygon(
        [(0, 0), (100, 0), (100, 100), (85, 100), (85, 15), (15, 15), (15, 100), (0, 100)]
    ),
    "needle": Polygon([(0, 0), (500, 1), (500, 2)]),
}
TEXTS = {"one letter": (0.5, 1.0), "12.3": (2.3, 1.0), "a long name": (9.0, 1.3)}


def problems(part, text, label, height, least, tries):
    """What is wrong with a label, or None. part may be mirrored or moved."""

    if abs(math.hypot(label.dx, label.dy) - 1) > 1e-9:
        return "direction is no unit vector"

    if label.height > height * (1 + 1e-9):
        return "higher than wanted"

    size = math.sqrt(part.area)

    if label.state == INSIDE:
        if label.height < least * (1 - 1e-9):
            return "smaller than the smallest"

        if not part.buffer(1e-7 * size).contains(frame(label, text, MARGIN)):
            return "not inside with its margin"

        if not (label.dx > 1e-9 or (abs(label.dx) <= 1e-9 and label.dy > 0)):
            return "upside down"
    elif label.height >= least:
        return "there is room, but no label"

    # Trial: random places and directions, a little larger than what was found.
    if label.height < height:
        rnd = random.Random(7)
        trial = Label(height=min(height, label.height * 1.15 + 1e-3 * least))
        x0, y0, x1, y1 = part.bounds

        for _ in range(tries):
            trial.x, trial.y, a = (
                rnd.uniform(x0, x1),
                rnd.uniform(y0, y1),
                rnd.uniform(-math.pi / 2, math.pi / 2),
            )

            if not part.contains(Point(trial.x, trial.y)):
                continue

            trial.dx, trial.dy = math.cos(a), math.sin(a)

            if part.contains(frame(trial, text, MARGIN)):
                return f"a label {trial.height / max(label.height, 1e-12):.2f} times as high fits"

    return None


def main():
    tries = 1500 if QUICK else 20000

    for scale, where, unit in (
        (1, (0, 0), "mm"),
        (0.001, (0, 0), "metres"),
        (1, (3e5, -8e5), "far from the origin"),
    ):
        for name, text in TEXTS.items():
            wrong = []

            for shape, part in SHAPES.items():
                part = affinity.translate(affinity.scale(part, scale, scale, origin=(0, 0)), *where)

                for height in (5 * scale, 40 * scale):
                    least = 1.5 * scale
                    n, (label,), heights = place([part], [text], height, least)
                    said = problems(
                        part, text, label, height, least, tries if unit == "mm" else tries // 10
                    )

                    if said or n != (label.state == INSIDE) or heights != (height, least):
                        wrong.append(f"{shape}, {height}: {said}")

            check(not wrong, f"{name}, {unit}" + "".join("\n        " + w for w in wrong))

    # Direction and place
    def one(shape, height, text=TEXTS["12.3"], least=0.0):
        return place([SHAPES[shape]], [text], height, least)[1][0]

    a = one("plate", 10)
    check(
        (a.x, a.y, a.dx, a.dy, a.height, a.state) == (100, 50, 1, 0, 10, INSIDE),
        "plate: in the middle, level, as high as wanted",
    )
    a = one("long bar", 8)
    check(a.dx == 1 and abs(a.x - 1000) < 20 and a.height == 8, "long bar: near the middle")
    a = one("upright bar", 8)
    check(abs(a.dy - 1) < 1e-9 and a.height == 8, "upright bar: read from the right side")

    for shape, angle in (("leaning bar", 37), ("falling bar", -62)):
        a = one(shape, 7)
        check(
            abs(math.degrees(math.atan2(a.dy, a.dx)) - angle) < 1e-6 and a.height == 7,
            shape + ": along the bar",
        )

    a = one("thin ring", 20)
    check(
        a.state == NO_ROOM and 0 < a.height < 5, "too small: no label, and the size that would fit"
    )
    n, labels, heights = place(
        [box(0, 0, 100, 100), box(0, 0, 10, 10), box(0, 0, 200, 50)], [(1, 1)] * 3
    )
    check(
        math.isclose(heights[0], 12)
        and math.isclose(heights[1], 3)
        and n == 3
        and math.isclose(labels[1].height, 10 / 1.5),
        "height without a value: from the middle part size, the smallest a quarter of it",
    )

    # The same input gives the same labels, whatever the winding, a repeated first point and the
    # place in the plane.
    parts, texts = list(SHAPES.values()), [TEXTS["12.3"]] * len(SHAPES)
    first = place(parts, texts, 20)[1]
    check(
        all(bytes(p) == bytes(q) for p, q in zip(first, place(parts, texts, 20)[1])),
        "same input, same labels",
    )
    turned = [
        Polygon(list(p.exterior.coords)[::-1], [list(r.coords)[::-1] for r in p.interiors])
        for p in parts
    ]
    ok = all(
        math.isclose(p.height, q.height, rel_tol=0.03) and p.state == q.state
        for p, q in zip(first, place(turned, texts, 20)[1])
    )
    check(ok, "the winding of the outlines does not matter")

    # Moved parts
    rnd, wrong = random.Random(3), 0

    for part, text, label in zip(parts, texts, first):
        for mirror in (1, -1):
            a, tx, ty = rnd.uniform(0, 7), rnd.uniform(-500, 500), rnd.uniform(-500, 500)
            c, s = math.cos(a), math.sin(a)
            move, out = Placement(c * mirror, -s, s * mirror, c, tx, ty, 5), Label()
            lib.on_move_label(C.byref(label), C.byref(move), C.byref(out))
            there = affinity.affine_transform(
                part, [move.m00, move.m01, move.m10, move.m11, tx, ty]
            )

            if label.state == INSIDE and not there.buffer(1e-6 * math.sqrt(part.area)).contains(
                frame(out, text, MARGIN)
            ):
                wrong += 1

            # same place of the part, same size; the frame to its left is never mirrored because
            # only dx, dy are given
            q = affinity.affine_transform(
                Point(label.x, label.y), [move.m00, move.m01, move.m10, move.m11, tx, ty]
            )
            wrong += (
                q.distance(Point(out.x, out.y)) > 1e-9
                or not math.isclose(out.height, label.height)
                or out.state != label.state
            )

    check(wrong == 0, "moved, turned and mirrored parts keep their label inside")

    # Markings
    plate = SHAPES["plate"]
    lines = [[(100, 10), (100, 90)], [(20, 50), (180, 50)]]
    label = place([plate], [TEXTS["12.3"]], 10, 0, [lines])[1][0]
    check(
        label.height == 10
        and all(frame(label, TEXTS["12.3"], 0.2).disjoint(LineString(m)) for m in lines),
        "clear of markings",
    )
    hatch = [[(0, y / 2), (200, y / 2)] for y in range(200)]
    label = place([plate], [TEXTS["12.3"]], 10, 0, [hatch])[1][0]
    check(label.height == 10 and label.state == INSIDE, "over markings that leave no room")

    # Beside
    small = [box(0, 0, 4, 4), box(5, 0, 9, 4), box(-60, -60, -20, 60), box(12, -30, 14, 30)]
    n, labels, _ = place(small, [(1, 1)] * 4, 10, 8)
    own = [i for i, entry in enumerate(labels) if entry.state == NO_ROOM]
    asked = (Label * len(own))(*[Label(height=8) for _ in own])
    counts, sizes, xy, _ = arrays(small)
    n = lib.on_labels_beside(
        len(small), counts, sizes, xy, len(own), ints(own), dbls([1.0, 1.0] * len(own)), asked
    )
    frames = [frame(entry, (1, 1)) for entry in asked if entry.state == BESIDE]
    check(
        own == [0, 1, 3]
        and n == len(frames) == 3
        and all(entry.dx == 1 for entry in asked)
        and all(f.disjoint(p) for f in frames for p in small)
        and all(f.disjoint(g) for f in frames for g in frames if f is not g)
        and all(f.distance(small[i]) < 25 for f, i in zip(frames, own)),
        "beside small parts: near, on no part and no other label",
    )
    full = [box(10 * i, 10 * j, 10 * i + 9.9, 10 * j + 9.9) for i in range(9) for j in range(9)]
    counts, sizes, xy, _ = arrays(full)
    asked = (Label * 1)(Label(height=8))
    check(
        lib.on_labels_beside(81, counts, sizes, xy, 1, ints([40]), dbls([1.0, 1.0]), asked) == 0
        and asked[0].state == NO_ROOM,
        "beside: nothing when every place is taken",
    )

    # Odd input
    none = lib.on_place_labels(
        0, None, None, None, None, None, C.c_double(0), C.c_double(0), None, None
    )
    flat = place(
        [Polygon([(0, 0), (1, 0), (2, 0)]), Polygon([(0, 0), (0, 0), (0, 0)]), box(0, 0, 1, 1)],
        [(1, 1), (1, 1), (0, 1)],
        1,
    )
    nan = place([box(0, 0, 1, 1)], [(1, 1)], math.nan)[0]
    hole = place([Polygon([(0, 0), (1, 0), (math.inf, 1)])], [(1, 1)], 1)[0]
    check(
        none == 0
        and flat[0] == 0
        and all(entry.state == NO_ROOM for entry in flat[1])
        and nan < -1e9
        and hole < -1e9,
        "no parts, flat parts, no text, bad numbers",
    )

    # Time
    many = [
        affinity.rotate(SHAPES[k], 17 * i, origin=(0, 0))
        for i in range(4 if QUICK else 20)
        for k in SHAPES
    ]
    fine = Point(0, 0).buffer(100, 1000).difference(Point(0, 0).buffer(80, 1000))
    clock = Clock()
    place(many, [TEXTS["a long name"]] * len(many), 40)
    t_many = clock.work() / len(many)
    clock = Clock()
    place([fine], [TEXTS["a long name"]], 40)
    t_fine = clock.work()
    check(
        t_many < 0.05 and t_fine < 3,
        f"time: {1000 * t_many:.1f} ms per awkward part, {1000 * t_fine:.0f} ms for a ring of 8000 points",
    )
    print("passed" if not bad else f"{bad} failed")

    return bad


if __name__ == "__main__":
    sys.exit(main())
