"""Several attempts of on_nest_solve with OpenNest2, and any order of the sheets: python attempts_test.py nfp_nest.so

The layouts are measured here, not by the core: parts placed, area of the sheets in use, largest rest behind one straight cut.
"""

import ctypes as C
import os
import subprocess
import sys
import threading
import time

Double, Int, Pointer = C.c_double, C.c_int, C.c_void_p
lib = C.CDLL(sys.argv[1])
lib.on_nest_create.restype = Pointer
failed = 0


class At(C.Structure):
    _fields_ = [(n, Double) for n in "m00 m01 m10 m11 tx ty tz".split()]


class Settings(C.Structure):
    _fields_ = [
        (n, Int)
        for n in "struct_size rotations placement seed mutation population generations attempts all_rotations exact_nfp use_holes simplify input_order tidy".split()
    ] + [(n, Double) for n in "spacing curve_tolerance rotation_limit".split()]


def settings(**changes):
    s = Settings(C.sizeof(Settings), 4, 1, 1, 10, 6, 3, 1, 1, 1, 1, 0, 0, 0, 0.0, 0.3, 360.0)

    for k, v in changes.items():
        setattr(s, k, v)

    return s


class Options(C.Structure):
    _fields_ = [
        (n, Int)
        for n in "struct_size solver rotations order use_holes tidy exact_fit seed generations placement mutation population all_rotations "
        "rounds starts poles compact fit threads mirror layout_search restarts".split()
    ] + [
        ("seconds", Double),
        ("spacing", Double),
        ("margin", Double),
        ("attempts", Int),
        ("sheet_order", Int),
        ("time_limit", Double),
    ]


def check(ok, text):
    global failed
    failed += not ok
    print("ok  " if ok else "FAIL", text)


def rect(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


class Job:
    def __init__(self, sheets, parts):
        """sheets: (w, h) or (w, h, set); parts: (outline, copies) or (outline, copies, batch)"""
        self.p, self.boxes, self.outlines, x = Pointer(lib.on_nest_create()), [], [], 0.0
        self.sets = []

        for w, h, *own in sheets:
            self.sets.append((*own, 0)[0])
            self.add(lib.on_nest_add_sheet, self.sets[-1:], rect(w, h, x, 7.0), ())
            self.boxes.append((x, 7.0, w, h))
            x += w + 10

        for rank, (outline, copies, *batch) in enumerate(parts):
            self.add(lib.on_nest_add_group, (*batch, 0)[:1], outline, (copies, 0, rank))
            self.outlines.append(outline)

        self.copies = sum(p[1] for p in parts)

    def add(self, f, before, ring, after):
        ring = ring + ring[:1]
        assert (
            f(
                self.p,
                *before,
                1,
                (Int * 1)(len(ring)),
                (Double * (3 * len(ring)))(*[v for x, y in ring for v in (x, y, 0.0)]),
                *after,
            )
            >= 0
        )

    def __del__(self):
        lib.on_nest_destroy(self.p)

    def solve(self, **changes):
        o = Options(C.sizeof(Options))
        lib.on_nest_options_default(0, C.byref(o))

        for k, v in (dict(tidy=0, population=6, generations=3, attempts=1) | changes).items():
            setattr(o, k, v)

        assert lib.on_nest_solve(self.p, C.byref(o)) >= 0

        return self.result()

    def result(self):
        """(sheet as given, x0, y0, x1, y1) of every copy"""
        n = self.copies
        group, sheet, at, pairs = (
            (Int * n)(),
            (Int * n)(),
            (At * n)(),
            (Int * (2 * len(self.boxes)))(),
        )
        lib.on_nest_result(self.p, n, group, sheet, at)
        lib.on_nest_result_sheets(self.p, len(self.boxes), pairs)
        out = []

        for g, s, m in zip(group, sheet, at):
            xs = [m.m00 * x + m.m01 * y + m.tx for x, y in self.outlines[g]]
            ys = [m.m10 * x + m.m11 * y + m.ty for x, y in self.outlines[g]]
            out.append(
                (
                    self.sets.index(pairs[2 * s]) + pairs[2 * s + 1] if s >= 0 else -1,
                    min(xs),
                    min(ys),
                    max(xs),
                    max(ys),
                )
            )

        return out

    def value(self, layout):
        """(parts left out, sheet area, -rest): less is better. Every part must lie on its sheet."""
        area = rest = 0.0

        for s in {b[0] for b in layout if b[0] >= 0}:
            x, y, w, h = self.boxes[s]
            on = [b[1:] for b in layout if b[0] == s]
            x0, y0, x1, y1 = (
                f(b[k] for b in on) for f, k in ((min, 0), (min, 1), (max, 2), (max, 3))
            )
            check(
                x0 > x - 1e-5 and y0 > y - 1e-5 and x1 < x + w + 1e-5 and y1 < y + h + 1e-5,
                f"parts lie on sheet {s}",
            )
            area += w * h
            rest = max(
                rest, w * h * max((x0 - x) / w, (x + w - x1) / w, (y0 - y) / h, (y + h - y1) / h)
            )

        return sum(b[0] < 0 for b in layout), round(area, 6), -round(rest, 1)


ell, tee = (
    [(0, 0), (40, 0), (40, 12), (12, 12), (12, 30), (0, 30)],
    [(0, 0), (36, 0), (36, 10), (23, 10), (23, 34), (13, 34), (13, 10), (0, 10)],
)
parts = [(ell, 7), (tee, 6), (rect(31, 17), 5), ([(0, 0), (33, 5), (9, 28)], 6)]

# The attempts run at the same time where there are cores. The layout does not depend on how many.
different = [(110, 90, 0)] * 3 + [(70, 60, 1), (110, 90, 1), (80, 120, 1), (150, 100, 1)]

if sys.argv[2:] == ["--layout"]:
    print(
        "layout",
        Job(different, [(*p, batch) for batch in (0, 1) for p in parts]).solve(
            attempts=5, sheet_order=1
        ),
        flush=True,
    )
    os._exit(0)

layouts = {
    n: subprocess.run(
        [sys.executable, "-B", __file__, sys.argv[1], "--layout"],
        env={**os.environ, "NFP_THREADS": str(n)},
        capture_output=True,
        text=True,
    ).stdout.splitlines()[-1]
    for n in (1, 2, 3, 8)
}
check(
    layouts[1].startswith("layout") and len(set(layouts.values())) == 1,
    "1, 2, 3 and 8 threads: the same layout",
)

# Four squares: one on each of the small sheets, or all on the large one, which is given last.
small_first, squares = [(70, 70)] * 4 + [(105, 105)], [(rect(50, 50), 4)]
given, free = (Job(small_first, squares).solve(sheet_order=k) for k in (0, 1))
check({b[0] for b in given} == {0, 1, 2, 3}, "given order: the four small sheets")
check({b[0] for b in free} == {4}, "free order: the large sheet, under its own number")

for order in (1, 2):
    check(
        Job(small_first, squares).solve(sheet_order=1, order=order)
        == Job(small_first, squares).solve(order=order),
        f"input order {order}: the sheets stay as given",
    )

job = Job([(105, 105), (210, 210)], squares)
check(
    {b[0] for b in job.solve(sheet_order=1)} == {0},
    "the small sheet stays where the large one is no gain",
)
# Never worse than one attempt, and the same again with the same seed.
gains = 0

for sheets in ([(110, 90)] * 6, [(70, 60), (110, 90), (80, 120), (150, 100), (90, 90), (110, 90)]):
    for seed in (1, 2, 3):
        job = Job(sheets, parts)
        one = job.value(job.solve(seed=seed))
        many = job.solve(seed=seed, attempts=4, sheet_order=1)
        check(
            job.value(many) <= one,
            f"{len(set(sheets))} sizes, seed {seed}: {job.value(many)} is not worse than {one}",
        )
        gains += job.value(many) < one
        check(
            Job(sheets, parts).solve(seed=seed, attempts=4, sheet_order=1) == many,
            "same seed, same layout",
        )

check(gains > 0, f"better in {gains} of 6")

# The regular rows of equal parts are tried in the first attempt only, and their layout stays when
# it is the best.
u = Job(
    [(1000, 700)] * 3,
    [([(0, 0), (163, 0), (163, 113), (130, 113), (130, 31), (33, 31), (33, 113), (0, 113)], 45)],
)
check(
    len({b[0] for b in u.solve(rotations=2, tidy=1, attempts=3)}) == 1,
    "three attempts: 45 equal parts in rows on one sheet",
)

# No number of attempts: three, but one for a very large job.
job = Job([(110, 90)] * 6, parts)
check(
    job.solve(attempts=0) == job.solve(attempts=3) != job.solve(attempts=1),
    "three attempts when no number is given",
)
job = Job([(400, 400)] * 2, [(rect(9, 9), 995), ([(0, 0), (9, 0), (0, 9)], 6)])
check(
    job.solve(attempts=0, generations=1) == job.solve(attempts=1, generations=1),
    "one attempt for more than 1000 copies",
)

# A stop during a later attempt keeps the best layout; the preview never falls behind the attempts
# before.
job, done = Job([(110, 90)] * 6, parts), []
one = job.value(job.solve())
thread = threading.Thread(target=lambda: done.append(job.solve(attempts=10**6)))
thread.start()
attempt, end, shown = Int(), time.time() + 60, 0

while time.time() < end and attempt.value < 3:
    lib.on_nest_progress(job.p, None, C.byref(attempt), None, None)
    time.sleep(0.005)

shown = lib.on_nest_live(job.p, job.copies, (Int * job.copies)(), (At * job.copies)())
lib.on_nest_stop(job.p)
thread.join(20)
check(done and job.value(done[0]) <= one, "a stop keeps the best layout so far")
check(shown == job.copies, "the preview shows a complete layout in later attempts")

# The time limit is one for all attempts. The first attempt is made in any case.
job, start = Job([(110, 90)] * 6, parts), time.time()
job.solve(attempts=10**6, generations=10**6, time_limit=2.0)
took = time.time() - start
check(took < 12, f"a limit of 2 s for a million attempts: {took:.1f} s")
start = time.time()
check(
    sum(b[0] >= 0 for b in job.solve(attempts=3, time_limit=0.001)) > 0,
    "a limit that is over at once still gives a layout",
)

# Collision left three squares in the middle of three sheets. The short search needs three sheets
# too, but leaves a larger rest.
for corner, taken in ((20, 1), (0, 0)):
    job = Job([(100, 100)] * 3, [(rect(60, 60), 3)])
    lib.on_nest_flatten(job.p, 0, (C.c_char * 256)())
    where = (Double * 3)(*[corner] * 3)
    lib.on_nest_set_result(job.p, 0, where, where, (Double * 3)(), (Int * 3)(0, 1, 2), 3)
    got = lib.on_nest_exact_fit(job.p, 0, C.byref(settings()), Double(0.0))
    lib.on_nest_assemble(job.p)
    check(
        got == taken,
        f"squares {corner} from the corner: the short search is {'' if taken else 'not '}taken",
    )
    check(job.value(job.result()) == (0, 30000, -4000), "the rest is as large as it can be")

# Every batch keeps its own best layout: together they are no worse than after one attempt, each of
# them.
two = [(110, 90, 0)] * 6 + [
    (70, 60, 1),
    (110, 90, 1),
    (80, 120, 1),
    (150, 100, 1),
    (90, 90, 1),
    (110, 90, 1),
]
job = Job(two, [(*p, batch) for batch in (0, 1) for p in parts])
half = job.copies // 2
one = job.solve()
many = job.solve(attempts=3, sheet_order=1)

for batch, name in enumerate(("first", "second")):
    was, now = (layout[batch * half : (batch + 1) * half] for layout in (one, many))
    check({b[0] // 6 for b in now if b[0] >= 0} == {batch}, f"{name} batch: on its own sheets")
    check(
        job.value(now) <= job.value(was),
        f"{name} batch: {job.value(now)} is not worse than {job.value(was)}",
    )

sys.exit(failed > 0)
