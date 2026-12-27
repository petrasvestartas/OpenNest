"""Check before cutting (on_check_...): every kind of finding with a nest that has the fault and with one that has not, random nests
against Shapely, and real timber plates against the cutting simulation.

    python src/cpp/core/tests/check_test.py NFP_NEST [--quick]        # needs numpy, shapely; tool_path_run beside NFP_NEST
"""

import ctypes as C
import math
import random
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace

from shapely import affinity
from shapely.geometry import Polygon
from shapely.geometry import box

sys.path.insert(0, str(Path(__file__).parent))
import tool_path_test as real  # noqa: E402
from cut_sim import Tool  # noqa: E402
from cut_sim import simulate  # noqa: E402

QUICK = "--quick" in sys.argv
NEAR, SLANT, REACH, CORNER, SHEET, GRAIN, TWICE, MARK, LEFT_OUT = range(1, 10)
NO_SHEET, FIND = -1, -2
lib = None


class Placement(C.Structure):
    _fields_ = [(n, C.c_double) for n in "m00 m01 m10 m11 tx ty tz".split()]


class CFinding(C.Structure):  # with one field more than the library knows, as in a later version
    _fields_ = (
        [
            (n, C.c_int)
            for n in "struct_size kind level part copy other_part other_copy sheet ring edge count placed".split()
        ]
        + [(n, C.c_double) for n in "x y amount".split()]
        + [("text", C.c_char_p), ("later", C.c_double)]
    )


def load(path):
    global lib
    lib = C.CDLL(path)
    lib.on_check_create.restype = C.c_void_p
    lib.on_check_create.argtypes = [C.c_double, C.c_double, C.c_int]

    for name in ("error", "summary"):
        getattr(lib, "on_check_" + name).restype = C.c_char_p

    for name in "destroy error add_sheet add_part part_name part_grain part_marks part_above place lines run finding summary".split():
        getattr(lib, "on_check_" + name).argtypes = [C.c_void_p]  # the others as they are given


def rings_of(rings):
    points = [float(v) for r in rings for p in r for v in p[:2]]
    return (
        len(rings),
        (C.c_int * max(1, len(rings)))(*map(len, rings)),
        (C.c_double * max(1, len(points)))(*points),
    )


def at(x=0.0, y=0.0, degrees=0.0, mirror=False):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return Placement(c, s, s, -c, x, y, 0) if mirror else Placement(c, -s, s, c, x, y, 0)


def put(rings, m):
    return [
        [(m.m00 * p[0] + m.m01 * p[1] + m.tx, m.m10 * p[0] + m.m11 * p[1] + m.ty) for p in r]
        for r in rings
    ]


class Check:
    def __init__(self, kerf=0.0, first=0, tolerance=0.0):
        self.h = lib.on_check_create(kerf, tolerance, first)

    def __del__(self):
        lib.on_check_destroy(self.h)

    def __call__(self, name, *args):
        code = getattr(lib, "on_check_" + name)(self.h, *args)

        if code < 0:
            raise ValueError(lib.on_check_error(self.h).decode())

        return code

    def sheet(self, *rings, grain=0.0):
        return self("add_sheet", *rings_of(rings), C.c_double(grain))

    def part(
        self,
        *rings,
        copies=0,
        above=None,
        thickness=0.0,
        name=None,
        grain=None,
        one_way=False,
        marks=(),
    ):
        k = self("add_part", *rings_of(rings), copies)

        if above is not None:
            self("part_above", k, rings_of(above)[2], C.c_double(thickness))

        if name:
            self("part_name", k, name.encode())

        if grain is not None:
            self("part_grain", k, C.c_double(grain), int(one_way))

        if marks:
            self("part_marks", k, *rings_of(marks))

        return k

    def place(self, part, sheet, where=None):
        self("place", part, sheet, C.byref(where) if where else None)

    def run(self):
        out = []

        for i in range(self("run")):
            f = CFinding(struct_size=C.sizeof(CFinding), later=7)
            self("finding", i, C.byref(f))
            assert f.later == 7
            out.append(
                SimpleNamespace(
                    **{n: getattr(f, n) for n, _ in f._fields_[:-2]}, text=f.text.decode()
                )
            )  # the text ends with the handle

        self.summary = lib.on_check_summary(self.h).decode()

        return out

    def kinds(self):
        return [f.kind for f in self.run()]


def square(a=100.0, b=None):
    return [(0, 0), (a, 0), (a, b or a), (0, b or a)]


BOARD = square(1000)


class Kinds(unittest.TestCase):
    def pair(self, gap, kerf, a=None, b=None):
        c = Check(kerf)
        c.sheet(BOARD)
        c.place(c.part(a or square()), 0, at(100, 100))
        c.place(c.part(b or square()), 0, at(200 + gap, 100))

        return c

    def test_near(self):
        for kerf in (0.2, 4.0, 16.0):
            for part in (0.5, 0.98):
                (f,) = self.pair(part * kerf, kerf).run()
                self.assertEqual(
                    (
                        f.kind,
                        f.level,
                        f.part,
                        f.copy,
                        f.other_part,
                        f.other_copy,
                        f.sheet,
                        f.placed,
                    ),
                    (NEAR, 1, 0, 0, 1, 0, 0, 1),
                )
                self.assertAlmostEqual(f.amount, part * kerf, 6)
                self.assertTrue(199.99 <= f.x <= 200.01 + kerf and 100 <= f.y <= 200, (f.x, f.y))

            for part in (1.0, 1.5, 3):
                self.assertEqual(self.pair(part * kerf, kerf).kinds(), [])

        def curved(tolerance):  # points beside the true curve: a gap of 3.9 is meant to be 4
            c = Check(4.0, tolerance=tolerance)
            c.sheet(BOARD)
            c.place(c.part(square()), 0, at(100, 100))
            c.place(c.part(square()), 0, at(203.9, 100))

            return c.kinds()

        self.assertEqual((curved(0.0), curved(0.11)), ([NEAR], []))
        self.assertIn("touch", self.pair(0, 4).run()[0].text)
        self.assertEqual(self.pair(0, 0).kinds(), [])  # no kerf: parts may touch

    def test_overlap(self):
        for kerf in (0.0, 4.0):
            (f,) = self.pair(-10, kerf).run()
            self.assertEqual(f.kind, NEAR)
            self.assertAlmostEqual(f.amount, -10, 1)
            self.assertTrue(190 <= f.x <= 200 and 100 <= f.y <= 200)

        c = Check(2.0)  # one part inside the other, no edges near each other
        c.sheet(BOARD)
        c.place(c.part(square(400)), 0, at(100, 100))
        c.place(c.part(square(50)), 0, at(300, 300))
        self.assertEqual(c.kinds(), [NEAR])

        for hole, kinds in (
            ([(150, 150), (250, 150), (250, 250), (150, 250)], []),
            ([(150, 150), (201, 150), (201, 201), (150, 201)], [NEAR]),
        ):
            c = Check(2.0)  # in a hole of the part, with and without room
            c.sheet(BOARD)
            c.place(c.part(square(400), hole), 0, at(100, 100))
            c.place(
                c.part(square(50)),
                0,
                at(250.5 + (25 if not kinds else 0), 250.5 + (25 if not kinds else 0)),
            )
            self.assertEqual(c.kinds(), kinds)

    def test_two_sheets_do_not_meet(self):
        c = Check(4.0)
        c.sheet(BOARD)
        c.sheet(BOARD)
        p = c.part(square())
        c.place(p, 0, at(100, 100))
        c.place(p, 1, at(100, 100))
        self.assertEqual(c.kinds(), [])

    def test_slant(self):
        """Edges that lean by 45 degrees: with the gap of the kerf between the outlines from above a leaning tool cuts into the neighbour."""
        low, high = [(0, 0), (100, 0), (100, 100), (0, 100)], [(0, 0), (80, 0), (80, 100), (0, 100)]

        for gap, kinds in ((4.5, [SLANT]), (60, [])):
            c = Check(4.0)
            c.sheet(BOARD)
            c.place(c.part(low, above=[high], thickness=20.0), 0, at(100, 100))
            c.place(c.part(square()), 0, at(200 + gap, 100))
            found = c.run()
            self.assertEqual([f.kind for f in found], kinds)

            for f in found:
                self.assertEqual((f.part, f.other_part), (0, 1))
                self.assertGreater(f.amount, 0.5)

            self.assertNotIn("room for slanted cuts (", c.summary)

        self.assertEqual(self.pair(4.5, 4.0).kinds(), [])

    def reach(self, kerf, *rings, **more):
        c = Check(kerf)
        c.sheet(BOARD)
        c.place(c.part(*rings, **more), 0, at(100, 100))

        return c.run()

    def test_reach(self):
        slot = [
            (0, 0),
            (200, 0),
            (200, 100),
            (103, 100),
            (103, 50),
            (97, 50),
            (97, 100),
            (0, 100),
        ]  # 6 wide
        (f,) = self.reach(10.0, slot)
        self.assertEqual((f.kind, f.level, f.ring), (REACH, 1, 0))
        self.assertIn(f.edge, (3, 4, 5))
        self.assertTrue(45 < f.amount <= 50.1)
        self.assertIn("does not reach the end of the slot", f.text)
        self.assertEqual([f.kind for f in self.reach(5.0, slot)], [])
        hole = [(40, 40), (48, 40), (48, 60), (40, 60)]
        (f,) = self.reach(10.0, square(), hole)
        self.assertEqual((f.kind, f.ring), (REACH, 1))
        self.assertIn("opening 1 is not cut", f.text)
        self.assertIn("tool of 8 or less", f.text)
        self.assertEqual(self.reach(6.0, square(), hole), [])

    def test_reach_point(self):
        """A step that runs to a point on one face: a smaller tool does not help, and the sentence says so."""
        plate = next(p for p in real.vidy() if p.name == 1)

        for kerf in (12.0, 16.0):
            found = [
                f
                for f in self.reach(kerf, *plate.low, above=plate.high, thickness=45.0)
                if f.kind == REACH
            ]
            self.assertEqual({f.edge for f in found}, {66, 67, 91, 92})

            for f in found:
                self.assertIn("needs another cut; a smaller tool does not help", f.text)
                self.assertNotIn("or less", f.text)

    def test_corner(self):
        notch = [
            (0, 0),
            (200, 0),
            (200, 100),
            (125, 100),
            (100, 50),
            (75, 100),
            (0, 100),
        ]  # runs to a point
        found = self.reach(8.0, notch)
        self.assertIn(CORNER, [f.kind for f in found])
        f = next(f for f in found if f.kind == CORNER)
        self.assertEqual(f.level, 2)
        self.assertGreater(f.amount, 2.0)
        self.assertIn("in 1 sharp inside corner,", f.text)
        self.assertLess(math.dist((f.x, f.y), (200, 150)), 10)
        wide = [
            (0, 0),
            (200, 0),
            (200, 100),
            (150, 100),
            (150, 50),
            (90, 50),
            (90, 100),
            (0, 100),
        ]  # right corners are nothing to tell
        self.assertEqual(self.reach(8.0, wide), [])

    def over(self, x, y, sheet=(BOARD,), size=100.0, turn=0.0):
        c = Check()
        c.sheet(*sheet)
        c.place(c.part(square(size)), 0, at(x, y, turn))

        return c.run()

    def test_sheet(self):
        (f,) = self.over(907, 100)
        self.assertEqual((f.kind, f.level, f.part, f.sheet), (SHEET, 1, 0, 0))
        self.assertAlmostEqual(f.amount, 7, 1)

        for x, y, turn in ((900, 900, 0), (0, 0, 0), (1000, 0, 90)):
            self.assertEqual(self.over(x, y, turn=turn), [])

        knot = [(400, 400), (440, 400), (440, 440), (400, 440)]

        for x, by in (
            (310, 10),
            (380, 20),
        ):  # over its edge; all of it inside the part: to its middle
            (f,) = self.over(x, 370, (BOARD, knot))
            self.assertEqual(f.kind, SHEET)
            self.assertAlmostEqual(f.amount, by, 0)
            self.assertIn("hole of sheet 0", f.text)

        self.assertEqual(self.over(300, 380, (BOARD, knot)), [])

    def test_grain(self):
        def off(grain, turn, one_way=False, along=0.0, mirror=False):
            c = Check()
            c.sheet(BOARD, grain=along)
            c.place(c.part(square(), grain=grain, one_way=one_way), 0, at(500, 500, turn, mirror))

            return [(f.kind, round(f.amount, 6)) for f in c.run()]

        self.assertEqual(off(0, 90), [(GRAIN, 90)])
        self.assertEqual(off(0, 2), [(GRAIN, 2)])
        self.assertEqual(off(0, 180, True), [(GRAIN, 180)])
        self.assertEqual(off(30, 0, along=20), [(GRAIN, 10)])

        for clean in (
            (0, 0),
            (0, 180),
            (0, 0, True),
            (90, 90),
            (30, 60, False, 90),
            (0, 0.01),
            (30, 0, False, -30, True),
        ):
            self.assertEqual(off(*clean), [], clean)

    def lines(self, by):
        c = Check(4.0)
        c.sheet(BOARD)
        p = c.part(square())
        rings = []

        for x in (100, 300):
            c.place(p, 0, at(x, 100))
            rings.append(
                list(box(x, 100, x + 100, 200).buffer(by, join_style="mitre").exterior.coords)
            )

        c("lines", *rings_of(rings))

        return c.run()

    def test_kerf_twice(self):
        self.assertEqual(self.lines(2.0), [])  # half the kerf beside the parts
        (f,) = self.lines(4.0)
        self.assertEqual((f.kind, f.level, f.part, f.amount), (TWICE, 1, -1, 4))
        self.assertIn("set twice", f.text)
        (f,) = self.lines(0.0)
        self.assertEqual((f.kind, f.level), (TWICE, 2))

    def test_marks(self):
        def marked(*marks):
            c = Check()
            c.sheet(BOARD)
            c.place(
                c.part(square(), [(40, 40), (60, 40), (60, 60), (40, 60)], marks=marks),
                0,
                at(300, 200, 90),
            )

            return c.run()

        self.assertEqual(marked([(10, 10), (90, 10), (90, 90)], [(0, 0), (100, 0)]), [])
        (f,) = marked([(50, 10), (50, -20)], [(10, 10), (20, 20)])
        self.assertEqual((f.kind, f.part, f.placed), (MARK, 0, 1))
        self.assertAlmostEqual(f.amount, 20, 1)
        self.assertAlmostEqual(f.y, 250, 1)  # on the sheet, not in the drawing
        (f,) = marked([(30, 50), (70, 50)])  # over a hole of the part
        self.assertAlmostEqual(f.amount, 20, 1)

    def test_left_out(self):
        c = Check()
        c.sheet(BOARD)
        p, q, r = c.part(square(), copies=3), c.part(square(), copies=1), c.part(square())
        c.place(p, 0, at(0, 0))
        c.place(p, NO_SHEET)
        c.place(r, FIND, at(300, 0))
        c.place(r, FIND, at(5000, 0))
        self.assertEqual(
            [(f.kind, f.part, f.amount, f.placed) for f in c.run()],
            [(LEFT_OUT, p, 2, 1), (LEFT_OUT, q, 1, 0), (LEFT_OUT, r, 1, 1)],
        )
        self.assertIn("2 of 3 copies are on no sheet", c.run()[0].text)
        c = Check()
        c.sheet(BOARD)
        p = c.part(square(), copies=2)
        c.place(p, 0, at(0, 0))
        c.place(p, FIND, at(300, 0))
        self.assertEqual(c.kinds(), [])

    def test_words(self):
        """Names in the sentences; never that all is fine; what was not looked at is said with its reason."""
        c = self.pair(1.0, 4.0)
        c("part_name", 0, "Tür".encode())
        self.assertTrue(
            c.run()[0].text.startswith("Part Tür and part 1 are only 1 apart. The cut is 4 wide")
        )
        c = Check(4.0)  # copies are named, also at the end of a sentence
        c.sheet(BOARD)
        p = c.part(square(), above=[[(0, 0), (80, 0), (80, 100), (0, 100)]], thickness=20.0)

        for x in (100, 204.5):
            c.place(p, 0, at(x, 100))

        self.assertRegex(
            c.run()[0].text,
            r"^Part 0, copy 0, has slanted edges, and there the tool cuts [\d.]+ into part 0, copy 1\. The gap of 4\.5 ",
        )
        c = Check(first=1)
        c.sheet(BOARD)
        c.place(c.part(square(), copies=1), 0, at(950, 0))
        self.assertTrue(
            c.run()[0].text.startswith("Part 1 reaches 50 over the edge of sheet 1."),
            c.run()[0].text,
        )
        c = Check()
        self.assertEqual(c.kinds(), [])

        for words in (
            "Not checked: ",
            "(the kerf is 0)",
            "(no part has a grain)",
            "This is geometry only",
        ):
            self.assertIn(words, c.summary)

        self.assertNotIn("fine", c.summary)
        c = self.pair(10.0, 4.0)
        self.assertEqual(c.kinds(), [])
        self.assertIn(
            "Nothing found in: parts that overlap or are too near to each other; edges the tool cannot reach",
            c.summary,
        )

    def test_wrong_input(self):
        for kerf, tolerance in (
            (-1.0, 0),
            (math.nan, 0),
            (math.inf, 0),
            (1.0, -1),
            (1.0, math.nan),
        ):
            with self.assertRaises(ValueError):
                Check(kerf, tolerance=tolerance).run()

        c = Check()

        with self.assertRaises(ValueError):
            c.place(0, NO_SHEET)

        p = c.part(square())

        for wrong in (
            lambda: c.place(p, 0, at()),
            lambda: c.place(p, FIND),
            lambda: c("part_above", p, None, C.c_double(1)),
        ):
            with self.assertRaises(ValueError):
                wrong()

        c.part([(0, 0), (1, 0)])

        with self.assertRaisesRegex(ValueError, "Part 1 has no usable outline"):
            c.run()


def star(rng, n, r):
    return [
        (
            r * rng.uniform(0.4, 1) * math.cos(2 * math.pi * k / n),
            r * rng.uniform(0.4, 1) * math.sin(2 * math.pi * k / n),
        )
        for k in range(n)
    ]


class Random(unittest.TestCase):
    def test_against_shapely(self):
        """Pairs that are too near, and copies over the edge, are exactly those that Shapely finds; at any size and place of the drawing."""
        rng, count = random.Random(5), [0, 0, 0]

        for n in range(60 if QUICK else 600):
            size, far = 10 ** rng.uniform(-2, 3), rng.choice([0, 0, 1e4])
            kerf, where = size * rng.choice([0.02, 0.1, 0.3]), []
            c = Check(kerf)
            sheet = affinity.translate(box(0, 0, 8 * size, 8 * size), far * size, 0)
            c.sheet(list(sheet.exterior.coords)[:-1])

            for _ in range(8):
                shape = [star(rng, rng.randint(3, 12), size)]

                if not Polygon(shape[0]).is_valid:
                    continue

                m = at(
                    far * size + rng.uniform(0.7, 7.3) * size,
                    rng.uniform(0.7, 7.3) * size,
                    rng.uniform(0, 360),
                    rng.random() < 0.5,
                )
                c.place(c.part(*shape), 0, m)
                where.append(Polygon(put(shape, m)[0]))

            found = c.run()
            near = {(f.part, f.other_part): f for f in found if f.kind == NEAR}
            over = {f.part: f for f in found if f.kind == SHEET}

            for i, a in enumerate(where):
                out = max(
                    (
                        sheet.exterior.distance(p)
                        for p in map(real.Point, a.exterior.coords)
                        if not sheet.covers(p)
                    ),
                    default=0.0,
                )

                if out > 0.001 * size:
                    count[0] += 1
                    self.assertAlmostEqual(over[i].amount / size, out / size, 3)
                elif out == 0:
                    self.assertNotIn(i, over)

                for j in range(i + 1, len(where)):
                    b, gap = where[j], a.distance(where[j])
                    deep = 0.0 if gap else a.intersection(b).buffer(-0.001 * size).area

                    if deep > 0:
                        count[1] += 1
                        self.assertLess(near[i, j].amount, 0)
                    elif 0 < gap < 0.985 * kerf:
                        count[2] += 1
                        self.assertAlmostEqual(near[i, j].amount / size, gap / size, 3)
                        self.assertLess(
                            real.Point(near[i, j].x, near[i, j].y).distance(a), gap + 1e-3 * size
                        )
                    elif gap > 0.995 * kerf:
                        self.assertNotIn((i, j), near)

        print(
            f"  random nests: {count[0]} copies over the edge, {count[1]} overlaps, {count[2]} gaps below the kerf",
            flush=True,
        )
        self.assertTrue(all(count))


class RealPlates(unittest.TestCase):
    """Research: IBOIS, EPFL"""

    def layout(self, name, layout):
        parts, thickness, d, size = real.placed(name, layout)
        c = Check(d)

        for _ in range(1 + max(s for s, _ in parts)):
            c.sheet(square(*size))

        for s, p in parts:
            c.place(c.part(*p.low, above=p.high, thickness=thickness, name=str(p.name)), s, at())

        return parts, thickness, d, size, c

    def test_annen_and_folding(self):
        """Nested with only the tool as the gap, and with the room of tool_room. What Check says about neighbours is what the simulation cuts."""

        for name, layout in (
            ("annen", "gap = tool"),
            ("annen", "room from the core"),
            ("folding", "gap = tool"),
            ("folding", "room from the way"),
        ):
            job = real.json.loads(
                (real.VALIDATION / "cut_layouts.json").read_text(encoding="utf-8")
            )[name]

            if layout not in job:
                continue

            parts, thickness, d, size, c = self.layout(name, layout)
            found = c.run()
            kinds = [f.kind for f in found]
            said = {(f.part, f.other_part): f.amount for f in found if f.kind == SLANT}
            print(
                f"  {name}, {layout}: "
                + ", ".join(f"{kinds.count(k)} x {k}" for k in sorted(set(kinds))),
                flush=True,
            )
            self.assertNotIn(LEFT_OUT, kinds)
            self.assertNotIn(SHEET, kinds)
            self.assertEqual(
                len({f.part for f in found if f.kind == REACH}), 0 if name == "annen" else 18
            )

            for f in found:
                if f.kind == REACH and "another cut" in f.text:
                    self.assertNotIn("or less", f.text)

            if layout != "gap = tool":
                self.assertEqual(said, {})
                self.assertNotIn(NEAR, kinds)
            else:
                self.assertTrue(said)

            if QUICK and name == "annen":
                continue

            way = real.ways([(p.low, p.high, thickness) for _, p in parts], d)
            cut = {}

            for s in sorted({s for s, _ in parts}):
                here = [(k, p, w) for k, ((t, p), w) in enumerate(zip(parts, way)) if t == s]

                for k, p, _ in here:
                    p.name = k

                r = simulate(
                    box(0, 0, *size),
                    thickness,
                    [p for _, p, _ in here],
                    [m for _, p, w in here for m in w.as_moves(p.name)],
                    Tool(d),
                    table=2 * d,
                    heights=(0.0, 0.25, 0.5, 0.75, 1.0),
                )

                for f in r.of("neighbour"):
                    cut[f.other, f.part] = max(cut.get((f.other, f.part), 0), f.value)

            for pair in set(said) | set(
                cut
            ):  # the simulation is silent below 0.05 and looks at five heights only
                self.assertLess(
                    abs(said.get(pair, 0) - cut.get(pair, 0)),
                    0.03 * d if pair in cut and pair in said else 0.07,
                    (pair, said.get(pair), cut.get(pair)),
                )

            print(
                f"    the simulation damages {len(cut)} pairs, Check names {len(said)}", flush=True
            )

    def test_vidy(self):
        c = Check(16.0)
        parts = real.vidy()
        c.sheet(square(20000, 40000))

        for i, p in enumerate(parts):
            y = 3000.0 * i
            c.place(
                c.part(*p.low, above=p.high, thickness=45.0, name=str(p.name)),
                0,
                at(5000, 2000 + y),
            )

        found = c.run()
        self.assertEqual(
            {parts[f.part].name for f in found if f.kind == REACH}, {1, 17, 20, 22, 27, 30, 39}
        )
        self.assertTrue(
            all("a smaller tool does not help" in f.text for f in found if f.kind == REACH)
        )
        self.assertEqual({f.kind for f in found} - {REACH, CORNER}, set())

        for f in found[:3]:
            print("   ", f.text)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--quick"]
    load(args[0])
    real.RUN = (
        args[1]
        if len(args) > 1
        else str(
            Path(args[0]).parent / ("tool_path_run" + (".exe" if sys.platform == "win32" else ""))
        )
    )
    unittest.main(argv=sys.argv[:1])
