"""Tests of layout_validator on layouts with known defects, and against two shapely-based references.

<venv>/bin/python tools/validation/test_layout_validator.py        # needs numpy, shapely
"""

import copy
import json
import math
import random
import subprocess
import sys
import tempfile
import unittest
from fractions import Fraction
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "bench3dm")]
import layout_validator as lv  # noqa: E402

TOL = 1e-6
SQ = [[0, 0], [10, 0], [10, 10], [0, 10]]
BIG = [[0, 0], [40, 0], [40, 40], [0, 40]]
HOLE = [[10, 10], [30, 10], [30, 30], [10, 30]]
U = [[0, 0], [30, 0], [30, 30], [20, 30], [20, 10], [10, 10], [10, 30], [0, 30]]
SHEET = [[0, 0], [100, 0], [100, 100], [0, 100]]


def rect(w, h, x=0, y=0):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


def job(parts, spacing=0, margin=0, sheet=SHEET, holes=(), count=1):
    return {
        "schema": "opennest.job/1",
        "spacing": spacing,
        "margin": margin,
        "parts": [
            dict({"id": f"p{i}"}, **(p if isinstance(p, dict) else {"outer": p}))
            for i, p in enumerate(parts)
        ],
        "sheets": [{"id": "s", "count": count, "outer": sheet, "holes": list(holes)}],
    }


def result(*rows):
    return {
        "schema": "opennest.result/1",
        "status": "ok",
        "placements": [
            {"part": f"p{p}", "copy": c, "sheet": s, "tx": x, "ty": y, "angle": a}
            for p, c, s, x, y, a in rows
        ],
    }


def at(p, x, y, a=0.0, copy=0, sheet=0):
    return p, copy, sheet, x, y, a


class Defects(unittest.TestCase):
    def verdict(self, j, r, **kw):
        kw.setdefault("tol", TOL)
        return lv.validate(j, r, **kw)

    def ok(self, j, r, **kw):
        v = self.verdict(j, r, **kw)
        self.assertEqual((v["valid"], v["violations"]), (True, []))

        return v

    def bad(self, j, r, *kinds, **kw):
        v = self.verdict(j, r, **kw)
        self.assertFalse(v["valid"])
        self.assertEqual(set(v["violation_counts"]), set(kinds), v["violations"])
        self.assertEqual(v["geometry_valid"], not set(kinds) & set(lv.GEOMETRY_KINDS))
        self.assertEqual(v["records_valid"], not set(kinds) - set(lv.GEOMETRY_KINDS))

        return v

    def test_clean(self):
        v = self.ok(job([SQ, SQ], 5, 5), result(at(0, 5, 5), at(1, 20, 5)))
        self.assertTrue(v["complete"])
        self.assertEqual((v["min_gap"], v["min_margin"]), (5.0, 5.0))
        self.assertAlmostEqual(v["utilisation"], 0.02)

    def test_edges_on_one_line_do_not_cross(self):
        # Two parts of a sheet cut along one slanted line; the rounded sides of the four corners
        # alternate.
        low = [
            [173.32831198204227, 14.27409628087407],
            [0.0, 0.0],
            [118.49890600849893, 536.7303389796716],
            [173.32831198204227, 536.7303389796716],
        ]
        high = [
            [0.0, 0.0],
            [49.25384704364119, 223.0909542564924],
            [53.72550986964724, 223.29733869461586],
            [53.72550986964724, 0.0],
        ]
        rows = result(
            at(0, 3.171688017957725, 2.7696610203283303), at(1, 122.77449013035276, 544.5)
        )
        self.assertEqual(self.ok(job([low, high], 5, sheet=rect(200, 800)), rows)["min_gap"], 5.0)

    # -- clearance, just inside and just outside tolerance, axis-parallel and rotated
    def test_clearance_tolerance_edge(self):
        for tol in (1e-9, 1e-6, 1e-3):
            for angle in (0.0, 0.3, 2.0):
                c, s = math.cos(angle), math.sin(angle)

                for slack, good in ((0.99, True), (1.01, False), (0.0, True)):
                    d = 15 - slack * tol
                    r = result(at(0, 50, 50, angle), at(1, 50 + c * d, 50 + s * d, angle))

                    with self.subTest(tol=tol, angle=angle, slack=slack):
                        (
                            self.ok(job([SQ, SQ], 5), r, tol=tol)
                            if good
                            else self.bad(job([SQ, SQ], 5), r, "clearance", tol=tol)
                        )

    def test_threshold_decided_exactly(self):
        # 0.5 and 2**-20 are doubles, so gap and limit are exact: one ulp decides.
        tol = 2.0**-20
        limit = 15.5 - tol
        v = self.ok(job([SQ, SQ], 5.5), result(at(0, 0, 0), at(1, limit, 0)), tol=tol)
        self.assertGreater(v["exact_checks"], 0)
        self.bad(
            job([SQ, SQ], 5.5),
            result(at(0, 0, 0), at(1, math.nextafter(limit, 0), 0)),
            "clearance",
            tol=tol,
        )

    def test_corner_distance_is_euclidean(self):
        self.ok(job([SQ, SQ], 5), result(at(0, 0, 0), at(1, 13, 14)))
        self.bad(job([SQ, SQ], 5), result(at(0, 0, 0), at(1, 13, 13.999)), "clearance")

    # -- overlap
    def test_touching_and_overlap_without_clearance(self):
        for angle in (0.0, 0.7):
            c, s = math.cos(angle), math.sin(angle)

            for depth, good in ((0.0, True), (0.9 * TOL, True), (1.1 * TOL, False), (1.0, False)):
                d = 10 - depth
                r = result(at(0, 50, 50, angle), at(1, 50 + c * d, 50 + s * d, angle))

                with self.subTest(angle=angle, depth=depth):
                    self.ok(job([SQ, SQ]), r) if good else self.bad(job([SQ, SQ]), r, "overlap")

    def test_corner_poke(self):
        q = math.pi / 4

        for depth, good in ((0.9 * TOL, True), (1.1 * TOL, False)):
            r = result(
                at(0, 20, 20), at(1, 30 + 5 * math.sqrt(2) - depth, 25 - 5 * math.sqrt(2), q)
            )
            self.ok(job([SQ, SQ]), r) if good else self.bad(job([SQ, SQ]), r, "overlap")

    def test_overlap_forms(self):
        cross_a, cross_b = rect(60, 2), rect(2, 60)
        cases = {
            "identical": ([SQ, SQ], at(1, 20, 20)),
            "rotated copy": ([SQ, SQ], at(1, 30, 20, math.pi / 2)),
            "contained": ([BIG, SQ], at(1, 35, 35)),
            "container second": ([SQ, BIG], at(1, 10, 10)),
            "crossing bars": ([cross_a, cross_b], at(1, 40, 5)),
        }

        for name, (parts, second) in cases.items():
            for spacing in (0, 5):
                with self.subTest(name, spacing=spacing):
                    self.bad(job(parts, spacing), result(at(0, 20, 20), second), "overlap")

    def test_concave_pocket(self):
        self.ok(job([U, rect(6, 25)], 2), result(at(0, 20, 20), at(1, 32, 32)))
        self.bad(job([U, rect(6, 25)], 2), result(at(0, 20, 20), at(1, 31.9, 32)), "clearance")
        self.ok(job([U, rect(10, 20)]), result(at(0, 20, 20), at(1, 30, 30)))  # exact fit
        self.bad(job([U, rect(10.1, 20)]), result(at(0, 20, 20), at(1, 30, 30)), "overlap")

    # -- part holes
    def test_part_in_hole(self):
        frame = {"outer": BIG, "holes": [HOLE]}

        for x, kinds in (
            (35, ()),
            (32, ()),
            (31.99, ("clearance",)),
            (29, ("overlap",)),
            (20.5, ("overlap",)),
        ):
            r = result(at(0, 20, 20), at(1, x, 35))

            with self.subTest(x=x):
                j = job([frame, SQ], 2)
                self.bad(j, r, *kinds) if kinds else self.ok(j, r)

        # the hole filled exactly, and slightly too big a filler
        self.ok(job([frame, rect(20, 20)]), result(at(0, 20, 20), at(1, 30, 30)))
        self.bad(job([frame, rect(20, 20)], 1), result(at(0, 20, 20), at(1, 30, 30)), "clearance")
        self.bad(job([frame, rect(20.001, 20)]), result(at(0, 20, 20), at(1, 30, 30)), "overlap")
        # a part covering a frame hole completely, and an equal frame on top of the first
        self.bad(job([frame, rect(30, 30)]), result(at(0, 20, 20), at(1, 25, 25)), "overlap")
        self.bad(job([frame, frame]), result(at(0, 20, 20), at(1, 20, 20)), "overlap")

    # -- sheet
    def test_margin_and_sheet_edge(self):
        for x, kinds in (
            (5, ()),
            (5 - 0.9 * TOL, ()),
            (5 - 1.1 * TOL, ("margin",)),
            (0, ("margin",)),
            (-1, ("outside_sheet",)),
            (-50, ("outside_sheet",)),
            (200, ("outside_sheet",)),
        ):
            with self.subTest(x=x):
                r = result(at(0, x, 20))
                self.bad(job([SQ], 0, 5), r, *kinds) if kinds else self.ok(job([SQ], 0, 5), r)

        self.ok(job([SHEET]), result(at(0, 0, 0)))  # part = sheet
        self.ok(job([SQ]), result(at(0, -0.9 * TOL, 0)))
        self.bad(job([SQ]), result(at(0, -1.1 * TOL, 0)), "outside_sheet")

    def test_concave_sheet(self):
        el = [[0, 0], [100, 0], [100, 40], [40, 40], [40, 100], [0, 100]]
        self.ok(job([SQ], 0, 5, el), result(at(0, 85, 25)))
        self.bad(job([SQ], 0, 5, el), result(at(0, 60, 60)), "outside_sheet")
        self.bad(job([rect(60, 30)], 0, 0, el), result(at(0, 20, 30)), "outside_sheet")
        # near the re-entrant corner the margin is a Euclidean distance (3-4-5)
        self.ok(job([SQ], 0, 5, el), result(at(0, 30 - 4 + 0, 30 - 3)))
        self.bad(job([SQ], 0, 5, el), result(at(0, 26.5, 27)), "margin")

    def test_sheet_not_at_origin(self):
        far = rect(100, 100, 5e6, -3e6)
        self.ok(job([SQ], 0, 5, far), result(at(0, 5e6 + 5, -3e6 + 5)))
        self.bad(job([SQ], 0, 5, far), result(at(0, 5, 5)), "outside_sheet")

    def test_keepout(self):
        hole = rect(20, 20, 40, 40)

        for x, kinds in (
            (25, ()),
            (25 + 1.1 * TOL, ("keepout_margin",)),
            (31, ("in_keepout",)),
            (45, ("in_keepout",)),
        ):
            with self.subTest(x=x):
                j, r = job([SQ], 0, 5, holes=[hole]), result(at(0, x, 45))
                self.bad(j, r, *kinds) if kinds else self.ok(j, r)

        self.bad(
            job([BIG], holes=[hole]), result(at(0, 30, 30)), "in_keepout"
        )  # part around keep-out
        self.ok(
            job([{"outer": BIG, "holes": [HOLE]}], holes=[rect(16, 16, 42, 42)], margin=2),
            result(at(0, 30, 30)),
        )  # keep-out inside a part hole

    # -- records
    def test_quantities(self):
        j = job([{"outer": SQ, "qty": 2}], count=2)
        a, b = at(0, 0, 0), at(0, 20, 0, copy=1)
        self.assertTrue(self.ok(j, result(a, b))["complete"])
        self.assertFalse(self.ok(j, result(a, at(0, 0, 0, copy=1, sheet=-1)))["complete"])
        self.assertFalse(self.bad(j, result(a), "missing_part")["complete"])
        self.assertFalse(self.bad(j, result(a, b, at(0, 50, 0)), "duplicate_part")["complete"])
        self.assertFalse(
            self.bad(j, result(a, b, at(0, 50, 0, copy=2)), "unknown_part")["complete"]
        )
        self.assertFalse(self.bad(j, result(a, b, at(7, 50, 0)), "unknown_part")["complete"])
        # right number of rows, wrong identity: copy 0 twice, copy 1 never
        self.bad(j, result(a, at(0, 20, 0)), "duplicate_part", "missing_part")

    def test_sheet_index(self):
        j = job([SQ], count=2)
        self.ok(j, result(at(0, 0, 0, sheet=1)))

        for s in (2, 0.5, None):
            v = self.bad(j, result(at(0, 0, 0, sheet=s)), "unknown_sheet")
            self.assertFalse(v["complete"])

    def test_rigid(self):
        for key, value in (("mirrored", True), ("scale", 0.5), ("matrix", [1, 0, 0, 1])):
            r = result(at(0, 50, 50))
            r["placements"][0][key] = value
            self.bad(job([SQ]), r, "not_rigid")

        for x in (math.nan, math.inf, None, "3"):
            v = self.bad(job([SQ]), result(at(0, x, 0)), "not_rigid")
            self.assertFalse(v["complete"])

    def test_rotations(self):
        step = math.pi / 2

        for n, angle, good in (
            (4, step, True),
            (4, -7 * step, True),
            (4, step + 0.9e-6, True),
            (4, step + 1.1e-6, False),
            (4, 0.3, False),
            (1, 0, True),
            (1, 2 * math.pi, True),
            (1, step, False),
            (0, 0.3, True),
        ):
            j, r = job([{"outer": SQ, "rotations": n}]), result(at(0, 50, 50, angle))

            with self.subTest(n=n, angle=angle):
                self.ok(j, r) if good else self.bad(j, r, "rotation")

    def test_curve_error(self):
        j, r = job([SQ, SQ], 5, 5), result(at(0, 5.01, 5.01), at(1, 20.02, 5.01))
        self.ok(j, r)
        self.ok(j, r, curve_error=0.005)
        self.bad(j, r, "clearance", curve_error=0.0051)

    def test_input_errors(self):
        for j in (
            dict(job([SQ]), schema="x"),
            job([[[0, 0], [1, 1]]]),
            dict(job([SQ]), spacing=-1),
            job([[[0, 0], [1, 0], [math.nan, 1]]]),
        ):
            with self.assertRaises(lv.InputError):
                lv.validate(j, result(at(0, 0, 0)))

        bow = lv.validate(job([[[0, 0], [10, 10], [10, 0], [0, 10]]]), result(at(0, 0, 0)))
        self.assertTrue(bow["warnings"])

    def test_cli_exit_codes(self):
        j = job([SQ, SQ])
        runs = (
            (result(at(0, 0, 0), at(1, 20, 0)), 0),
            (result(at(0, 0, 0), at(1, 0, 0, sheet=-1)), 3),
            (result(at(0, 0, 0), at(1, 5, 0)), 1),
            ({"schema": "x"}, 2),
        )

        with tempfile.TemporaryDirectory() as d:
            for r, code in runs:
                for name, doc in (("j", j), ("r", r)):
                    Path(d, name).write_text(json.dumps(doc))

                p = subprocess.run(
                    [
                        sys.executable,
                        str(HERE / "layout_validator.py"),
                        f"{d}/j",
                        f"{d}/r",
                        "--quiet",
                    ],
                    capture_output=True,
                )
                self.assertEqual(p.returncode, code, p.stderr)


class Numbers(unittest.TestCase):
    def test_exact_sincos(self):
        for a in (1e-9, 0.1, -0.3, 1.0, math.pi, -2.5, 100.0, 12345.678):
            c, s = lv.exact_sincos(a)
            self.assertLess(abs(c * c + s * s - 1), Fraction(1, 10**60))
            self.assertLessEqual(abs(float(c) - math.cos(a)), 2.3e-16)
            self.assertLessEqual(abs(float(s) - math.sin(a)), 2.3e-16)


def star(rng, n, r0, r1):
    """Random simple polygon, usually concave."""
    pts = []

    for i in range(n):
        a, r = 2 * math.pi * (i + 0.7 * rng.random()) / n, rng.uniform(r0, r1)
        pts.append([r * math.cos(a), r * math.sin(a)])

    return pts


def bench(parts, rows, clearance, margin, w=200.0, h=120.0, inset=3.0, count=2):
    return (
        {
            "schema": "opennest.bench3dm.instance/1",
            "clearance": clearance,
            "margin": margin,
            "sheet": {"w": w, "h": h, "count": count},
            "solve_sheet": {"inset": inset},
            "parts": [
                {
                    "id": i,
                    "name": f"P{i}",
                    "qty": 1,
                    "rotations": 0,
                    "outer": o,
                    "holes": hs,
                    "area_net": 1.0,
                }
                for i, (o, hs) in enumerate(parts)
            ],
        },
        {
            "schema": "opennest.bench3dm.placements/1",
            "instances": [
                {"part": p, "copy": 0, "sheet": s, "tx": x - inset, "ty": y - inset, "angle_rad": a}
                for p, s, x, y, a in rows
            ],
        },
    )


class CrossCheck(unittest.TestCase):
    """Random layouts, compared with tools/bench3dm/validate_strict.py (GEOS)."""

    def strict(self, inst, plc):
        from validate_strict import validate_strict

        return validate_strict(inst, plc, tolerance=TOL)

    def test_random_layouts(self):
        rng = random.Random(4)
        seen = {True: 0, False: 0}
        holes_used = 0

        for _ in range(400):
            parts, rows = [], []

            for i in range(4):
                if i == 0:
                    parts.append((star(rng, 12, 30, 40), [star(rng, 9, 18, 24)]))
                else:
                    parts.append((star(rng, rng.randint(3, 14), 3, rng.choice((6, 14))), []))

                x, y = rng.uniform(15, 185), rng.uniform(15, 105)

                if i == 0:
                    x, y = 60, 60
                elif i == 1:
                    x, y = 60 + rng.uniform(-14, 14), 60 + rng.uniform(-14, 14)

                rows.append((i, 0, x, y, rng.uniform(-7, 7)))

            inst, plc = bench(parts, rows, 2.0, 4.0)
            mine, ref = lv.validate(inst, plc, tol=TOL), self.strict(inst, plc)
            self.assertEqual(
                mine["geometry_valid"], ref["passed_sampled_polygons"], json.dumps([inst, plc])
            )
            seen[mine["geometry_valid"]] += 1

            if "overlap" not in mine["violation_counts"]:
                holes_used += 1
                self.assertAlmostEqual(
                    mine["min_gap"], ref["min_pair_distance_mm_including_holes"], delta=1e-9
                )

            if "outside_sheet" not in mine["violation_counts"]:
                self.assertAlmostEqual(mine["min_margin"], ref["min_margin_mm"], delta=1e-9)

        self.assertGreater(min(seen.values()), 20, seen)
        self.assertGreater(holes_used, 20)

    def test_random_overlap_depth_without_clearance(self):
        """Clearance 0: overlap is decided by penetration; GEOS decides by erosion of both parts."""
        from shapely.affinity import rotate
        from shapely.affinity import translate
        from shapely.geometry import Polygon

        rng = random.Random(9)
        seen = {True: 0, False: 0}
        tol = 0.5

        for _ in range(400):
            a, b = star(rng, 9, 6, 14), star(rng, 7, 6, 14)
            x, ang = rng.uniform(5, 28), rng.uniform(-3, 3)
            v = lv.validate(job([a, b]), result(at(0, 50, 50), at(1, 50 + x, 50, ang)), tol=tol)
            A, B = (
                Polygon(a),
                translate(rotate(Polygon(b), ang, origin=(0, 0), use_radians=True), x, 0),
            )
            # Deeper than tol inside the other part's material <=> the boundary meets the eroded
            # part.
            ref = B.exterior.intersects(A.buffer(-tol, quad_segs=64)) or A.exterior.intersects(
                B.buffer(-tol, quad_segs=64)
            )
            self.assertEqual("overlap" in v["violation_counts"], ref, json.dumps([a, b, x, ang]))
            seen[ref] += 1

        self.assertGreater(min(seen.values()), 40, seen)

    # -- layouts where the two validators differ, and which one is right
    def test_disagreements(self):
        good = bench([(SQ, []), (SQ, [])], [(0, 0, 20, 20, 0), (1, 0, 50, 20, 0)], 2, 4)
        self.assertTrue(self.strict(*good)["passed_sampled_polygons"])

        def edit(f):
            i, p = copy.deepcopy(good)
            f(i, p)

            try:
                ref = self.strict(i, p)["passed_sampled_polygons"]
            except Exception as e:
                ref = type(e).__name__

            return set(lv.validate(i, p, tol=TOL)["violation_counts"]), ref

        def mirrored(i, p):
            p["instances"][0]["mirrored"] = True
            p["instances"][0]["ty"] += 20

        def no_such_sheet(i, p):
            p["instances"][0]["sheet"] = 9

        def nan(i, p):
            p["instances"][0]["tx"] = math.nan

        def rotation(i, p):
            i["parts"][0]["rotations"] = 1
            p["instances"][0]["angle_rad"] = 0.2

        def bow_tie(i, p):
            # Two lobes joined by a crossing: make_valid + "largest piece" drops the lobe that
            # overlaps part 1.
            i["parts"][0]["outer"] = [[0, 0], [22, 12], [32, 0], [32, 12], [22, 0], [0, 12]]

        for f, kind in (
            (mirrored, "not_rigid"),
            (no_such_sheet, "unknown_sheet"),
            (rotation, "rotation"),
            (bow_tie, "overlap"),
        ):
            with self.subTest(f.__name__):
                self.assertEqual(edit(f), ({kind}, True))

        self.assertEqual(
            edit(nan), ({"not_rigid"}, "GEOSException")
        )  # the reference crashes, it does not pass

    def test_job_check_ignores_records(self):
        """src/cpp/command_line/tests/opennest_job_check.py passes duplicate, missing and wrongly rotated parts."""
        j = job([{"outer": SQ, "qty": 2, "rotations": 1}])

        with tempfile.TemporaryDirectory() as d:
            for r, kinds in (
                (result(at(0, 0, 0), at(0, 20, 0)), {"duplicate_part", "missing_part"}),
                (result(at(0, 50, 50, 0.3), at(0, 0, 0, copy=1)), {"rotation"}),
            ):
                for name, doc in (("j", j), ("r", r)):
                    Path(d, name).write_text(json.dumps(doc))

                p = subprocess.run(
                    [
                        sys.executable,
                        str(HERE.parents[1] / "src/cpp/command_line/tests/opennest_job_check.py"),
                        f"{d}/j",
                        f"{d}/r",
                    ],
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
                self.assertEqual(set(lv.validate(j, r)["violation_counts"]), kinds)


if __name__ == "__main__":
    unittest.main()
