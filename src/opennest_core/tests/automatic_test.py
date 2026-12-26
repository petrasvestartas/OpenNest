"""ON_SOLVER_AUTOMATIC: a quick search of NFP, then the solver that suits every batch, and the better layout stays.

    python src/opennest_core/tests/automatic_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE
"""
import shutil
import sys
import tempfile
import threading
import time

import solve_test as st
from solve_test import Job, box, check, load, options, rectangle

AUTOMATIC = 3
NFP, COLLISION, CONSTRUCTIVE = range(3)
ELL = [(0, 0), (160, 0), (160, 45), (45, 45), (45, 120), (0, 120)]
KITE = [(0, 0), (110, 25), (140, 120), (20, 90)]


def make(lib, copies, sheets=8, turn=0, batches=1):
    job = Job(lib)
    for _ in range(sheets):
        job.drawn_sheet(rectangle(600, 400), copies=1)
    for b in range(batches):
        job.drawn_part(ELL, copies=copies[b] if batches > 1 else copies, rotations=turn, batch=b)
        job.drawn_part(KITE, copies=copies[b] if batches > 1 else copies, rotations=turn, batch=b)
    return job


def solve(lib, job, **changed):
    """[(part, sheet, box)], {batch: solver}, messages"""
    left = job.solve(options(lib, AUTOMATIC, **changed))
    placed, sheets, messages = job.drawn_result()
    check("solved", left == sum(p[2] < 0 for p in placed), (left, job.error()))
    for part, copy, s, ring in placed:
        if s >= 0:
            (x0, y0, x1, y1), (X0, Y0, X1, Y1) = box(ring), box(sheets[s][0][0])
            if min(x0 - X0, y0 - Y0, X1 - x1, Y1 - y1) < -1e-4:
                check("every part lies on its sheet", False, (part, copy, s))
    return placed, {m[1]: m[2] for m in messages if m[0] == 5}, messages


def main():
    folder = tempfile.mkdtemp()
    try:
        lib = load([shutil.copy(f, folder) for f in sys.argv[1:4]][0])
        placed, by, messages = solve(lib, make(lib, 6))
        check("one sheet: Collision or the quick search", by[-1] in (NFP, COLLISION) and len({p[2] for p in placed}) == 1, messages)
        placed, by, messages = solve(lib, make(lib, 24))
        check("several sheets: Constructive or the quick search", by[-1] in (NFP, CONSTRUCTIVE) and len({p[2] for p in placed}) > 1, messages)
        check("the message names solver and sheets", messages[0][3].startswith("OpenNest") and f"{len({p[2] for p in placed})} sheets" in messages[0][3], messages)

        for copies in (6, 24):
            check(f"{copies} copies: the same seed, the same layout", solve(lib, make(lib, copies))[0] == solve(lib, make(lib, copies))[0])

        # every batch has its own solver, and its parts lie on sheets of their own
        placed, by, messages = solve(lib, make(lib, (5, 24), batches=2))
        sheets = [{p[2] for p in placed if p[0] // 2 == b} for b in (0, 1)]
        check("two batches", set(by) == {0, 1} and by[0] in (NFP, COLLISION) and by[1] in (NFP, CONSTRUCTIVE) and not sheets[0] & sheets[1] and
              len(sheets[0]) == 1 < len(sheets[1]), (messages, sheets))

        for order in (1, 2):
            by = solve(lib, make(lib, 6), order=order)[1]
            check(f"order {order}: never Collision", by[-1] in (NFP, CONSTRUCTIVE), by)
        check("parts turned over: never Collision", solve(lib, make(lib, 6), mirror=1)[1][-1] in (NFP, CONSTRUCTIVE))
        straight = [p for p in solve(lib, make(lib, 6, turn=1))[0] if p[2] >= 0]
        check("a part that may not turn does not", all(abs(p[3][1][1] - p[3][0][1] - (0 if p[0] == 0 else 25)) < 1e-9 for p in straight))

        # a part that fits nowhere is left out, the others are placed
        job = make(lib, 6)
        job.drawn_part(rectangle(900, 900))
        placed, _, messages = solve(lib, job)
        check("a part larger than the sheets is left out", [p[0] for p in placed if p[2] < 0] == [2], messages)

        # the time is one for everything
        for copies in (6, 24):
            start = time.monotonic()
            solve(lib, make(lib, copies), time_limit=3.0, restarts=0, rounds=4000)
            took = time.monotonic() - start
            print(f"      {copies} copies, 3 s: {took:.1f} s")
            check(f"{copies} copies: the time limit holds for everything", took < 12, took)       # wide, the computer may be busy

        # a stop during any step leaves the best layout so far
        for after in (0.2, 2.0):
            job = make(lib, 24)
            threading.Timer(after, lib.on_nest_stop, [job.job]).start()
            start = time.monotonic()
            placed = solve(lib, job, time_limit=60.0, restarts=0)[0]
            check(f"stop after {after} s", time.monotonic() - start < after + 15 and len(placed) == 48, time.monotonic() - start)
        check("then again without a stop", solve(lib, make(lib, 6))[1])
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    print("passed" if not st.failed else f"{st.failed} failed")
    return st.failed != 0


if __name__ == "__main__":
    sys.exit(main())
