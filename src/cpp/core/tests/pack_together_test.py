"""Tests of the step in which Collision moves all parts of a job at once onto one sheet fewer (pack_together.h).

    python pack_together_test.py path/to/nfp_nest.so path/to/nest_constructive.so path/to/nest_physics.so

The search over sheet groups gets next to no work here, so what is saved is saved by this step. The start has one part on every sheet.
"""

import math
import sys
import threading
import time

import sheet_groups_test as s
import tidy_test as t
from sheet_groups_test import Job
from sheet_groups_test import Settings
from sheet_groups_test import cut_parts
from solve_test import Options
from tidy_test import C
from tidy_test import P
from tidy_test import check
from tidy_test import dbls
from tidy_test import ints
from tidy_test import lib
from tidy_test import rect

NAMES = (
    "np_nest np_cancel np_last_quality nc_solve nc_cancel nc_last_error np_poll_layout np_progress nc_poll np_nest_multi"
).split()


class Engines(C.Structure):
    _fields_ = [("struct_size", C.c_int), ("reserved", C.c_int), *((n, P) for n in NAMES)]


def together(job, rotations=0, order=0, solid=0, seconds=0.0, seed=1):
    return lib.on_nest_fewer_sheets(
        job.h,
        C.byref(Settings(C.sizeof(Settings), seed, rotations, order, solid, 1, seconds, 1.0, P())),
    )


class InMetres(Job):
    """The job drawn 1000 times smaller; `result` and `problem` speak of the size before."""

    def __init__(self, parts, sheets):
        def small(ring):
            return [(x / 1000, y / 1000) for x, y in ring]

        s.W, s.H = s.W / 1000, s.H / 1000
        super().__init__([small(p) for p in parts], [[small(r) for r in rings] for rings in sheets])
        s.W, s.H = s.W * 1000, s.H * 1000
        self.parts, self.sheets = parts, sheets

    def result(self):
        return [
            (g, k, a, b, c, d, 1000 * (x - 1000 * k) + 1000 * k, 1000 * y)
            for g, k, a, b, c, d, x, y in super().result()
        ]


def main():
    sheet, box = [rect(s.W, s.H)], rect(s.W, s.H)
    parts = cut_parts(1, 2, 0)
    job = Job(parts, [sheet] * 10)
    alone = lib.on_nest_fewer_sheets(
        job.h, C.byref(Settings(C.sizeof(Settings), 1, 0, 0, 0, 1, 0.0, 1.0, P()))
    )
    check(alone >= 0 and not job.problem(), "without nest_physics only the search runs")

    physics = C.CDLL(sys.argv[3])
    given = Engines(
        C.sizeof(Engines),
        0,
        *(C.cast(getattr(physics, n), P) if n.startswith("np_") else P() for n in NAMES),
    )
    assert lib.on_set_engines(C.byref(given)) == 0

    def start(parts, sheets, steps=0):
        """After the search alone, so that every gain after it comes from the step."""
        job = Job(parts, sheets, steps)
        lib.on_nest_fewer_sheets(
            job.h, C.byref(Settings(C.sizeof(Settings), 1, steps, 0, 0, 0, 0.0, 1.0, P()))
        )

        return job

    gained = 0

    for steps in (0, 4, 2, 1):
        for seed in (1, 2):
            few = cut_parts(seed, 3, steps)
            job, again = start(few, [sheet] * 15, steps), start(few, [sheet] * 15, steps)
            before, got = job.used(), together(job, steps)
            together(again, steps)
            gained += got
            check(
                got == before - job.used()
                and got >= 0
                and job.left() == 0
                and not job.problem(steps),
                f"{steps or 'free'} turns, seed {seed}: {before} -> {job.used()} sheets {job.problem(steps)}",
            )
            check(
                again.result() == job.result(),
                f"{steps or 'free'} turns, seed {seed}: same seed, same layout",
            )

    check(gained > 0, f"{gained} sheets saved")

    job = start(cut_parts(3, 3, 0), [sheet] * 6)
    left, _ = job.left(), together(job)
    check(
        job.left() <= left and not job.problem(),
        f"parts left out: {left} -> {job.left()} {job.problem()}",
    )
    job = start(cut_parts(3, 2, 0) + [rect(400, 60)], [sheet] * 12)
    before, started = job.result(), time.process_time()
    check(
        job.left() == 1
        and together(job) == 0
        and job.result() == before
        and time.process_time() - started < 2,
        "a part that fits no sheet: nothing happens, at once",
    )

    holed = [box, rect(40, 40, 130, 80)[::-1]]
    job = start([p for p in cut_parts(5, 4, 0) if s.Polygon(p).area < 11000], [holed] * 20)
    before, _ = job.used(), together(job)
    check(
        not job.problem() and job.left() == 0,
        f"sheets with a hole: {before} -> {job.used()} {job.problem()}",
    )
    slanted = [[(0, 0), (s.W, 0), (s.W - 40, s.H), (0, s.H)]]
    job = start([p for p in cut_parts(6, 4, 0) if s.Polygon(p).area < 11000], [slanted] * 20)
    before, _ = job.used(), together(job)
    check(
        not job.problem() and job.left() == 0,
        f"slanted sheets: {before} -> {job.used()} {job.problem()}",
    )

    # What round corners leave of the box of a sheet are pieces of less than a square centimetre.
    def turn(k):
        return math.pi / 2 * k / 16

    centres = ((s.W - 30, 30, -1), (s.W - 30, s.H - 30, 0), (30, s.H - 30, 1), (30, 30, 2))
    rounded = [
        [
            (
                x + 30 * math.cos(q * math.pi / 2 + turn(k)),
                y + 30 * math.sin(q * math.pi / 2 + turn(k)),
            )
            for x, y, q in centres
            for k in range(17)
        ]
    ]
    few = [p for p in cut_parts(6, 4, 0) if s.Polygon(p).area < 11000]
    job, metres = Job(few, [rounded] * 20), InMetres(few, [rounded] * 20)
    before = job.used()
    together(job)
    together(metres)
    check(
        job.used() < before and job.left() == 0 and not job.problem(),
        f"round corners: {before} -> {job.used()} {job.problem()}",
    )
    check(
        metres.used() == job.used() and metres.left() == 0 and not metres.problem(),
        f"the same in metres: {before} -> {metres.used()} {metres.problem()}",
    )

    def same(name, job, **changed):
        before, started = job.result(), time.process_time()
        together(job, **changed)
        check(
            job.result() == before and time.process_time() - started < 2, f"{name}: nothing happens"
        )

    same("order of the parts", Job(parts, [sheet] * 10), order=1)
    same("different sheets", Job(parts, [sheet] * 9 + [[rect(s.W + 10, s.H)]]))
    job = Job([rect(150, 200)] * 4, [sheet] * 4)
    job.fewer()
    same("as few sheets as the area allows", job)
    job = Job(parts, [sheet] * 10)
    n, flat = len(parts), (P * 32)()
    assert lib.on_nest_flatten(job.h, 0, flat) >= 0
    where = [max(p[0] for p in q) - q[0][0] for q in ([(-x, y) for x, y in p] for p in parts)]
    low = [min(p[1] for p in q) - q[0][1] for q in parts]
    assert (
        lib.on_nest_set_mirrored(
            job.h,
            0,
            dbls([s.W - w for w in where]),
            dbls([-v for v in low]),
            dbls([0.0] * n),
            ints(range(n)),
            ints([1] * n),
            n,
        )
        >= 0
    )
    assert lib.on_nest_assemble(job.h) >= 0
    same("mirrored copies", job)

    # Two at once in one process: Collision makes one solve at a time, the other waits. Neither
    # layout depends on it, and a stop ends only the solve it was meant for.
    def step():
        return start(cut_parts(1, 3, 0), [sheet] * 15)

    def solve(rounds=1000):
        job, o = Job(cut_parts(7, 2, 0), [sheet] * 10), Options(struct_size=C.sizeof(Options))
        lib.on_nest_options_default(1, C.byref(o))
        o.rounds, o.fewer_sheets, o.exact_fit, o.tidy = rounds, 0, 0, 0

        return job, o

    def at_once(first, second, stop=None):
        """Runs both, the second a little later; stop: the job that is stopped then."""
        ends, began = {}, time.monotonic()
        threads = [
            threading.Thread(
                target=lambda n=n, f=f: (f(), ends.__setitem__(n, time.monotonic() - began))
            )
            for n, f in enumerate((first, second))
        ]

        for th in threads:
            th.start()
            time.sleep(0.1)

        if stop:
            lib.on_nest_stop(stop.h)

        for th in threads:
            th.join()

        return ends

    alone, (own, o) = step(), solve()
    together(alone)
    lib.on_nest_solve(own.h, C.byref(o))

    for name, order in (("the step first", (0, 1)), ("the solve first", (1, 0))):
        a, (b, o) = step(), solve()
        runs = [lambda: together(a), lambda: lib.on_nest_solve(b.h, C.byref(o))]
        at_once(*(runs[k] for k in order))
        check(
            a.result() == alone.result() and b.result() == own.result(),
            f"two at once, {name}: both layouts as alone",
        )
        a, (b, o) = step(), solve()
        runs, jobs = [lambda: together(a), lambda: lib.on_nest_solve(b.h, C.byref(o))], (a, b)
        ends = at_once(*(runs[k] for k in order), stop=jobs[order[1]])
        kept = a.result() == alone.result() if order[0] == 0 else b.result() == own.result()
        check(
            kept and ends[1] < ends[0],
            f"two at once, {name}: a stop of the one that waits ends it at once and not the other",
        )
        a, (b, o) = step(), solve()
        runs, jobs = [lambda: together(a), lambda: lib.on_nest_solve(b.h, C.byref(o))], (a, b)
        at_once(*(runs[k] for k in order), stop=jobs[order[0]])
        kept = a.result() == alone.result() if order[0] == 1 else b.result() == own.result()
        check(
            kept,
            f"two at once, {name}: a stop of the one that runs does not end the one that waits",
        )

    job, (long, o) = step(), solve(10**6)
    before, took = job.result(), []

    def in_time():
        together(job, seconds=2.0)
        took.append(time.monotonic() - started)
        lib.on_nest_stop(long.h)

    started = time.monotonic()
    at_once(lambda: lib.on_nest_solve(long.h, C.byref(o)), in_time)
    check(
        job.result() == before and took[0] < 4,
        f"the wait ends with the time given: {took[0]:.1f} s",
    )

    # the end by the clock and by a stop
    tight = [p for p in cut_parts(8, 6, 0)]
    job, started = start(tight, [sheet] * 30), time.monotonic()
    together(job, seconds=2.0)
    check(
        time.monotonic() - started < 6 and not job.problem(),
        f"2 seconds hold: {time.monotonic() - started:.1f} s {job.problem()}",
    )
    job = start(tight, [sheet] * 30)
    stop, started = threading.Timer(1.0, lambda: lib.on_nest_stop(job.h)), time.monotonic()
    stop.start()
    together(job)
    check(
        time.monotonic() - started < 5 and not job.problem(),
        f"a stop ends it: {time.monotonic() - started:.1f} s {job.problem()}",
    )
    sys.exit(t.bad)


if __name__ == "__main__":
    main()
