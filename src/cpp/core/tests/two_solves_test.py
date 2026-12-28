"""Two solves at once in one process: every pair of the three solvers, a stop of either one, and a time limit.

    python two_solves_test.py path/to/nfp_nest.so path/to/nest_constructive.so path/to/nest_physics.so [--quick] [--part 1/4]

Every engine makes one solve at a time, and a solve uses up to three of them: its own, OpenNest2 for exact rows and Constructive in
the search over sheet groups. No solve may fail, no layout may depend on the other solve, and a stop ends only the solve it is for.
"""

import ctypes as C
import sys
import threading
import time

import sheet_groups_test as s
import tidy_test as t
from shares import mine
from sheet_groups_test import Job
from sheet_groups_test import cut_parts
from solve_test import Options
from tidy_test import check
from tidy_test import lib
from tidy_test import rect

P = C.c_void_p
NAMES = ("OpenNest2", "OpenNestCollision", "OpenNestConstructive")
SHEET = [rect(s.W, s.H)]
ENGINE, SEARCH = 1, 4  # ON_STAGE_...


class Engines(C.Structure):
    _fields_ = [
        ("struct_size", C.c_int),
        ("reserved", C.c_int),
        *(
            (n, P)
            for n in "np_nest np_cancel np_last_quality nc_solve nc_cancel nc_last_error".split()
        ),
    ]


class Solve:
    """A job of a few parts per sheet and the options of its solver, without a time limit unless `seconds` is given."""

    def __init__(self, solver, seconds=0, large=False):
        self.solver, self.seconds, self.code, self.took = solver, seconds, None, None
        self.job = Job(cut_parts(1 + solver, 8 if large else 2, 0), [SHEET] * (40 if large else 10))
        self.o = o = Options(struct_size=C.sizeof(Options))
        lib.on_nest_options_default(solver, C.byref(o))
        o.rotations, o.generations, o.rounds, o.threads = 0, 20 if large else 3, 300, 1

        if solver == 2:
            o.restarts, o.seconds = 0 if seconds else 12, seconds
        else:
            o.time_limit = seconds

    def run(self):
        started = time.monotonic()
        self.code = lib.on_nest_solve(self.job.h, C.byref(self.o))
        self.error = lib.on_nest_error(self.job.h).decode() if self.code < 0 else ""
        self.took = time.monotonic() - started

    def stage(self):
        return lib.on_nest_stage(self.job.h, None)


def at_once(first, second, stop=None, when=ENGINE, begin=ENGINE):
    """Runs both, the second as soon as the first has come to the stage `begin`. stop: the one that is stopped when it has come to that stage."""
    threads = [threading.Thread(target=x.run) for x in (first, second)]
    threads[0].start()

    while first.stage() < begin and threads[0].is_alive():
        time.sleep(0.0005)

    threads[1].start()

    if stop:
        while stop.stage() < when and stop.code is None:
            time.sleep(0.0005)

        time.sleep(0.1)
        lib.on_nest_stop(stop.job.h)

    for th in threads:
        th.join()


def main():
    lib.on_nest_error.restype = C.c_char_p
    constructive, physics = C.CDLL(sys.argv[2]), C.CDLL(sys.argv[3])
    pointers = [
        C.cast(getattr(physics if n[0].startswith("np") else constructive, n[0]), P)
        for n in Engines._fields_[2:]
    ]
    assert lib.on_set_engines(C.byref(Engines(C.sizeof(Engines), 0, *pointers))) == 0
    alone = []

    for solver in range(3):
        x = Solve(solver)
        x.run()
        alone.append(x)
        check(
            x.code == 0 and not x.job.problem(),
            f"{NAMES[solver]} alone: {x.job.used()} sheets, {x.took:.1f} s {x.error} {x.job.problem()}",
        )

    def as_alone(x):
        return (
            ""
            if x.code == 0 and x.job.result() == alone[x.solver].job.result()
            else x.error
            or f"another layout, {x.job.used()} instead of {alone[x.solver].job.used()} sheets"
        )

    for a in range(3):
        for b in range(a if "--quick" in sys.argv else 0, 3):
            pair = f"{NAMES[a]} and then {NAMES[b]}"

            for begin, name in (
                (ENGINE, "at the start"),
                (SEARCH, "in the search over sheet groups"),
            ):
                if not mine():
                    continue

                x, y = Solve(a), Solve(b)
                at_once(x, y, begin=begin)
                check(
                    not as_alone(x) and not as_alone(y),
                    f"{pair}, {name} of the first: both as alone. {as_alone(x)} / {as_alone(y)}",
                )

            for when, name in (
                (ENGINE, "at the start"),
                (SEARCH, "in the search over sheet groups"),
            ):
                for k in range(2):
                    if not mine():
                        continue

                    x, y = both = Solve(a), Solve(b)
                    at_once(x, y, both[k], when)
                    kept = both[1 - k]
                    check(
                        both[k].code >= 0 and not as_alone(kept),
                        f"{pair}: a stop of the {('first', 'second')[k]} {name} leaves the other alone. {both[k].error} {as_alone(kept)}",
                    )

    # Constructive fills single sheets for the search of another job, a short while each: solves
    # that come at any moment have to wait.
    if mine():
        x, failed = Solve(0), []
        search = threading.Thread(target=x.run)
        search.start()

        while search.is_alive():
            if x.stage() == SEARCH:
                y = Solve(2)
                y.o.restarts, y.o.fewer_sheets, y.o.exact_fit = 1, 0, 0
                y.run()
                failed.append(y.error)

        search.join()
        check(
            len(failed) > 1 and not any(failed) and not as_alone(x),
            f"{len(failed)} solves of Constructive during one search over sheet groups: {sum(map(bool, failed))} failed {max(failed, default='')} {as_alone(x)}",
        )

    # A time limit holds while another solve has an engine that is needed late, and begins only when
    # the own engine is there.
    for solver in range(3):
        if not mine():
            continue

        long, short = Solve(0, large=True), Solve(solver, seconds=3)
        ended = threading.Timer(12, lambda: lib.on_nest_stop(long.job.h))
        ended.start()
        at_once(long, short)
        ended.cancel()
        in_time = short.took < long.took + 6 if solver == 0 else short.took < long.took - 2
        check(
            short.code >= 0 and in_time and not short.job.problem(),
            f"{NAMES[solver]} with 3 seconds beside a long solve of OpenNest2: {short.took:.1f} s, the long one {long.took:.1f} s {short.error} {short.job.problem()}",
        )

    sys.exit(t.bad)


if __name__ == "__main__":
    main()
