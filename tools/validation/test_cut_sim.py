"""Tests of cut_sim: cuts whose result is known by hand, paths with one fault each, points tested one by one, and real plates.

<venv>/bin/python tools/validation/test_cut_sim.py [--quick]       # needs numpy, shapely
"""

import json
import math
import random
import sys
import unittest
from pathlib import Path

import numpy as np
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.geometry import box

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from cut_sim import Move  # noqa: E402
from cut_sim import Part  # noqa: E402
from cut_sim import Tool  # noqa: E402
from cut_sim import simulate  # noqa: E402
from cut_sim import sweep  # noqa: E402
from cut_sim import tool_section  # noqa: E402
from tool_room import beyond  # noqa: E402
from tool_room import footprint  # noqa: E402
from tool_room import leaning  # noqa: E402
from tool_room import room  # noqa: E402
from tool_room import swept  # noqa: E402

PLATES = HERE.parents[1] / "examples" / "downloads" / "_data"
UP = (0.0, 0.0, 1.0)
QUICK = "--quick" in sys.argv


def ring(x, y, w, h):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


def along(line, z=0.0, tabs=(), diameter=0.0):
    """A closed way at the depth z. tabs: (distance along it, height, width): there the tool is lifted, wider by its own diameter."""
    p = np.array(line.coords)[:, :2]
    at = [0.0]

    for a, b in zip(p, p[1:]):
        at.append(at[-1] + math.dist(a, b))

    marks = [(s, *q, z) for s, q in zip(at, p)]

    for s, high, wide in tabs:
        a, b = s - (wide + diameter) / 2, s + (wide + diameter) / 2
        marks = [m for m in marks if not a <= m[0] <= b]
        A, B = line.interpolate(a), line.interpolate(b)
        marks += [
            (a, A.x, A.y, z),
            (a + 1e-9, A.x, A.y, high),
            (b - 1e-9, B.x, B.y, high),
            (b, B.x, B.y, z),
        ]

    return np.array([m[1:] for m in sorted(marks)])


def around(outline, diameter, **more):
    """The way of an upright tool outside an outline."""
    return along(
        Polygon(outline).buffer(diameter / 2, join_style=2).exterior, diameter=diameter, **more
    )


class ToolBody(unittest.TestCase):
    def test_upright(self):
        s = Polygon(tool_section(np.array([5.0, 6, 0]), np.array(UP), 3, 4))
        self.assertAlmostEqual(s.area, 16 * math.pi, delta=0.1)
        self.assertIsNone(tool_section(np.array([5.0, 6, 0]), np.array(UP), -0.1, 4))

    def test_leaning_cut_is_wider(self):
        """A cylinder of 10 that leans by 60 degrees to the side takes a strip of 10 / cos 60 = 20."""
        a = np.array([math.sin(math.pi / 3), 0, math.cos(math.pi / 3)])
        P = np.array([[0.0, 0, -50], [0, 100, -50]])
        g = sweep(P, [a, a], 0, 5)[0]
        self.assertAlmostEqual(g.bounds[2] - g.bounds[0], 20, places=6)
        self.assertAlmostEqual(
            (g.bounds[0] + g.bounds[2]) / 2, 50 * math.tan(math.pi / 3), places=6
        )

    def test_points_one_by_one(self):
        """The slices against the definition of a cylinder, on random tools and points."""
        rng = random.Random(3)
        wrong = tried = 0

        for _ in range(300):
            lean, turn, r = rng.uniform(0, 1.2), rng.uniform(0, 6.28), rng.uniform(1, 6)
            a = np.array(
                [math.sin(lean) * math.cos(turn), math.sin(lean) * math.sin(turn), math.cos(lean)]
            )
            p = np.array([rng.uniform(-5, 5) for _ in range(3)])
            begin, end = rng.choice([(0, 40), (0, 6), (4, 9)])
            z = rng.uniform(-6, 12)
            s = tool_section(p, a, z, r, begin, end)
            g = Polygon() if s is None or len(s) < 3 else Polygon(s).convex_hull

            for _ in range(40):
                x = (
                    np.array([rng.uniform(-25, 25), rng.uniform(-25, 25), z])
                    if s is None or rng.random() < 0.3
                    else np.array(
                        [*(s[rng.randrange(len(s))] + [rng.uniform(-2, 2), rng.uniform(-2, 2)]), z]
                    )
                )
                t = float((x - p) @ a)
                off = float(np.linalg.norm(x - p - t * a))

                if min(abs(off - r), abs(t - begin), abs(t - end)) < 0.02:
                    continue  # on the surface; the ellipse has 64 corners

                tried += 1
                wrong += (off < r and begin < t < end) != g.contains(Point(x[:2]))

        self.assertGreater(tried, 5000)
        self.assertEqual(wrong, 0)


class KnownCuts(unittest.TestCase):
    """Two squares of 100 on a sheet of 260 x 140, 10 thick, tool 10."""

    def setUp(self):
        self.sheet, self.tool = box(0, 0, 260, 140), Tool(10)
        self.a, self.b = Part("a", [ring(20, 20, 100, 100)]), Part("b", [ring(135, 20, 100, 100)])

    def run_(self, moves, parts=None, **more):
        return simulate(
            self.sheet, 10, parts or [self.a, self.b], moves, more.pop("tool", self.tool), **more
        )

    def test_good_with_tabs(self):
        tabs = [(s, 3, 6) for s in (55, 275)]
        moves = [Move(around(p.low[0], 10, tabs=tabs), p.name) for p in (self.a, self.b)]
        spots = []

        for p, m in zip((self.a, self.b), moves):
            line = Polygon(p.low[0]).buffer(5, join_style=2).exterior
            spots += [(p.name, *line.interpolate(s).coords[0], h, w) for s, h, w in tabs]

        r = self.run_(moves, tabs=spots)
        self.assertEqual(r.codes(), [], list(map(str, r.findings)))
        self.assertEqual(r.free, {})
        r = self.run_(moves[:1], [self.a])
        self.assertAlmostEqual(
            r.rest[0].area - r.rest[-1].area, 2 * (16 * 10 - 25 * math.pi), delta=0.5
        )  # two tabs with round ends

    def test_without_tabs_parts_come_free(self):
        r = self.run_([Move(around(p.low[0], 10), p.name) for p in (self.a, self.b)])
        self.assertEqual(set(r.free), {"a", "b"})
        self.assertGreater(r.free["a"][1], 0.99)
        self.assertEqual(r.codes(), [])  # free at the very end: the tool does not go on beside it

    def test_goes_on_beside_a_free_part(self):
        way = around(self.a.low[0], 10)
        r = self.run_([Move(way, "a"), Move(way[:2], "a")], [self.a])
        self.assertEqual(r.codes(), ["loose"])
        self.assertAlmostEqual(r.of("loose")[0].value, 110, delta=1.5)
        self.assertEqual(
            self.run_([Move(way, "a"), Move(way[:2], "a")], [self.a], held=5000).codes(), []
        )  # vacuum holds it

    def test_neighbour(self):
        """The gap is 15; a second square 6 away from the first is cut by 4."""
        c = Part("c", [ring(126, 20, 100, 100)])
        r = self.run_([Move(around(self.a.low[0], 10), "a")], [self.a, c])
        self.assertEqual(r.codes(), ["joined", "neighbour"])
        self.assertAlmostEqual(r.of("neighbour")[0].value, 4, places=2)
        self.assertEqual((r.of("neighbour")[0].part, r.of("neighbour")[0].other), ("c", "a"))

    def test_own_part(self):
        r = self.run_(
            [Move(along(Polygon(self.a.low[0]).buffer(3, join_style=2).exterior), "a")], [self.a]
        )
        self.assertAlmostEqual(r.of("own")[0].value, 2, places=2)

    def test_not_cut_through(self):
        r = self.run_([Move(around(self.a.low[0], 10, z=1.0), "a")], [self.a])
        self.assertEqual(r.codes(), ["joined"])
        self.assertEqual(r.free, {})

    def test_open_path(self):
        self.assertEqual(
            self.run_([Move(around(self.a.low[0], 10)[:-1], "a")], [self.a]).codes(), ["joined"]
        )

    def test_material_stays(self):
        r = self.run_([Move(around(ring(16, 20, 104, 100), 10), "a")], [self.a])
        self.assertEqual(r.codes(), ["left"])
        self.assertAlmostEqual(r.of("left")[0].value, 4, places=3)

    def test_round_inner_corner(self):
        """A round tool leaves (1 - 1 / sqrt 2) r = 1.46 in a right inner corner: allowed by default, reported when less may stay."""
        ell = [[20, 20], [120, 20], [120, 60], [60, 60], [60, 120], [20, 120]]
        way = along(Polygon(ell).buffer(5, join_style=2).exterior)
        self.assertEqual(self.run_([Move(way, "e")], [Part("e", [ell])]).codes(), [])
        r = self.run_([Move(way, "e")], [Part("e", [ell])], left=1)
        self.assertAlmostEqual(r.of("left")[0].value, (1 - math.sqrt(0.5)) * 5, delta=0.02)

    def test_edge_table_length_holder(self):
        way = around(ring(3, 20, 100, 100), 10)
        self.assertAlmostEqual(self.run_([Move(way)], [self.b]).of("outside")[0].value, 7, places=2)
        self.assertEqual(self.run_([Move(way)], [self.b], over=8).of("outside"), [])
        good = around(self.a.low[0], 10, z=-0.5)
        self.assertAlmostEqual(self.run_([Move(good, "a")], [self.a]).of("table")[0].value, 0.5)
        self.assertEqual(self.run_([Move(good, "a")], [self.a], table=0.5).codes(), [])
        good = around(self.a.low[0], 10)
        self.assertAlmostEqual(
            self.run_([Move(good, "a")], [self.a], tool=Tool(10, cutting=8)).of("short")[0].value, 2
        )
        self.assertEqual(
            self.run_([Move(good, "a")], [self.a], tool=Tool(10, 12, 12, 40)).codes(), []
        )
        self.assertIn(
            "holder", self.run_([Move(good, "a")], [self.a], tool=Tool(10, 12, 9, 40)).codes()
        )

    def test_holder_of_a_leaning_tool(self):
        """Leaning by 45 degrees, the lower side of a holder of 40 with 30 free is at 30 cos 45 - 20 sin 45 = 7.1: below the top at 10."""
        a = (math.sin(math.pi / 4), 0, math.cos(math.pi / 4))
        way = [[60, 40, 0], [60, 100, 0]]
        self.assertIn(
            "holder", self.run_([Move(way, None, a)], [self.b], tool=Tool(10, 60, 30, 40)).codes()
        )
        self.assertNotIn(
            "holder", self.run_([Move(way, None, a)], [self.b], tool=Tool(10, 60, 36, 40)).codes()
        )

    def test_rapid(self):
        self.assertEqual(
            self.run_([Move([[10, 10, 11], [200, 100, 11]], rapid=True)], [self.a]).of("rapid"), []
        )
        self.assertEqual(
            len(self.run_([Move([[10, 10, 8], [200, 100, 8]], rapid=True)], [self.a]).of("rapid")),
            1,
        )

    def test_scrap(self):
        """A window of 40 cut along its outline leaves a loose core of 20."""
        w = Part("a", [ring(20, 20, 100, 100), ring(50, 50, 40, 40)])
        r = self.run_([Move(along(box(55, 55, 85, 85).exterior), "a")], [w])
        self.assertAlmostEqual(r.of("scrap")[0].value, 20, places=2)

    def test_tab_cut_by_the_neighbour(self):
        near = Part("b", [ring(130, 20, 100, 100)])
        line = Polygon(self.a.low[0]).buffer(5, join_style=2).exterior
        s = line.project(Point(125, 70))
        moves = [
            Move(around(self.a.low[0], 10, tabs=[(s, 3, 6)]), "a"),
            Move(around(near.low[0], 10), "b"),
        ]
        tab = [("a", 125, 70, 3, 6)]
        self.assertEqual(self.run_(moves[:1], [self.a], tabs=tab).of("tab"), [])
        r = self.run_(moves, [self.a, near], tabs=tab)
        self.assertEqual(r.of("tab")[0].value, 0)
        self.assertIn("a", r.free)

    def test_slanted_edge(self):
        """The upper side is 10 smaller on the right, 45 degrees. Upright, a wedge of 10 stays; leaning, nothing. And the strip is 14.1 wide."""
        p = Part("a", [ring(20, 20, 100, 100)], [ring(20, 20, 90, 100)])
        r = self.run_([Move(around(p.low[0], 10), "a")], [p])
        self.assertAlmostEqual(r.of("left")[0].value, 10, delta=0.3)
        c = math.sqrt(0.5)
        x = 120 + 5 / c  # half the strip beside the lower edge; the axis goes up and to the left
        three = [[120, 15, 0], [15, 15, 0], [15, 125, 0], [120, 125, 0]]
        slant = Move([[x + 10, 10, -10], [x + 10, 130, -10]], "a", (-c, 0, c))
        r = self.run_([Move(three, "a"), slant], [p], table=20)
        self.assertEqual(r.codes(), [], list(map(str, r.findings)))
        c2 = Part("c", [ring(120 + 14.142 + 0.2, 20, 60, 100)])
        self.assertEqual(
            self.run_([Move(three, "a"), slant], [p, c2], table=20).of("neighbour"), []
        )
        c2 = Part("c", [ring(120 + 14.142 - 1, 20, 60, 100)])
        self.assertAlmostEqual(
            self.run_([Move(three, "a"), slant], [p, c2], table=20).of("neighbour")[0].value,
            1,
            delta=0.25,
        )


def read(name):
    """The plates of the example: number -> (rings below, rings above) in the model."""
    out, lines = {}, iter((PLATES / (name + ".txt")).read_text(encoding="utf-8").splitlines())

    for line in lines:
        words = line.split()

        if words[0] == "plate":
            low, high = out.setdefault(int(words[1]), ([], []))
        elif words[0] == "ring":
            rows = np.array([next(lines).split() for _ in range(int(words[1]))], float)
            low.append(rows[:, :3])
            high.append(rows[:, 3:])

    return out


class RealPlates(unittest.TestCase):
    """Annen (16 plates, 40 thick, tool 16) and a folding (20 plates, 6 thick, tool 3). Research: IBOIS, EPFL."""

    def cut(self, name, layout):
        job = json.loads((HERE / "cut_layouts.json").read_text(encoding="utf-8"))[name]
        plates, T, d = read(name), job["thickness"], job["tool"]
        pairs, worst, own, out, short, edges = set(), 0.0, 0.0, 0.0, 0, 0
        part_of, joined = set(), set()

        for sheet in (0, 1):
            parts = []

            for p in (p for p in job[layout] if p["sheet"] == sheet):
                m = np.array(p["move"])
                low, high = (
                    [q @ m[:, :3].T + m[:, 3] for q in side] for side in plates[p["plate"]]
                )
                below = max(
                    abs(q[:, 2] - z).max() for side, z in ((low, 0), (high, T)) for q in side
                )
                self.assertLess(below, 0.01)  # the plate lies flat on the sheet
                parts.append(Part(p["plate"], low, high))

            ways = [leaning(p, T, d) for p in parts]
            moves = [m for w, _ in ways for m in w]
            edges += sum(len(s) for _, s in ways)
            part_of |= {p.name for p, (_, s) in zip(parts, ways) if min(s) < 0.5}
            short += sum(x < 0.5 for _, s in ways for x in s)
            r = simulate(
                box(0, 0, *job["sheet"]),
                T,
                parts,
                moves,
                Tool(d),
                table=2 * d,
                heights=(0.02, 0.5, 0.98),
            )
            pairs |= {frozenset((f.part, f.other)) for f in r.of("neighbour")}
            worst = max([worst] + [f.value for f in r.of("neighbour")])
            own = max([own] + [f.value for f in r.of("own")])
            joined |= {f.part for f in r.of("joined")}
            out = max([out] + [f.value for f in r.of("outside")])

        print(
            f"  {name}, {layout}: {len(pairs)} pairs damaged, up to {worst:.1f}; own part {own:.2f}; {out:.2f} beyond the sheet; "
            f"{short} of {edges} edges that the tool follows less than half, {len(joined)} plates stay joined",
            flush=True,
        )
        self.assertLessEqual(joined, part_of)  # nothing else holds a plate
        self.out = out

        return pairs, worst, own, joined

    @unittest.skipIf(QUICK, "about a minute each")
    def test_gap_as_wide_as_the_tool_is_too_small(self):
        for name in ("annen", "folding"):
            pairs, worst, own, joined = self.cut(name, "gap = tool")
            self.assertGreater(len(pairs), 3)
            self.assertLess(own, 0.1)

    def test_room_from_the_way_of_the_tool(self):
        """Nested with the outlines of tool_room, spacing and margin 16: all 16 plates on two sheets, nothing is damaged, every plate separates."""
        pairs, worst, own, joined = self.cut("annen", "room from the way")
        self.assertEqual(pairs, set())
        self.assertLess(self.out, 0.02)
        self.assertLess(own, 0.1)
        self.assertEqual(joined, set())

    @unittest.skipIf(QUICK, "about a minute")
    def test_room_square_to_the_edges_is_not_enough(self):
        """This layout was made for a tool that leans only square to each edge. The real way turns along the edges to the corner lines and
        damages one pair, also when single points are tested without slices."""
        pairs, worst, own, joined = self.cut("annen", "room per edge")
        self.assertEqual(pairs, {frozenset((11, 12))})
        self.assertAlmostEqual(worst, 0.7, delta=0.15)

    def test_outline_with_room(self):
        """The part lies in its outline, the way of the tool within the diameter of it; edges that need no more room stay as they are."""

        for name, d, thickness, numbers in (("annen", 16, 40, (4, 9)), ("folding", 3, 6, (4,))):
            plates = read(name)
            job = {
                p["plate"]: np.array(p["move"])
                for p in json.loads((HERE / "cut_layouts.json").read_text())[name]["gap = tool"]
            }

            for n in numbers:
                part = Part(
                    n, *([(q @ job[n][:, :3].T + job[n][:, 3]) for q in side] for side in plates[n])
                )
                flat = footprint(part)
                way = swept(leaning(part, thickness, d)[0], thickness, d / 2)
                outline = room(flat, way, d)
                self.assertTrue(outline.buffer(1e-6).contains(flat))
                self.assertLessEqual(beyond(way, outline, d), 0.02)
                self.assertLess(outline.area / flat.area, 1.03)

                if n == 9:
                    self.assertTrue(outline.equals(flat))  # its outside edges are upright

    @unittest.skipIf(QUICK, "about a minute")
    def test_pointed_corners_are_said(self):
        """The corners of the folding shrink almost to a point on one side. No round tool follows them, the plates stay joined there."""
        pairs, worst, own, joined = self.cut("folding", "room per edge")
        self.assertEqual(pairs, set())
        self.assertLess(own, 0.1)
        self.assertEqual(len(joined), 18)


if __name__ == "__main__":
    unittest.main(argv=[a for a in sys.argv if a != "--quick"])
