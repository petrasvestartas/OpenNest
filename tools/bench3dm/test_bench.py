"""Tests of the fair test: the statistics with known answers, a broken layout, and (with engines) A against A.

python test_bench.py [BUILD_DIR]      without a build folder (or build/tests) the runs with engines are left out
"""

import copy
import random
import statistics as st
import sys
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bench  # noqa: E402
import bench_jobs  # noqa: E402
import few_jobs  # noqa: E402

BUILD = (
    Path(sys.argv.pop(1))
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-")
    else bench.ROOT / "build" / "tests"
)


def SILENT(*a, **k):
    return None


def square(w, h, x=0.0, y=0.0):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


JOB = {
    "schema": "opennest.job/1",
    "name": "t",
    "measure": "sheets",
    "units": "units",
    "spacing": 1.0,
    "margin": 0.0,
    "parts": [
        {"id": 0, "qty": 2, "rotations": 4, "outer": square(40, 100), "holes": []},
        {"id": 1, "qty": 1, "rotations": 1, "outer": square(30, 30), "holes": []},
    ],
    "sheets": [{"count": 2, "outer": square(200, 100), "holes": []}],
}


def AT(part, copy_, sheet, x, y):
    return {"part": part, "copy": copy_, "sheet": sheet, "angle": 0.0, "tx": x, "ty": y}


GOOD = [AT(0, 0, 0, 0.0, 0.0), AT(0, 1, 0, 41.0, 0.0), AT(1, 0, 0, 82.0, 0.0)]


def decide(rng, gains, sigma, passes=6, **kw):
    """The verdict of a whole test whose instances truly gain `gains` points."""
    pairs = {k: [] for k in range(len(gains))}

    for n in range(passes):
        for k, g in enumerate(gains):
            pairs[k].append(rng.gauss(g, sigma * 2**0.5))

        v = bench.judge(pairs, n + 1, last=n + 1 == passes, samples=200, **kw)

        if v["verdict"] != "not sure":
            break

    return v["verdict"]


class Statistics(unittest.TestCase):
    def rate(self, verdict, gains, sigma=1.0, runs=300, **kw):
        rng = random.Random(5)
        return st.fmean(decide(rng, gains(rng), sigma, **kw) == verdict for _ in range(runs))

    def test_no_gain_is_not_kept(self):
        self.assertLess(self.rate("keep", lambda r: [0.0] * 24), 0.05)
        self.assertLess(self.rate("keep", lambda r: [0.0] * 10), 0.05)

    def test_a_gain_is_kept(self):
        self.assertGreater(self.rate("keep", lambda r: [1.0] * 24), 0.9)
        self.assertGreater(self.rate("keep", lambda r: [r.gauss(1.0, 0.6) for _ in range(24)]), 0.8)

    def test_a_loss_is_dropped(self):
        self.assertGreater(self.rate("drop", lambda r: [-0.5] * 24), 0.95)

    def test_one_instance_does_not_carry_the_verdict(self):
        self.assertLess(self.rate("keep", lambda r: [12.0] + [0.0] * 23), 0.05)

    def test_one_bad_loss_drops(self):
        self.assertLess(self.rate("keep", lambda r: [-4.0] + [1.5] * 23), 0.05)

    def test_clean_up(self):
        self.assertGreater(self.rate("keep", lambda r: [0.0] * 24, simplify=True), 0.8)
        self.assertLess(self.rate("keep", lambda r: [-0.6] * 24, simplify=True), 0.05)


class Layouts(unittest.TestCase):
    def test_measure(self):
        m = bench.measure(JOB, GOOD)
        self.assertTrue(m["valid"] and m["complete"])
        self.assertAlmostEqual(m["filled"], 100 * 8900 / (112 * 100), 3)

    def test_two_sheets(self):
        m = bench.measure(JOB, GOOD[:2] + [AT(1, 0, 1, 0.0, 0.0)])
        self.assertAlmostEqual(m["filled"], 100 * 8900 / (200 * 100 + min(30 * 100, 200 * 30)), 3)

    def test_broken_layouts_are_caught(self):
        for change, kind in (
            ({"tx": 20.0}, "overlap"),
            ({"tx": 40.5}, "clearance"),
            ({"tx": 170.0}, "outside_sheet"),
            ({"angle": 0.3, "tx": 90.0}, "rotation"),
            ({"sheet": 7}, "unknown_sheet"),
            ({"copy": 0}, "duplicate_part"),
        ):
            layout = copy.deepcopy(GOOD)
            layout[1].update(change)
            m = bench.measure(JOB, layout)
            self.assertFalse(m["valid"], change)
            self.assertIn(kind, m["violations"])

        self.assertFalse(bench.measure(JOB, GOOD[:2])["valid"])  # a part that is not even mentioned

    def test_left_out_never_pays(self):
        out = GOOD[:2] + [AT(1, 0, -1, 0.0, 0.0)]
        m = bench.measure(JOB, out)
        self.assertTrue(m["valid"] and not m["complete"])
        self.assertLess(m["filled"], bench.measure(JOB, GOOD)["filled"])


class Sets(unittest.TestCase):
    def test_sizes(self):
        self.assertEqual(
            [
                len(bench_jobs.select(s))
                for s in ("dev", "strips", "sheets", "held", "quick", "slow", "few", "few_held")
            ],
            [24, 10, 14, 16, 6, 2, 9, 5],
        )
        self.assertFalse(
            {i["name"] for i in bench_jobs.select("dev")}
            & {i["name"] for i in bench_jobs.select("held")}
        )


class FewParts(unittest.TestCase):
    def test_the_layout_a_job_was_made_from_is_valid(self):
        for i in bench_jobs.select("few,few_held"):
            if i["source"] == "generated":
                job, layout = bench_jobs.build("", i), few_jobs.make(i)[3]
                m = bench.measure(job, layout)
                self.assertTrue(m["valid"] and m["complete"], (i["name"], m["violations"]))
                self.assertEqual(m["sheets"], i["best"])

                if i["kind"] == "cut":  # the area alone proves that fewer sheets cannot do
                    self.assertEqual(job["bound"], i["best"])

                self.assertEqual(job, bench_jobs.build("", i))  # the same job every time

    def test_other_jobs_are_as_before(self):
        for i in bench_jobs.select("dev,held,slow"):
            if bench_jobs.file_of(bench.DATA, i).exists():
                self.assertFalse({"bound", "best"} & set(bench_jobs.build(bench.DATA, i)))

    def test_table(self):
        row = {
            "instance": "x",
            "label": "A",
            "budget": "5 s",
            "bound": 4,
            "best": 5,
            "valid": True,
            "complete": True,
            "sheets": 5,
        }
        lines = []
        bench.few_table(
            [
                row,
                row | {"sheets": 6},
                row | {"complete": False, "sheets": 4},
                {"instance": "y", "sheets": 1},
            ],
            lines.append,
        )
        self.assertEqual(len(lines), 2)
        self.assertRegex(lines[1], r"5\.50 +4 +\+1\.50 +5 +1/3  1 not valid or incomplete")


class Fake:
    """Stands in for the solves: `rows` gives the row of an engine and instance."""

    def __init__(self, rows):
        self.pool, self.rows = ThreadPoolExecutor(1), rows

    def budgeted(self, engine, instance, seed, work, cpu):
        row = {
            "filled": 70.0,
            "valid": True,
            "complete": True,
            "violations": {},
            "layout": f"{engine.label}{seed}",
            "sheets": 1,
            "cpu": 1.0,
            "budget": "1",
        }
        return (
            row
            | {"instance": instance, "seed": seed, "label": engine.label}
            | self.rows.get((engine.label, instance), {})
        )


class Failures(unittest.TestCase):
    NONE = {
        "filled": 0.0,
        "valid": False,
        "complete": False,
        "violations": {"no_result": 1},
        "layout": "",
        "cpu": 0.0,
    }
    OVERLAP = {"valid": False, "violations": {"overlap": 1}}

    def verdict(self, rows, passes=5):
        a, b = SimpleNamespace(label="A", solver="s"), SimpleNamespace(label="B", solver="s")
        return bench.compare(
            Fake(rows),
            a,
            b,
            [{"name": "x"}, {"name": "y"}, {"name": "z"}],
            1,
            None,
            passes,
            1,
            0,
            False,
            False,
            0.5,
            False,
            SILENT,
        )

    def test_no_layout_from_either(self):  # must neither drop a good change nor count as a gain
        better = {("B", n): {"filled": 72.0} for n in "xy"}
        self.assertEqual(
            self.verdict(better | {(e, "z"): self.NONE for e in "AB"})["verdict"], "keep"
        )

    def test_no_layout_from_the_new_one(self):
        self.assertEqual(self.verdict({("B", "z"): self.NONE})["verdict"], "drop")

    def test_overlap_drops_also_if_the_old_one_has_it(self):
        v = self.verdict({(e, "z"): self.OVERLAP for e in "AB"})
        self.assertEqual(v["verdict"], "drop")
        self.assertIn("nor with A", v["why"])


@unittest.skipUnless(
    BUILD.exists()
    and all(bench_jobs.file_of(bench.DATA, i).exists() for i in bench_jobs.select("albano,mao")),
    "needs engines and instances",
)
class Engines(unittest.TestCase):
    def verdict(self, solver, work, a=(), b=(), shift=0, cpu=None, passes=3):
        runner = bench.Runner(None, bench.DATA, 2, 600)
        A, B = bench.Engine("A", BUILD, solver, a), bench.Engine("B", BUILD, solver, b)

        return bench.compare(
            runner,
            A,
            B,
            bench_jobs.select("albano,mao,bins_mao"),
            work,
            cpu,
            passes,
            1,
            shift,
            False,
            False,
            0.5,
            False,
            SILENT,
        )

    def test_same_engine(self):
        for solver, work in (("opennest2", 2), ("collision", 500)):
            v = self.verdict(solver, work, passes=2)
            self.assertEqual((v["verdict"], v["mean"]), ("drop", 0.0))
            self.assertIn("same", v["why"])

    def test_broken_layout(self):
        v = self.verdict("opennest2", 1, b=["break_layout=1"], passes=1)
        self.assertEqual(v["verdict"], "drop")
        self.assertIn("not valid", v["why"])

    def test_worse_setting(self):
        self.assertEqual(self.verdict("opennest2", 3, b=["spacing=15"])["verdict"], "drop")

    def test_time_limit_is_processor_time(self):
        runner = bench.Runner(None, bench.DATA, 1, 600)
        r = runner.budgeted(bench.Engine("A", BUILD, "constructive"), "albano", 1, None, 2.0)
        self.assertTrue(r["valid"])
        self.assertTrue(1.5 < r["cpu"] < 3.5, r["cpu"])


if __name__ == "__main__":
    unittest.main()
