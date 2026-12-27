"""python cloud/cases.py ENGINE_FOLDER TEST_FOLDER OUT.jsonl [--jobs N] [--solver 0,1,2] [--match TEXT]: every case of batch_sheets_test.py on its own.

The cases come from the test itself, so that two versions of it can be compared row by row; each line of the result has the
row, the case, what is wrong, the sheets used and the seconds."""
import argparse
import contextlib
import ctypes as C
import io
import json
import multiprocessing
import sys
import time
from pathlib import Path

given = argparse.ArgumentParser()
given.add_argument("engines"); given.add_argument("tests"); given.add_argument("out")
given.add_argument("--jobs", type=int, default=4); given.add_argument("--solver", default="0,1,2"); given.add_argument("--match", default="")
given.add_argument("--quick", action="store_true")
given = given.parse_args()
sys.path.insert(0, given.tests)
sys.argv = ["x"] + [f"{given.engines}/{n}.so" for n in ("nfp_nest", "nest_physics", "nest_constructive")] + ["--quick"] * given.quick
import batch_sheets_test as test  # noqa: E402

real, lib, sheets_used = test.fault, None, 0


def cases():
    found = []
    test.fault = lambda lib, solver, **k: found.append((solver, k)) or ""
    with contextlib.redirect_stdout(io.StringIO()):
        test.main()
    return found


def start():
    global lib
    lib = test.load(sys.argv[1:4][0])
    lib.on_nest_batch_rows.argtypes = [C.c_void_p, C.c_int]
    result = test.Job.drawn_result

    def counted(self):
        global sheets_used
        r = result(self)
        sheets_used = len({p[2] for p in r[0] if p[2] >= 0})
        return r
    test.Job.drawn_result = counted


def one(case):
    global sheets_used
    solver, k = case
    sheets_used, begin = 0, time.monotonic()
    text = real(lib, solver, **k)
    return dict(solver=solver, **k, fault=text, used=sheets_used, seconds=round(time.monotonic() - begin, 2))


if __name__ == "__main__":
    todo = [c for c in cases() if str(c[0]) in given.solver.split(",") and given.match in str(c[1])]
    todo.sort(key=lambda c: (-c[1]["batches"], c[0]))
    begin = time.monotonic()
    with multiprocessing.Pool(given.jobs, start) as pool, Path(given.out).open("w") as out:
        for r in pool.imap_unordered(one, todo):
            print(json.dumps(r), file=out, flush=True)
    print(len(todo), "cases", round(time.monotonic() - begin), "s")
