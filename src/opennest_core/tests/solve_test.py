"""on_nest_solve: every step of a nest in one call, with all three solvers.

    python src/opennest_core/tests/solve_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE

The core looks for the two other libraries in the folder of the first one, so all three are copied into one folder.
"""
import ctypes as C
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

NAMES = ["OpenNest2", "Collision", "Constructive"]
INTS = ("solver rotations order use_holes tidy exact_fit seed generations placement mutation population all_rotations rounds starts poles compact "
        "fit threads mirror layout_search restarts").split()
ERR_INPUT, ERR_SOLVE = -2000000000, -2000000001
failed = 0


class Options(C.Structure):
    _fields_ = [("struct_size", C.c_int), *((n, C.c_int) for n in INTS), ("seconds", C.c_double)]


class Placement(C.Structure):
    _fields_ = [(n, C.c_double) for n in "m00 m01 m10 m11 tx ty tz".split()]


def check(name, ok, detail=""):
    global failed
    failed += not ok
    print("ok   " if ok else "FAIL ", name, "" if ok else detail)


def rectangle(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h), (x, y)]


class Job:
    def __init__(self, lib):
        self.lib, self.job, self.copies = lib, lib.on_nest_create(), 0

    def __del__(self):
        self.lib.on_nest_destroy(self.job)

    def rings(self, rings):
        points = [v for r in rings for x, y in r for v in (x, y, 0.0)]
        return len(rings), (C.c_int * len(rings))(*map(len, rings)), (C.c_double * len(points))(*points)

    def sheet(self, *rings, set=0):
        assert self.lib.on_nest_add_sheet(self.job, set, *self.rings(rings)) >= 0

    def part(self, *rings, copies=1, rotations=0, batch=0):
        self.copies += copies
        assert self.lib.on_nest_add_group(self.job, batch, *self.rings(rings), copies, rotations, 0) >= 0

    def solve(self, options):
        return self.lib.on_nest_solve(self.job, C.byref(options))

    def error(self):
        return self.lib.on_nest_error(self.job).decode()

    def result(self):
        n = self.copies
        group, sheet, at = (C.c_int * n)(), (C.c_int * n)(), (Placement * n)()
        assert self.lib.on_nest_result(self.job, n, group, sheet, at) == n
        return [(group[i], sheet[i], *(getattr(at[i], f) for f, _ in Placement._fields_)) for i in range(n)]


def options(lib, solver, **changed):
    o = Options(struct_size=C.sizeof(Options))
    assert lib.on_nest_options_default(solver, C.byref(o)) == 0
    # no clock in the way of the same layout
    for name, value in ({"rounds": 600, "generations": 3, "restarts": 3, "threads": 1, "exact_fit": 0} | changed).items():
        setattr(o, name, value)
    return o


def small(lib, sheets=2):
    job = Job(lib)
    for _ in range(sheets):
        job.sheet(rectangle(600, 400))
    job.part(rectangle(200, 90), copies=9)
    job.part([(0, 0), (120, 0), (0, 90), (0, 0)], copies=6)
    return job


def load(file):
    lib = C.CDLL(file)
    lib.on_nest_create.restype = C.c_void_p
    lib.on_nest_error.restype = C.c_char_p
    for f in "destroy error add_sheet add_group solve result stop verdict progress".split():
        getattr(lib, "on_nest_" + f).argtypes = [C.c_void_p, *{"destroy": [], "error": [], "stop": [],
            "add_sheet": [C.c_int, C.c_int, C.c_void_p, C.c_void_p], "add_group": [C.c_int, C.c_int, C.c_void_p, C.c_void_p, C.c_int, C.c_int, C.c_int],
            "solve": [C.c_void_p], "result": [C.c_int, C.c_void_p, C.c_void_p, C.c_void_p], "verdict": [C.c_void_p] * 2, "progress": [C.c_void_p] * 4}[f]]
    lib.on_nest_stop.restype = lib.on_nest_destroy.restype = None
    return lib


class Engines(C.Structure):
    _fields_ = [("struct_size", C.c_int), ("reserved", C.c_int), *((n, C.c_void_p) for n in "np_nest np_cancel np_last_quality nc_solve nc_cancel nc_last_error".split())]


def elsewhere(core, physics):
    """Collision without its library in the folder of the core. Prints the result, or `missing`."""
    lib = load(core)
    if physics:
        engine = C.CDLL(physics)
        given = Engines(C.sizeof(Engines), 0, *(C.cast(getattr(engine, n), C.c_void_p) for n in ("np_nest", "np_cancel", "np_last_quality")))
        assert lib.on_set_engines(C.byref(given)) == 0
    job = small(lib)
    code = job.solve(options(lib, 1))
    print("missing" if code == ERR_SOLVE and "nest_physics" in job.error() else code)
    return 0


def main():
    folder = tempfile.mkdtemp()
    try:
        files = [shutil.copy(f, folder) for f in sys.argv[1:4]]
        lib = load(files[0])
        for solver, name in enumerate(NAMES):
            job = small(lib)
            o = options(lib, solver)
            left = job.solve(o)
            first = job.result()
            check(f"{name}: all parts are placed", left == 0 and all(p[1] >= 0 for p in first), f"{left} left out {job.error()}")
            overlaps = C.c_int(-1)
            check(f"{name}: no overlaps", lib.on_nest_verdict(job.job, C.byref(overlaps), None) == 0 and overlaps.value == 0, overlaps.value)
            check(f"{name}: a second solve of the job begins afresh", job.solve(o) == 0 and job.result() == first)
            check(f"{name}: another job, the same layout", (again := small(lib)).solve(o) == 0 and again.result() == first)
            other = options(lib, (solver + 1) % 3)
            check(f"{name}: then another solver", job.solve(other) == 0 and job.solve(o) == 0 and job.result() == first)

            # a struct that ends after `solver` leaves everything to the defaults
            short, whole = Options(struct_size=8, solver=solver, rotations=1, rounds=-7), Options(struct_size=C.sizeof(Options))
            lib.on_nest_options_default(solver, C.byref(whole))
            few = [Job(lib), Job(lib)]
            for j in few:
                j.sheet(rectangle(300, 200))
                j.part(rectangle(100, 90), copies=2)
            check(f"{name}: a shorter struct has the defaults", few[0].solve(short) == few[1].solve(whole) == 0 and
                  (solver == 2 or few[0].result() == few[1].result()), few[0].error())

            # batches: the second one gets a copy of the sheets
            job = Job(lib)
            job.sheet(rectangle(300, 200))
            for batch in (0, 1):
                job.part(rectangle(100, 90), copies=3, batch=batch)
            check(f"{name}: batches have their own sheets", job.solve(o) == 0 and [p[1] for p in job.result()] == [0] * 3 + [1] * 3, job.result())

            # parts left out
            job = Job(lib)
            job.sheet(rectangle(300, 200))
            job.part(rectangle(290, 190), copies=3)
            check(f"{name}: parts left out are counted", job.solve(o) == 2 and sorted(p[1] for p in job.result()) == [-1, -1, 0], job.error())

            # stop, before the solve and in the middle of it
            long = options(lib, solver, rounds=100000000, generations=100000000, restarts=0, seconds=60, exact_fit=1, layout_search=1)
            for wait in (None, 0.5):
                job = Job(lib)
                job.sheet(rectangle(1000, 700))
                for k in range(8):
                    job.part([(0, 0), (90 + 7 * k, 0), (70, 40 + 5 * k), (10, 80), (0, 0)], copies=12)
                if wait is None:
                    lib.on_nest_stop(job.job)
                else:
                    threading.Timer(wait, lib.on_nest_stop, [job.job]).start()
                started = time.monotonic()
                code = job.solve(long)
                took = time.monotonic() - started
                check(f"{name}: a stop {'before the solve' if wait is None else 'in the solve'} ends it soon", code >= 0 and took < 20, f"{took:.1f} s, {code}")

        empty = Job(lib)
        check("a job without parts is refused", empty.solve(options(lib, 0)) == ERR_INPUT and "Add sheets" in empty.error(), empty.error())
        job = small(lib)
        check("Collision with an order is refused", job.solve(options(lib, 1, order=1)) == ERR_INPUT and "order" in job.error(), job.error())
        check("no such solver", job.solve(options(lib, 7)) == ERR_INPUT, job.error())
        check("options without a size are refused", job.solve(Options()) == ERR_INPUT)

        # the engines elsewhere, each in a process of its own: a library that is loaded already would be found
        alone = Path(folder) / "alone"
        alone.mkdir()
        core = shutil.copy(files[0], alone)
        for where, cwd, physics in (("nowhere", alone, ""), ("in the working folder", folder, ""), ("given by the program", alone, files[1])):
            p = subprocess.run([sys.executable, "-B", str(Path(__file__).resolve()), "--elsewhere", core, physics], cwd=cwd, capture_output=True, text=True)
            check(f"an engine {where}", p.stdout.strip() == ("missing" if where == "nowhere" else "0"), p.stdout + p.stderr)
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    print("passed" if not failed else f"{failed} failed")
    return failed != 0


if __name__ == "__main__":
    sys.exit(elsewhere(*sys.argv[2:4]) if sys.argv[1] == "--elsewhere" else main())
