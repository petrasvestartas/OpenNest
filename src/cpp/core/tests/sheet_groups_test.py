"""Tests of the search for fewer sheets (on_nest_few_parts, on_nest_fewer_sheets).

    python sheet_groups_test.py path/to/nfp_nest.so path/to/nest_constructive.so [--quick]

Sheets of 300 x 200 are cut into a few parts each, the parts turned and mixed. The start has one part on every sheet.
"""

import math
import random
import sys
import time

import tidy_test as t
from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import Polygon
from shapely.ops import split
from tidy_test import C
from tidy_test import D
from tidy_test import P
from tidy_test import check
from tidy_test import dbls
from tidy_test import ints
from tidy_test import lib
from tidy_test import rect

W, H = 300.0, 200.0
ENGINE = C.CDLL(sys.argv[2]).nc_solve
FILL = C.cast(ENGINE, P)


class NcPlacement(C.Structure):
    _fields_ = [(n, C.c_int) for n in ("part", "copy", "sheet", "mirrored")] + [
        (n, D) for n in ("tx", "ty", "angle")
    ]


SOLVE = C.CFUNCTYPE(
    C.c_int,
    P,
    C.c_int,
    P,
    P,
    P,
    P,
    C.c_int,
    P,
    P,
    C.c_int,
    P,
    P,
    P,
    C.c_int,
    D,
    D,
    P,
    C.POINTER(NcPlacement),
    C.c_int,
    P,
)


@SOLVE
def careless(*a):
    """The constructive engine with every part 0.00008 too far to the left: a sliver of little area."""
    code = C.cast(ENGINE, SOLVE)(*a)
    careless.calls += 1

    for k in range(a[18]):
        a[17][k].tx -= 0.00008

    return code


careless.calls = 0


@SOLVE
def noted(*a):
    """The constructive engine with angles that differ a little from answer to answer; they are kept."""
    code = C.cast(ENGINE, SOLVE)(*a)
    noted.calls += 1

    for k in range(a[18]):
        q = a[17][k]
        q.angle += 5e-8 * noted.calls

        if q.sheet >= 0:
            noted.given[round(q.tx, 9), round(q.ty, 9)] = q.angle

    return code


noted.calls, noted.given = 0, {}


class Settings(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in ("struct_size", "seed", "rotations", "input_order", "solid_parts", "reserved")
    ] + [("seconds", D), ("work", D), ("nc_solve", P)]


def cut_parts(seed, sheets, steps):
    """Parts of full sheets, cut by slanted lines; steps 0: turned by any angle, else by steps of 360 / steps."""
    r, parts = random.Random(seed), []

    for _ in range(sheets):
        pieces = [Polygon(rect(W, H))]

        while len(pieces) < 5:
            big = max(pieces, key=lambda p: p.area)
            pieces.remove(big)
            c, long = (
                big.centroid,
                max(
                    zip(*[big.minimum_rotated_rectangle.exterior.coords[k:] for k in (0, 1)]),
                    key=lambda e: math.dist(*e),
                ),
            )
            a = (
                math.atan2(long[1][1] - long[0][1], long[1][0] - long[0][0])
                + math.pi / 2
                + r.uniform(-0.3, 0.3)
            )
            d = (900 * math.cos(a), 900 * math.sin(a))
            pieces += split(
                big, LineString([(c.x - d[0], c.y - d[1]), (c.x + d[0], c.y + d[1])])
            ).geoms

        for p in pieces:
            turned = affinity.rotate(
                p, 360 / steps * r.randrange(steps) if steps else r.uniform(0, 360), origin=(0, 0)
            )
            parts.append(
                list(affinity.scale(turned, 0.998, 0.998, origin="centroid").exterior.coords)[:-1]
            )

    r.shuffle(parts)

    return parts


class Job:
    def __init__(self, parts, sheets, steps=0, together=None):
        """One part on every sheet, by hand; parts without a sheet are left out. sheets: ring lists."""
        self.parts, self.sheets, self.h = parts, sheets, P(lib.on_nest_create())

        def ring(pts, dx=0.0):
            return dbls([v for x, y in pts + pts[:1] for v in (x + dx, y, 0.0)])

        for k, rings in enumerate(sheets):
            flat = [v for r in rings for v in ring(r, 1000.0 * k)]
            assert (
                lib.on_nest_add_sheet(
                    self.h, 0, len(rings), ints([len(r) + 1 for r in rings]), dbls(flat)
                )
                >= 0
            )

        for k, p in enumerate(parts):
            assert (
                lib.on_nest_add_group(self.h, 0, 1, ints([len(p) + 1]), ring(p), 1, steps, k) >= 0
            )

        flat = (P * 32)()
        assert lib.on_nest_flatten(self.h, 0, flat) >= 0
        _n, at, on = len(parts), [], []

        for k, p in enumerate(parts):
            free, spot = Polygon(sheets[0][0], sheets[0][1:]), None
            b = Polygon(p).bounds

            for q in range(4 if steps else 72):
                a = 2 * math.pi * q / (steps or 72)
                m = affinity.rotate(Polygon(p), a, origin=(0, 0), use_radians=True)
                b = m.bounds

                for u, v in (
                    (0.01, 0.01),
                    (0.99, 0.01),
                    (0.01, 0.99),
                    (0.99, 0.99),
                    (0, 0),
                    (1, 1),
                ):
                    x, y = u * (W - b[2] + b[0]) - b[0], v * (H - b[3] + b[1]) - b[1]

                    if spot is None and free.contains(affinity.translate(m, x, y)):
                        affinity.rotate(Polygon(p), a, origin=(0, 0), use_radians=True)
                        spot = (x, y, a)

            on.append(k if spot and k < len(sheets) else -1)
            at.append(spot or (0.0, 0.0, 0.0))

        # the engines see a part from its first point
        moved = []

        for p, (x, y, a) in zip(parts, at):
            fx, fy = p[0]
            moved.append(
                (
                    x + math.cos(a) * fx - math.sin(a) * fy,
                    y + math.sin(a) * fx + math.cos(a) * fy,
                    a,
                )
            )

        assert (
            lib.on_nest_set_result(
                self.h,
                0,
                dbls([m[0] for m in moved]),
                dbls([m[1] for m in moved]),
                dbls([m[2] for m in moved]),
                ints(on),
                len(sheets),
            )
            >= 0
        )
        assert lib.on_nest_assemble(self.h) >= 0

    def fewer(self, order=0, seed=1, fill=FILL, work=3e8):
        return lib.on_nest_fewer_sheets(
            self.h, C.byref(Settings(C.sizeof(Settings), seed, 0, order, 0, 0, 0.0, work, fill))
        )

    def result(self):
        n = len(self.parts)
        group, sheet, at, pairs = (
            ints([0] * n),
            ints([0] * n),
            (t.Placement * n)(),
            ints([0] * (2 * len(self.sheets) + 2)),
        )
        assert (
            lib.on_nest_result(self.h, n, group, sheet, at) == n
            and lib.on_nest_result_sheets(self.h, len(self.sheets) + 1, pairs) >= 0
        )

        return [
            (g, pairs[2 * s + 1] if s >= 0 else -1, m.m00, m.m01, m.m10, m.m11, m.tx, m.ty)
            for g, s, m in zip(group, sheet, at)
        ]

    def problem(self, steps=0):
        """What is wrong with the result, or an empty text."""
        out, on = self.result(), {}

        if sorted(r[0] for r in out) != list(range(len(self.parts))):
            return "a part is missing or twice there"

        for g, s, a, b, c, d, x, y in out:
            if s < 0:
                continue

            p = affinity.affine_transform(Polygon(self.parts[g]), [a, b, c, d, x - 1000.0 * s, y])

            if a * d - b * c < 0:
                return "mirrored"

            turn = math.atan2(c, a) * steps / (2 * math.pi)

            if abs(turn - round(turn)) > 1e-7:
                return "rotation limit"

            if p.difference(Polygon(self.sheets[s][0], self.sheets[s][1:])).area > 1e-2:
                return "outside of the sheet"

            low, high = Polygon(self.sheets[s][0]).bounds, p.bounds

            if max(low[0] - high[0], low[1] - high[1], high[2] - low[2], high[3] - low[3]) > 5e-5:
                return "over the edge of the sheet"

            if any(p.intersection(q).area > 1e-2 for q in on.get(s, [])):
                return "overlap"

            on.setdefault(s, []).append(p)

        return ""

    def used(self):
        return len({r[1] for r in self.result() if r[1] >= 0})

    def left(self):
        return sum(r[1] < 0 for r in self.result())

    def cut_off(self):
        """The share of the sheet that a cut from side to side takes off, on the sheet where that is least."""
        on = {}

        for g, s, a, b, c, d, x, y in self.result():
            on.setdefault(s, []).append(
                affinity.affine_transform(
                    Polygon(self.parts[g]), [a, b, c, d, x - 1000.0 * s, y]
                ).bounds
            )

        return min(
            min(
                max(b[2] for b in layout) / W,
                1 - min(b[0] for b in layout) / W,
                max(b[3] for b in layout) / H,
                1 - min(b[1] for b in layout) / H,
            )
            for layout in on.values()
        )


def main():
    quick, sheet = "--quick" in sys.argv, [rect(W, H)]

    for steps in (0, 4, 2):
        for seed in range(1, 3 if quick else 9):
            for fill in (FILL, P()):
                job = Job(cut_parts(seed, 3, steps), [sheet] * 15, steps)
                before, left, few = job.used(), job.left(), lib.on_nest_few_parts(job.h, 0)
                got = job.fewer(fill=fill)
                text = job.problem(steps)
                check(
                    few == 1
                    and not text
                    and got == before - job.used() + left - job.left()
                    and job.left() == 0
                    and job.used() <= 5,
                    f"3 full sheets, {steps or 'free'} turns, seed {seed}, {'two fillers' if fill else 'alone'}: {before} -> {job.used()} sheets {text}",
                )

    job = Job(cut_parts(2, 6, 0), [sheet] * 30)
    job.fewer(fill=C.cast(careless, P), work=3.6e7)
    check(
        careless.calls > 0 and not job.problem() and job.left() == 0,
        f"a filler that goes over the edge: {job.used()} sheets {job.problem()}",
    )
    same = far = 0

    for seed in (1, 2, 3, 4):
        parts = cut_parts(seed, 6, 0)
        job = Job(parts, [sheet] * 30)
        job.fewer(fill=C.cast(noted, P), work=3.6e7)

        for g, s, a, b, c, d, x, y in job.result():
            u, v = parts[g][0]  # the engine turns about the first point
            angle = noted.given.get(
                (round(a * u + b * v + x - 1000.0 * s, 9), round(c * u + d * v + y, 9))
            )

            if angle is not None:
                same += 1
                far = max(far, abs(math.remainder(math.atan2(c, a) - angle, 2 * math.pi)))

    check(
        same > 0 and far < 1e-9,
        f"{same} parts from the other filler keep its angles: off by {far:.1e}",
    )
    parts = cut_parts(5, 3, 0)
    a, b = Job(parts, [sheet] * 15), Job(parts, [sheet] * 15)
    a.fewer(), b.fewer()
    check(a.result() == b.result(), "same seed, same layout")
    job = Job(parts, [sheet] * 6)
    left, got = job.left(), job.fewer()
    check(
        left >= 9 and job.left() == 0 and not job.problem(),
        f"{left} parts left out of 6 sheets find a place, {job.used()} sheets",
    )
    holed = [rect(W, H), rect(40, 40, 130, 80)[::-1]]
    job = Job([p for p in cut_parts(5, 6, 0) if Polygon(p).area < 13000], [holed] * 30)
    before, got = job.used(), job.fewer()
    check(got > 0 and not job.problem(), f"sheets with a hole: {before} -> {job.used()}")

    # The bound by area must not be too strict: halves fill a sheet exactly, turned, and round a
    # hole of the sheet.
    def turned(p):
        return list(affinity.rotate(Polygon(p), 35, origin=(0, 0)).exterior.coords)[:-1]

    half = [(0, 0), (150, 0), (150, 60), (110, 60), (110, 140), (150, 140), (150, 200), (0, 200)]

    for name, part, rings in (
        ("halves", rect(150, 200), sheet),
        ("turned halves", turned(rect(150, 200)), sheet),
        ("halves round a hole of the sheet", half, [rect(W, H), rect(80, 80, 110, 60)[::-1]]),
    ):
        job = Job([part] * 6, [rings] * 6)
        job.fewer()
        check(
            job.left() == 0 and job.used() == 3 and not job.problem(),
            f"{name}: 6 on {job.used()} sheets, {job.left()} left out {job.problem()}",
        )

    # At that bound the rest of the last sheet still gets larger.
    for seed in (3, 8):
        job = Job(sorted(cut_parts(seed, 3, 0), key=lambda p: Polygon(p).area)[4:], [sheet] * 11)
        job.fewer()
        check(
            job.used() == 3 and job.cut_off() < 0.95 and not job.problem(),
            f"fewest sheets by area, seed {seed}: {job.cut_off():.2f} of the last one is cut off {job.problem()}",
        )

    # Where only one part fits a sheet, or slanted parts have fixed angles, nearly every try fails.
    # The search has to end by its work there too: a tenth of the usual work.
    r = random.Random(1)

    def large():
        return [
            (0, 0),
            (r.uniform(204, 216), r.uniform(0, 6)),
            (r.uniform(200, 210), r.uniform(104, 112)),
            (r.uniform(0, 6), r.uniform(100, 104)),
        ]

    disc = [
        (85 * math.cos(math.pi * k / 500), 85 * math.sin(math.pi * k / 500)) for k in range(1000)
    ]
    corner = [rect(W, H), rect(100, 80, 100, 110)[::-1]]

    for name, parts, rings, *steps in (
        ("equal parts", [rect(205, 105)] * 130, sheet),
        ("quarter turns", cut_parts(1, 24, 0), sheet, 4),
        ("two sizes", [rect(250, 150)] * 30 + [rect(205, 105)] * 100, sheet),
        ("different parts", [large() for _ in range(130)], sheet),
        ("1000 points", [disc] * 130, sheet),
        ("a hole in the sheet", [rect(205, 105)] * 130, corner),
        ("different parts, a hole in the sheet", [large() for _ in range(130)], corner),
    ):
        job = Job(parts, [rings] * 130, *steps)
        before, started = job.used() + job.left(), time.process_time()
        job.fewer(work=5e8)
        took = time.process_time() - started
        check(
            took < 12 and job.used() + job.left() <= before and not job.problem(*steps),
            f"nearly every try fails, {name}: {took:.1f} s {job.problem(*steps)}",
        )

    def same(name, job, order=0):
        before = job.result()
        check(
            lib.on_nest_few_parts(job.h, order) == 0
            and job.fewer(order) == 0
            and job.result() == before,
            f"{name}: nothing happens",
        )

    same("order of the parts", Job(parts, [sheet] * 15), 2)
    same("different sheets", Job(parts, [sheet] * 14 + [[rect(W + 10, H)]]))
    same("many small parts", Job([rect(20 + k % 7, 15) for k in range(60)], [sheet] * 60))
    job = Job(parts, [sheet] * 15)
    before = job.result()
    lib.on_nest_stop(job.h)
    check(job.fewer() == 0 and job.result() == before, "after on_nest_stop nothing happens")
    sys.exit(t.bad)


if __name__ == "__main__":
    main()
