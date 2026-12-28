"""The way of a round tool around plates (tool_path.h): cases known by hand, random plates tested point by point, and real plates
against an independent prototype (tools/validation/tool_room.py) and in the cutting simulation.

    python src/cpp/core/tests/tool_path_test.py TOOL_PATH_RUN NFP_NEST [--quick]        # needs numpy, shapely
"""

import ctypes
import json
import math
import subprocess
import sys
import unittest
from pathlib import Path

import numpy as np
from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import unary_union

ROOT = Path(__file__).resolve().parents[4]
VALIDATION = ROOT / "tools" / "validation"
sys.path.insert(0, str(VALIDATION))
from cut_sim import Move  # noqa: E402
from cut_sim import Part  # noqa: E402
from cut_sim import Tool  # noqa: E402
from cut_sim import simulate  # noqa: E402
from cut_sim import tool_section  # noqa: E402
from tool_room import beyond  # noqa: E402
from tool_room import footprint  # noqa: E402
from tool_room import leaning  # noqa: E402
from tool_room import swept  # noqa: E402

RUN, NFP, QUICK = "", "", "--quick" in sys.argv
EDGE, CORNER, LINK = range(3)
ROUND, MISSED, NOT_ROUND, TWIST = range(4)


class Way:
    """moves: (kind, ring, edge, from, to, joined, poses n x 6). gaps: (kind, ring, edge, edges, x, y, size).
    holds: (ring, edge, reason, by ring, by edge, from, to, x, y, size, fits). room: [(ring, points)]. most: beyond one diameter."""

    def __init__(self, moves, area, gaps, holds=(), room=(), most=0.0):
        self.room, self.most = room, most
        self.moves, self.gaps, self.holds = moves, gaps, holds
        self.area = Polygon()

        for r in area:  # outlines and holes in each other
            self.area = self.area.symmetric_difference(Polygon(r))

    def of(self, kind):
        return [g for g in self.gaps if g[0] == kind]

    def share(self, ring, edge):
        return sum(abs(m[4] - m[3]) for m in self.moves if m[:3] == (EDGE, ring, edge))

    def as_moves(self, part=None):
        return [Move(m[6][:, :3], part, m[6][:, 3:]) for m in self.moves]


def ways(plates, d, through=0.1, tolerance=0.0):
    """plates: [(rings below, rings above, thickness)]"""
    text = []

    for low, high, thickness in plates:
        text.append(f"{thickness!r} {d!r} {through!r} {tolerance!r} {len(low)}")

        for a, b in zip(low, high):
            text.append(str(len(a)))
            text += [" ".join(repr(float(v)) for v in (*p[:2], *q[:2])) for p, q in zip(a, b)]

    p = subprocess.run(
        [RUN], input="\n".join(text) + "\n", capture_output=True, text=True, check=True
    )
    lines, out = iter(p.stdout.splitlines()), []

    for line in lines:
        w = line.split()

        if w[0] == "error":
            out.append(line[6:])
            continue

        moves, area, gaps = [], [], []

        for _ in range(int(w[2])):
            kind, ring, edge, a, b, joined, n = next(lines).split()
            poses = np.array([next(lines).split() for _ in range(int(n))], float)
            moves.append(
                (int(kind), int(ring), int(edge), float(a), float(b), joined == "1", poses)
            )

        for _ in range(int(w[3])):
            area.append(np.array([next(lines).split() for _ in range(int(next(lines)))], float))

        for _ in range(int(w[4])):
            g = next(lines).split()
            gaps.append((*map(int, g[:4]), *map(float, g[4:])))

        holds = [
            (*map(int, h[:5]), *map(float, h[5:]))
            for h in (next(lines).split() for _ in range(int(w[5])))
        ]
        r, room = next(lines).split(), []

        for _ in range(int(r[2])):
            k, n = map(int, next(lines).split())
            room.append((k, np.array([next(lines).split() for _ in range(n)], float)))

        out.append(Way(moves, area, gaps, holds, room, float(r[3])))
        out[-1].seconds = float(w[1]), float(r[1])

    return out


def way(low, high=None, thickness=20.0, d=10.0, **more):
    return ways([(low, high or low, thickness)], d, **more)[0]


def rectangle(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def circle(r, n, x=0.0, y=0.0):
    return [
        (x + r * math.cos(2 * math.pi * k / n), y + r * math.sin(2 * math.pi * k / n))
        for k in range(n)
    ]


def deepest(way, low, high, thickness, d, heights=(0.0, 0.13, 0.5, 0.77, 1.0)):
    """How far the tool enters the part, at right angles to its axis: every pose and places between them, no slices."""
    worst = 0.0
    part = Part(0, low, high)

    for f in heights:
        body = part.section(f)
        edge = body.boundary

        for m in way.as_moves():
            P, A = m.poses(math.radians(0.7))

            if len(P) > 1:
                P, A = np.vstack([P, (P[1:] + P[:-1]) / 2]), np.vstack([A, (A[1:] + A[:-1]) / 2])

            for p, a in zip(P, A):
                a = a / np.linalg.norm(a)
                hit = Polygon(tool_section(p, a, f * thickness, d / 2)).intersection(body)

                if hit.area > 1e-9:
                    worst = max(
                        worst,
                        max(
                            edge.distance(Point(q))
                            for g in getattr(hit, "geoms", [hit])
                            if g.geom_type == "Polygon"
                            for q in g.exterior.segmentize(d / 40).coords
                        )
                        * a[2],
                    )

    return worst


class ByHand(unittest.TestCase):
    def test_rectangle(self):
        w = way([rectangle(100, 60)])
        self.assertEqual([m[0] for m in w.moves], [EDGE, CORNER] * 4)
        self.assertTrue(all(m[5] for m in w.moves))
        self.assertEqual(w.gaps, [])
        self.assertAlmostEqual(w.area.area, 320 * 10 + math.pi * 100, delta=0.05 * 340)
        self.assertTrue(
            w.area.buffer(1e-6).contains(
                box(0, 0, 100, 60)
                .buffer(10, quad_segs=32)
                .difference(box(0, 0, 100, 60).buffer(1e-3))
            )
        )

        for m in w.moves:  # upright, 5 beside the part, the end 0.1 below the sheet
            self.assertLess(np.abs(m[6][:, 3:] - (0, 0, 1)).max(), 1e-12)
            self.assertLess(np.abs(m[6][:, 2] + 0.1).max(), 1e-12)
            self.assertLess(
                max(abs(box(0, 0, 100, 60).distance(Point(p[:2])) - 5) for p in m[6]), 1e-9
            )

    def test_part_on_the_left(self):
        for ring in (rectangle(100, 60), rectangle(100, 60)[::-1]):
            hole = rectangle(30, 30, 20, 15)

            for h in (hole, hole[::-1]):
                w = way([ring, h])
                self.assertEqual([m[1] for m in w.moves], [1] * 4 + [0] * 8)  # the opening first

                for k, sense in ((0, 1), (1, -1)):
                    p = np.vstack([m[6][:, :2] for m in w.moves if m[1] == k])
                    turn = np.sum(p[:, 0] * np.roll(p[:, 1], -1) - np.roll(p[:, 0], -1) * p[:, 1])
                    self.assertEqual(np.sign(turn), sense)

    def test_inner_corner_stays_round(self):
        w = way([[(0, 0), (100, 0), (100, 40), (40, 40), (40, 100), (0, 100)]])
        self.assertEqual([g[:2] for g in w.gaps], [(ROUND, 0)])
        self.assertAlmostEqual(w.gaps[0][6], (math.sqrt(2) - 1) * 5, delta=0.02)
        self.assertEqual(w.gaps[0][4:6], (40, 40))
        self.assertTrue(all(m[5] for m in w.moves))
        self.assertAlmostEqual(w.share(0, 2), 1 - 5 / 60, delta=1e-3)

    def test_slot_as_wide_as_the_tool(self):
        w = way([rectangle(200, 60), rectangle(80, 10, 50, 25)])
        self.assertAlmostEqual(w.share(1, 0), 1 - 10 / 80, delta=1e-3)
        self.assertEqual(w.of(MISSED), [])
        narrow = way([rectangle(200, 60), rectangle(80, 9.9, 50, 25)])
        self.assertEqual([m for m in narrow.moves if m[1] == 1], [])
        self.assertAlmostEqual(sum(g[6] for g in narrow.of(MISSED)), 2 * 89.9, delta=1e-6)

    def test_notch_too_narrow(self):
        """The tool goes over it, and what stays is said."""
        ring = [(0, 0), (100, 0), (100, 50), (54, 50), (54, 40), (46, 40), (46, 50), (0, 50)]
        w = way([ring])
        self.assertTrue(w.gaps)
        self.assertGreater(max(g[6] for g in w.gaps), 7.9)
        self.assertLess(deepest(w, [np.array(ring, float)], [np.array(ring, float)], 20, 10), 0.025)

    def test_round_opening(self):
        w = way([rectangle(100, 100), circle(20, 72, 50, 50)])
        self.assertEqual(w.of(MISSED) + w.of(NOT_ROUND), [])
        self.assertTrue(all(m[5] for m in w.moves))
        small = way([rectangle(100, 100), circle(4, 24, 50, 50)])
        self.assertEqual([m for m in small.moves if m[1] == 1], [])
        self.assertEqual(len(small.of(MISSED)), 24)

    def test_slanted(self):
        """45 degrees, 10 narrower above on the right: there the tool is 14.14 wide on every height, measured from the lower edge."""
        w = way([rectangle(100, 60)], [rectangle(90, 60)], thickness=10.0)
        right = next(m for m in w.moves if m[:3] == (EDGE, 0, 1))
        self.assertLess(np.abs(right[6][:, 3:] - (-math.sqrt(0.5), 0, math.sqrt(0.5))).max(), 1e-12)
        self.assertAlmostEqual(w.area.bounds[2], 100 + 10 * math.sqrt(2), delta=0.05)
        self.assertAlmostEqual(w.area.bounds[0], -10, delta=0.03)

    def test_twisted_edge(self):
        """The axis and the normal turn along it. The part stays whole, and a strong twist is said."""
        low = [(0, 0), (200, 0), (200, 100), (0, 100)]

        for high, said in (
            ([(0, 0), (200, 0), (205, 100), (0, 92)], False),
            ([(0, 0), (200, 0), (222, 100), (0, 60)], True),
        ):
            w = way([low], [high], thickness=40.0)
            self.assertAlmostEqual(w.share(0, 2), 1, delta=1e-9)
            self.assertLess(
                deepest(w, [np.array(low, float)], [np.array(high, float)], 40, 10), 0.03
            )
            self.assertEqual(bool(w.of(TWIST)), said)

    def test_same_way_however_it_is_given(self):
        low = [(0, 0), (120, 0), (120, 40), (70, 45), (60, 90), (0, 80)]
        high = [(5, 3), (112, 6), (125, 38), (66, 40), (62, 97), (-6, 74)]
        base = way([low], [high], thickness=30.0)

        def size(w, s=1.0):
            return (len(w.moves), len(w.gaps), round(w.area.area / s**2, 0))

        for k in (1, 3):
            self.assertEqual(
                size(way([low[k:] + low[:k]], [high[k:] + high[:k]], thickness=30.0)), size(base)
            )

        self.assertEqual(size(way([low[::-1]], [high[::-1]], thickness=30.0)), size(base))

        def small(r):
            return [(x / 1000, y / 1000) for x, y in r]

        metres = way([small(low)], [small(high)], thickness=0.03, d=0.01, through=0.0001)
        self.assertEqual(size(metres, 0.001), size(base))
        twice = [p for p in low for _ in (0, 1)], [p for p in high for _ in (0, 1)]
        self.assertEqual(size(way([twice[0]], [twice[1]], thickness=30.0)), size(base))

    def test_no_room_no_change(self):
        """Upright edges: the rings come back bit for bit, in their direction, with openings and in metres."""
        rng = np.random.default_rng(3)

        for scale in (1.0, 0.001):
            for turn in (1, -1):
                rings = [
                    [(x * scale + 1 / 3, y * scale - 1 / 7) for x, y in ring][::turn]
                    for ring in (
                        circle(90, 31),
                        rectangle(40, 30, -50, -20),
                        circle(20, 40, 30, 10),
                        rectangle(5, 5, 0, 50),
                    )
                ]
                rings[0] = [(x + rng.uniform(0, 0.3) * scale, y) for x, y in rings[0]]
                w = way(rings, thickness=20 * scale, d=10 * scale, through=0)
                self.assertEqual(w.most, 0)
                self.assertEqual(
                    [(k, [tuple(p) for p in q]) for k, q in w.room], list(enumerate(rings))
                )

    def test_room_of_a_slanted_edge(self):
        """45 degrees on the right: the tool is d sqrt 2 wide there. The other edges and the upright opening stay, the slanted one is filled."""
        a, b = rectangle(100.1, 60.3), [(0, 0), (90.1, 0), (90.1, 60.3), (0, 60.3)]
        hole, cone = (
            rectangle(20, 20, 10, 10),
            (rectangle(20, 20, 50, 10), rectangle(24, 20, 48, 10)),
        )
        w = way([a, cone[0], hole], [b, cone[1], hole], thickness=10.0)
        self.assertAlmostEqual(w.most, 10 * (math.sqrt(2) - 1), delta=0.02)
        self.assertEqual([k for k, _ in w.room], [0, 2])
        self.assertEqual([tuple(p) for p in w.room[1][1]], hole)
        ring = [tuple(p) for p in w.room[0][1]]
        i = ring.index((0, 60.3))
        self.assertEqual(ring[(i + 1) % len(ring)], (0, 0))
        self.assertAlmostEqual(max(p[0] for p in ring), 100.1 + 10 * (math.sqrt(2) - 1), delta=0.15)
        self.assertGreater(min(p[1] for p in ring), -2)

    def test_no_room_at_a_notch(self):
        """An upright tool that touches the plate has nothing further away than its diameter, also where it bridges a notch."""
        ring = [(0, 0), (100, 0), (100, 50), (54, 50), (54, 40), (46, 40), (46, 50), (0, 50)]
        w = way([ring])
        self.assertEqual(([tuple(p) for p in w.room[0][1]], w.most), (ring, 0))

    def test_way_that_is_open(self):
        """Which edge, why, and the largest tool that gets there."""
        self.assertEqual(way([rectangle(200, 60), rectangle(80, 12, 50, 25)]).holds, [])
        w = way([rectangle(200, 60), rectangle(80, 9.9, 50, 25)])
        holds = sorted(w.holds, key=lambda h: h[1])
        self.assertEqual([h[0:4] for h in holds], [(1, e, 1, 1) for e in range(4)])
        self.assertEqual((holds[0][4], holds[2][4]), (2, 0))

        for h, long in zip(holds, (80, 9.9, 80, 9.9)):
            self.assertAlmostEqual(h[9], long, delta=1e-9)
            self.assertAlmostEqual(h[10], 9.9, delta=0.01)

        # a step that runs to a point on the lower face
        low, high = (
            [(0, 0), (100, 0), (100, 50), (50.1, 50), (50, 50), (0, 50)],
            [(0, 0), (100, 0), (100, 50), (50.1, 50), (50.1, 38), (0, 38)],
        )
        w = way([low], [high])
        self.assertTrue(w.holds)
        self.assertEqual({h[0] for h in w.holds} | {h[2] for h in w.holds}, {0, 2})
        self.assertIn(3, [h[1] for h in w.holds])

    def test_not_possible(self):
        a = rectangle(10, 10)
        self.assertIn("three or more", ways([([a[:2]], [a[:2]], 5.0)], 3.0)[0])
        self.assertIn("same rings", ways([([], [], 5.0)], 3.0)[0])
        self.assertIn("above 0", ways([([a], [a], 0.0)], 3.0)[0])
        self.assertIn("tolerance", ways([([a], [a], 5.0)], 3.0, tolerance=1.0)[0])


class Random(unittest.TestCase):
    def room(self, w, low, high, d):
        """The tool stays within its diameter of the outline; upright edges where nothing grows are there as given."""
        outline, plate = Polygon(w.room[0][1]), footprint(Part(0, [low], [high]))
        self.assertTrue(outline.is_valid)
        self.assertLess(plate.buffer(-3e-3).difference(outline).area, 1e-9)
        real = unary_union(
            [
                Polygon(tool_section(p[:3], p[3:], z, d / 2))
                for m in w.moves
                for p in m[6]
                for z in w.heights
            ]
        )
        self.assertLess(real.difference(outline.buffer(d * 1.0011, quad_segs=90)).area, 1e-9)
        more, ring = outline.difference(plate), [tuple(p) for p in w.room[0][1]]

        for i in range(len(low)):
            a, b = tuple(low[i - 1]), tuple(low[i])

            if (
                a == tuple(high[i - 1])
                and b == tuple(high[i])
                and more.distance(LineString([a, b])) > 2e-3
            ):  # footprint is 1e-3 larger
                self.assertIn(abs(ring.index(a) - ring.index(b)), (1, len(ring) - 1))
                self.kept += 1

    def test_plates(self):
        """Star shapes with every edge leaning by itself: the tool never enters the part, and nothing of it lies outside the area."""
        rng = np.random.default_rng(5)
        cases, self.kept = [], 0

        while len(cases) < (12 if QUICK else 80):
            n = int(rng.integers(3, 14))
            turn = np.sort(rng.uniform(0, 2 * math.pi, n))
            c = np.column_stack([np.cos(turn), np.sin(turn)])
            low = c * rng.uniform(40, 120, n)[:, None]
            high = (
                low
                + rng.uniform(-18, 18, (n, 2))
                * np.repeat(rng.random(n // 2 + 1) < 0.6, 2)[:n, None]
            )  # some edges are upright

            if (
                min(np.diff(turn, append=turn[0] + 2 * math.pi)) < 0.15
                or max(np.diff(turn, append=turn[0] + 2 * math.pi)) > 3
            ):
                continue

            if all(Polygon((1 - f) * low + f * high).is_valid for f in np.linspace(0, 1, 9)):
                cases.append((low, high, float(rng.uniform(10, 40)), float(rng.choice([4, 8, 12]))))

        worst = 0.0

        for low, high, thickness, d in cases:
            w = ways([([low], [high], thickness)], d)[0]
            self.assertGreater(len(w.moves), 0)
            w.heights = [f * thickness for f in (0, 0.25, 0.5, 0.75, 1)]
            deep = deepest(w, [low], [high], thickness, d)
            worst = max(worst, deep / d)
            tools = [
                Polygon(tool_section(p[:3], p[3:], f * thickness, d / 2))
                for m in w.moves
                for p in m[6]
                for f in (0, 0.4, 1)
            ]
            self.assertLess(unary_union(tools).difference(w.area.buffer(1e-6)).area, 1e-6)
            self.room(w, low, high, d)

        print(
            f"  {len(cases)} random plates: the tool enters by {worst * 1000:.2f} thousandths of its diameter at most",
            flush=True,
        )
        self.assertLess(worst, 0.004)
        self.assertGreater(self.kept, 0)


def read(name):
    """Timber plates in the model: number -> (rings below, rings above) in the model."""
    out, lines = (
        {},
        iter(
            (Path(__file__).parent / (name + ".txt"))
            .read_text(encoding="utf-8")
            .splitlines()
        ),
    )

    for line in lines:
        words = line.split()

        if words[0] == "plate":
            low, high = out.setdefault(int(words[1]), ([], []))
        elif words[0] == "ring":
            rows = np.array([next(lines).split() for _ in range(int(words[1]))], float)
            low.append(rows[:, :3])
            high.append(rows[:, 3:])

    return out


def vidy():
    """Plates of the timber theatre, seen from above, thickness 45."""
    parts, lines = (
        [],
        iter((Path(__file__).parent / "vidy_plates.txt").read_text(encoding="utf-8").splitlines()),
    )

    for line in lines:
        words = line.split()

        if words[0] == "plate":
            parts.append(Part(int(words[1]), [], []))
        elif words[0] == "ring":
            rows = [[float(v) for v in next(lines).split()] for _ in range(int(words[1]))]
            parts[-1].low.append(np.array([p[:2] for p in rows]))
            parts[-1].high.append(np.array([p[-2:] for p in rows]))

    return parts


def placed(name, layout):
    """[(sheet, part as it lies there)], thickness, diameter, sheet size"""
    job = json.loads((VALIDATION / "cut_layouts.json").read_text(encoding="utf-8"))[name]
    plates, out = read(name), []

    for p in job[layout]:
        m = np.array(p["move"])
        out.append(
            (
                p["sheet"],
                Part(
                    p["plate"],
                    *(
                        [(q @ m[:, :3].T + m[:, 3])[:, :2] for q in side]
                        for side in plates[p["plate"]]
                    ),
                ),
            )
        )

    return out, float(job["thickness"]), float(job["tool"]), job["sheet"]


class CFunctions(unittest.TestCase):
    """on_tool_path_... in on_core_capi.h give what the C++ functions give."""

    def setUp(self):
        self.core = ctypes.CDLL(NFP)
        self.core.on_tool_path_create.restype = ctypes.c_void_p
        self.core.on_tool_path_error.restype = ctypes.c_char_p
        self.core.on_check_create.restype = ctypes.c_void_p

    def create(self, part, thickness, d):
        def flat(rings):
            xy = np.concatenate(rings).ravel()
            return (ctypes.c_double * len(xy))(*xy)

        sizes = (ctypes.c_int * len(part.low))(*map(len, part.low))
        self.rings = (len(sizes), sizes, flat(part.low), flat(part.high))
        numbers = [ctypes.c_double(v) for v in (thickness, d, 0.1, 0)]  # as ways()

        return ctypes.c_void_p(self.core.on_tool_path_create(*self.rings, *numbers))

    def test_path_and_room(self):
        parts, thickness, d, _ = placed("annen", "gap = tool")
        turn = np.array([[0.6, -0.8], [0.8, 0.6]])
        at = (ctypes.c_double * 7)(*turn.ravel(), 1000, -200, 3)

        for _, part in parts[:3] if QUICK else parts:
            want = ways([(part.low, part.high, thickness)], d)[0]
            path = self.create(part, thickness, d)
            self.assertEqual(self.core.on_tool_path_error(path), b"")
            counts = (ctypes.c_int * 4)()
            self.core.on_tool_path_counts(path, counts)
            moves, poses, rings, points = counts
            ring_of, joined, sizes = [(ctypes.c_int * moves)() for _ in range(3)]
            drawn, moved = [(ctypes.c_double * (6 * poses))() for _ in range(2)]
            self.core.on_tool_path_moves(path, None, ring_of, joined, sizes, drawn)
            self.core.on_tool_path_moves(path, at, None, None, None, moved)
            self.assertEqual(list(ring_of), [m[1] for m in want.moves])
            self.assertEqual(list(joined), [int(m[5]) for m in want.moves])
            self.assertEqual(list(sizes), [len(m[6]) for m in want.moves])
            drawn, moved = np.reshape(drawn, (-1, 6)), np.reshape(moved, (-1, 6))
            np.testing.assert_allclose(drawn, np.concatenate([m[6] for m in want.moves]))
            np.testing.assert_allclose(moved[:, :2], drawn[:, :2] @ turn.T + (1000, -200))
            np.testing.assert_allclose(moved[:, 2], drawn[:, 2] + 3)
            np.testing.assert_allclose(moved[:, 3:5], drawn[:, 3:5] @ turn.T, atol=1e-12)
            np.testing.assert_allclose(moved[:, 5], drawn[:, 5])
            room_sizes, xy = (ctypes.c_int * rings)(), (ctypes.c_double * (2 * points))()
            self.core.on_tool_path_room(path, room_sizes, xy)
            self.assertEqual(list(room_sizes), [len(r) for _, r in want.room])
            np.testing.assert_allclose(
                np.reshape(xy, (-1, 2)), np.concatenate([r for _, r in want.room])
            )
            self.core.on_tool_path_destroy(path)

    def test_wrong_input(self):
        part = placed("annen", "gap = tool")[0][0][1]
        path = self.create(part, 0, 16)
        self.assertNotEqual(self.core.on_tool_path_error(path), b"")
        self.assertLess(self.core.on_tool_path_counts(path, (ctypes.c_int * 4)()), 0)
        self.core.on_tool_path_destroy(path)

    def test_faces_in_the_check(self):
        """A part nested by its room is checked by its two faces."""
        parts, thickness, d, _ = placed("annen", "gap = tool")
        found = []

        for by_faces in (False, True):
            check = ctypes.c_void_p(
                self.core.on_check_create(ctypes.c_double(d), ctypes.c_double(0), 0)
            )
            same = (ctypes.c_double * 7)(1, 0, 0, 1, 0, 0, 0)

            for sheet, part in parts:
                if sheet:
                    continue

                path = self.create(part, thickness, d)
                count, sizes, low, high = self.rings
                t = ctypes.c_double(thickness)

                if by_faces:
                    square = (ctypes.c_double * 8)(0, 0, 1, 0, 1, 1, 0, 1)
                    n = self.core.on_check_add_part(check, 1, (ctypes.c_int * 1)(4), square, 1)
                    self.core.on_check_part_faces(check, n, count, sizes, low, high, t)
                else:
                    n = self.core.on_check_add_part(check, count, sizes, low, 1)
                    self.core.on_check_part_above(check, n, high, t)

                self.core.on_check_place(check, n, -1 - 1, same)
                self.core.on_tool_path_destroy(path)

            found.append(self.core.on_check_run(check))
            self.core.on_check_destroy(check)

        self.assertGreater(found[0], 0)
        self.assertEqual(*found)


class RealPlates(unittest.TestCase):
    """Annen, Vidy and a folding, Research: IBOIS, EPFL; and the panels of a plain cabinet."""

    def compare(self, name, parts, thickness, d, but=()):
        found = ways(
            [(p.low, p.high, thickness) for p in parts], d, tolerance=0.02
        )  # that of the prototype: it moves the ends in flat corners
        most, wide = 0.0, 0.0

        for part, w in zip(parts, found):
            outline = Polygon(w.room[0][1])
            self.assertTrue(outline.is_valid)
            moves, share = leaning(part, thickness, d)
            share = iter(share)

            for k in range(len(part.low))[::-1]:
                b, t = part.low[k], part.high[k]

                for i in range(len(b)):
                    j = (i + 1) % len(b)
                    long = max(math.dist(b[i], b[j]), math.dist(t[i], t[j]))

                    if long >= 0.01:
                        off = abs(next(share) - w.share(k, i)) * long
                        most = max(most, off if (part.name, k, i) not in but else 0)

            other = swept(moves, thickness, d / 2)
            self.assertLess(
                beyond(other, outline, d), 0.05
            )  # the room holds the way of the prototype too
            missing = other.difference(w.area)  # links and parts of corners are only in the new one
            lo, hi = 0.0, 1.0

            while hi - lo > 1e-3 and not missing.is_empty:
                m = (lo + hi) / 2
                lo, hi = (lo, m) if missing.buffer(-m / 2).is_empty else (m, hi)

            wide = max(wide, hi if not missing.is_empty else 0.0)

        print(
            f"  {name}: {len(parts)} plates, edges within {most:.3f} of the prototype, its area missing by {wide:.3f} at most",
            flush=True,
        )
        self.assertLess(most, 0.05)
        self.assertLess(wide, 0.05)

        return found

    def test_against_the_prototype(self):
        for name, number in (("annen", 16), ("folding", 20)):
            parts, thickness, d, _ = placed(name, "gap = tool")
            parts = [p for _, p in parts][:: 4 if QUICK else 1]
            found = self.compare(name, parts, thickness, d)
            # Annen: every edge but for round inner corners. Folding: 18 plates have pointed corners
            # that no round tool follows
            broken = sum(bool(w.of(MISSED)) for w in found)

            if not QUICK:
                self.assertEqual((len(parts), broken), (number, 0 if name == "annen" else 18))

    def test_vidy(self):
        """Two edges are twisted by 6 and 3 mm: the prototype cuts them in part. Where a step runs to a point on one face the way is open."""
        parts = [p for p in vidy() if not QUICK or p.name in (3, 28, 30)]
        found = self.compare("vidy", parts, 45.0, 16.0, ((28, 0, 10), (39, 0, 232)))
        holds = {p.name: [h[1] for h in w.holds] for p, w in zip(parts, found) if w.holds}
        self.assertTrue(all(h[2] == 2 and h[0] == 0 for w in found for h in w.holds))

        if not QUICK:
            self.assertEqual(sorted(holds), [1, 17, 20, 22, 27, 30, 39])
            self.assertEqual(sorted(holds[1]), [66, 67, 91, 92])

    def test_cabinet(self):
        side = [(18, 18), (702, 18), (702, 291), (18, 291)]
        plinth = [(0, 0), (864, 0), (864, 80), (460, 80), (460, 60), (404, 60), (404, 80), (0, 80)]
        pull = affinity.translate(box(-65, -4, 65, 4).buffer(5, quad_segs=6), 432, 140)
        panels = [
            ([rectangle(720, 300)],) * 2,
            ([side],) * 2,
            ([rectangle(864, 300), list(pull.exterior.coords)[:-1]],) * 2,
            ([plinth],) * 2,
            ([rectangle(418, 270)],) * 2,
        ]
        parts = [
            Part(i, [np.array(r, float) for r in a], [np.array(r, float) for r in b])
            for i, (a, b) in enumerate(panels)
        ]
        found = self.compare("cabinet", parts, 18.0, 8.0)
        self.assertEqual([len(w.of(ROUND)) for w in found], [0, 0, 0, 2, 0])
        self.assertEqual(sum(len(w.gaps) for w in found), 2)

    def test_in_the_simulation(self):
        """Nested with the outlines of tool_room, spacing and margin 16: cut with these ways, no plate is damaged, every plate separates."""
        parts, thickness, d, sheet = placed("annen", "room from the core")
        found = ways([(p.low, p.high, thickness) for _, p in parts], d)
        self.assertEqual(len(parts), 16)

        for number in (0,) if QUICK else (0, 1):
            here = [(p, w) for (s, p), w in zip(parts, found) if s == number]
            outlines = [Polygon(w.room[0][1]) for _, w in here]
            self.assertGreater(
                min(a.distance(b) for i, a in enumerate(outlines) for b in outlines[:i]), d - 0.01
            )
            r = simulate(
                box(0, 0, *sheet),
                thickness,
                [p for p, _ in here],
                [m for p, w in here for m in w.as_moves(p.name)],
                Tool(d),
                table=2 * d,
                heights=(0.02, 0.5, 0.98),
            )

            for code in ("own", "neighbour", "outside", "joined"):
                self.assertEqual(r.of(code), [], code)

    def test_area_is_the_room(self):
        """What the area covers beyond the tool diameter from the part is what a neighbour has to give."""
        parts, thickness, d, _ = placed("annen", "gap = tool")
        part = next(p for _, p in parts if p.name == 8)
        w = ways([(part.low, part.high, thickness)], d)[0]
        flat = footprint(part)
        reach = max(
            flat.distance(Point(p))
            for g in getattr(w.area, "geoms", [w.area])
            for p in g.exterior.coords
        )
        self.assertAlmostEqual(reach, 30.0, delta=0.1)


if __name__ == "__main__":
    RUN, NFP = [a for a in sys.argv[1:] if not a.startswith("-")]
    unittest.main(argv=[sys.argv[0]] + [a for a in sys.argv[1:] if a not in (RUN, NFP, "--quick")])
