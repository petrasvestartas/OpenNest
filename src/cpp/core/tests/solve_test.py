"""on_nest_solve: every step of a nest in one call, with all three solvers.

    python src/cpp/core/tests/solve_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE [--part 1/4]

The core looks for the two other libraries in the folder of the first one, so all three are copied into one folder.
"""

import ctypes as C
import math
import random
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from shares import mine

NAMES = ["OpenNest2", "Collision", "Constructive"]
INTS = (
    "solver rotations order use_holes tidy exact_fit seed generations placement mutation population all_rotations rounds starts poles compact "
    "fit threads mirror layout_search restarts"
).split()
ERR_INPUT, ERR_SOLVE = -2000000000, -2000000001
failed = 0


class Options(C.Structure):
    _fields_ = [
        ("struct_size", C.c_int),
        *((n, C.c_int) for n in INTS),
        *((n, C.c_double) for n in ("seconds", "spacing", "margin")),
        ("attempts", C.c_int),
        ("sheet_order", C.c_int),
        ("time_limit", C.c_double),
        ("fewer_sheets", C.c_int),
        ("reserved", C.c_int),
        *((n, C.c_int) for n in ("max_sheets", "edge_angles", "strip", "angle_count")),
        ("angles", C.POINTER(C.c_double)),
        ("start_angles", C.c_int),
    ]


class Message(C.Structure):
    _fields_ = [
        ("struct_size", C.c_int),
        ("code", C.c_int),
        ("number", C.c_int),
        ("count", C.c_int),
        ("text", C.c_char_p),
    ]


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
        return (
            len(rings),
            (C.c_int * len(rings))(*map(len, rings)),
            (C.c_double * len(points))(*points),
        )

    def sheet(self, *rings, set=0):
        assert self.lib.on_nest_add_sheet(self.job, set, *self.rings(rings)) >= 0

    def part(self, *rings, copies=1, rotations=0, batch=0):
        self.copies += copies
        assert (
            self.lib.on_nest_add_group(self.job, batch, *self.rings(rings), copies, rotations, 0)
            >= 0
        )

    def solve(self, options):
        return self.lib.on_nest_solve(self.job, C.byref(options))

    def drawn_sheet(self, *rings, copies=0, set=0):
        return self.lib.on_nest_add_sheet_drawn(self.job, set, *self.rings(rings), copies)

    def drawn_part(self, *rings, copies=1, rotations=0, batch=0, rank=0):
        self.copies += copies
        self.parts = getattr(self, "parts", []) + [rings]

        return self.lib.on_nest_add_part_drawn(
            self.job, batch, *self.rings(rings), copies, rotations, rank
        )

    def drawn_result(self):
        """[(part, copy, sheet, outline where it lies)], [(sheet rings, problem)], [(code, number, count, text)]"""
        n = self.copies
        part, copy, sheet, at = (C.c_int * n)(), (C.c_int * n)(), (C.c_int * n)(), (Placement * n)()
        assert self.lib.on_nest_result_drawn(self.job, n, part, copy, sheet, at) == n
        placed = [
            (
                part[i],
                copy[i],
                sheet[i],
                [
                    (
                        at[i].m00 * x + at[i].m01 * y + at[i].tx,
                        at[i].m10 * x + at[i].m11 * y + at[i].ty,
                    )
                    for x, y in self.parts[part[i]][0]
                ],
            )
            for i in range(n)
        ]
        total = (C.c_int * 3)()
        assert self.lib.on_nest_sheets_drawn(self.job, total, None, None, None, None) == 0
        counts, sizes, xyz, problem = (
            (C.c_int * total[0])(),
            (C.c_int * total[1])(),
            (C.c_double * (3 * total[2]))(),
            (C.c_int * total[0])(),
        )
        assert self.lib.on_nest_sheets_drawn(self.job, total, counts, sizes, xyz, problem) == 0
        points, size, sheets = iter(zip(xyz[::3], xyz[1::3])), iter(sizes), []

        for count, bad in zip(counts, problem):
            sheets.append(([[next(points) for _ in range(next(size))] for _ in range(count)], bad))

        m, messages = Message(struct_size=C.sizeof(Message)), []

        for i in range(self.lib.on_nest_message(self.job, 0, None)):
            self.lib.on_nest_message(self.job, i, C.byref(m))
            messages.append((m.code, m.number, m.count, m.text.decode()))

        return placed, sheets, messages

    def error(self):
        return self.lib.on_nest_error(self.job).decode()

    def result(self):
        n = self.copies
        group, sheet, at = (C.c_int * n)(), (C.c_int * n)(), (Placement * n)()
        assert self.lib.on_nest_result(self.job, n, group, sheet, at) == n

        return [
            (group[i], sheet[i], *(getattr(at[i], f) for f, _ in Placement._fields_))
            for i in range(n)
        ]


def options(lib, solver, **changed):
    o = Options(struct_size=C.sizeof(Options))
    assert lib.on_nest_options_default(solver, C.byref(o)) == 0

    # no clock in the way of the same layout
    for name, value in (
        {"rounds": 600, "generations": 3, "restarts": 3, "threads": 1, "exact_fit": 0} | changed
    ).items():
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

    for f in "destroy error add_sheet add_group add_sheet_drawn add_part_drawn result_drawn sheets_drawn message solve result stop verdict progress".split():
        getattr(lib, "on_nest_" + f).argtypes = [
            C.c_void_p,
            *{
                "destroy": [],
                "error": [],
                "stop": [],
                "add_sheet": [C.c_int, C.c_int, C.c_void_p, C.c_void_p],
                "add_group": [C.c_int, C.c_int, C.c_void_p, C.c_void_p, C.c_int, C.c_int, C.c_int],
                "add_sheet_drawn": [C.c_int, C.c_int, C.c_void_p, C.c_void_p, C.c_int],
                "add_part_drawn": [
                    C.c_int,
                    C.c_int,
                    C.c_void_p,
                    C.c_void_p,
                    C.c_int,
                    C.c_int,
                    C.c_int,
                ],
                "result_drawn": [C.c_int] + [C.c_void_p] * 4,
                "sheets_drawn": [C.c_void_p] * 5,
                "message": [C.c_int, C.c_void_p],
                "solve": [C.c_void_p],
                "result": [C.c_int, C.c_void_p, C.c_void_p, C.c_void_p],
                "verdict": [C.c_void_p] * 2,
                "progress": [C.c_void_p] * 4,
            }[f],
        ]

    lib.on_nest_stop.restype = lib.on_nest_destroy.restype = None

    return lib


class Engines(C.Structure):
    _fields_ = [
        ("struct_size", C.c_int),
        ("reserved", C.c_int),
        *(
            (n, C.c_void_p)
            for n in "np_nest np_cancel np_last_quality nc_solve nc_cancel nc_last_error".split()
        ),
    ]


def elsewhere(core, physics):
    """Collision without its library in the folder of the core. Prints the result, or `missing`."""
    lib = load(core)

    if physics:
        engine = C.CDLL(physics)
        given = Engines(
            C.sizeof(Engines),
            0,
            *(
                C.cast(getattr(engine, n), C.c_void_p)
                for n in ("np_nest", "np_cancel", "np_last_quality")
            ),
        )
        assert lib.on_set_engines(C.byref(given)) == 0

    job = small(lib)
    code = job.solve(options(lib, 1))
    print("missing" if code == ERR_SOLVE and "nest_physics" in job.error() else code)

    return 0


def box(points):
    return (
        min(x for x, _ in points),
        min(y for _, y in points),
        max(x for x, _ in points),
        max(y for _, y in points),
    )


def distance(a, b):
    """Of two upright rectangles, over the corner too; below 0 = they overlap."""
    x, y = max(a[0] - b[2], b[0] - a[2]), max(a[1] - b[3], b[1] - a[3])

    return math.hypot(x, y) if x > 0 and y > 0 else max(x, y)


def drawn(lib):
    for solver, name in enumerate(NAMES):
        if not mine():
            continue

        # rectangles in quarter turns: every distance can be read from the boxes
        for spacing, margin in ((0, -1), (6, -1), (6, 20), (6, 1), (6, 0)):
            job = Job(lib)
            first, second = (
                job.drawn_sheet(rectangle(400, 300), rectangle(40, 40, 180, 130), copies=2),
                job.drawn_sheet(rectangle(300, 300, 1000), copies=0),
            )
            job.drawn_part(rectangle(120, 80), copies=14)
            job.drawn_part(rectangle(60, 50), copies=9)
            left = job.solve(options(lib, solver, rotations=4, spacing=spacing, margin=margin))
            placed, sheets, messages = job.drawn_result()
            edge = spacing if margin < 0 else margin
            boxes = [(s, box(p)) for _, _, s, p in placed]
            near = min(
                (distance(a, b) for i, (s, a) in enumerate(boxes) for t, b in boxes[:i] if s == t),
                default=9e9,
            )
            frame, hole = 9e9, 9e9

            for s, b in boxes:
                f = box(sheets[s][0][0])
                frame = min(frame, b[0] - f[0], b[1] - f[1], f[2] - b[2], f[3] - b[3])

                for h in sheets[s][0][1:]:
                    hole = min(hole, distance(b, box(h)))

            case = f"{name}, spacing {spacing}, margin {margin}"
            check(
                f"{case}: all parts, as many sheets as needed",
                (first, second, left) == (0, 2, 0) and not messages,
                (first, second, left, messages, job.error()),
            )
            check(
                f"{case}: the distances are kept",
                near > spacing - 1e-3 and frame > edge - 1e-3 and hole > edge - 1e-3,
                (near, frame, hole),
            )
            apart = min(
                (
                    distance(box(a[0][0]), box(b[0][0]))
                    for i, a in enumerate(sheets)
                    for b in sheets[:i]
                    if a[0] != b[0]
                ),
                default=9e9,
            )
            check(f"{case}: no sheet lies on another one", apart > 0, apart)
            check(
                f"{case}: copies are numbered",
                [c for p, c, _, _ in placed] == [*range(14), *range(9)],
            )

        # a sheet too small for the margin, one with a hole that fills it, one part too many
        job = Job(lib)
        job.drawn_sheet(rectangle(30, 30), copies=1)
        job.drawn_sheet(rectangle(300, 200, 100), copies=1)
        job.drawn_part(rectangle(250, 150), copies=2)
        left = job.solve(options(lib, solver, margin=20))
        placed, sheets, messages = job.drawn_result()
        check(
            f"{name}: what a user should know",
            left == 1
            and sorted(p[2] for p in placed) == [-1, 1]
            and [s[1] for s in sheets] == [1, 0]
            and [m[:3] for m in messages] == [(1, 0, 1), (2, 0, 1)]
            and all(m[3].endswith(".") for m in messages),
            (left, messages, job.error()),
        )

        # three batches on two sets: the third one gets a copy of the last set, beside all
        job = Job(lib)

        for set in (0, 1):
            job.drawn_sheet(rectangle(300, 200, 0, 1000 * set), set=set)

        for batch in range(3):
            job.drawn_part(rectangle(180, 150), copies=2, batch=batch)

        left = job.solve(options(lib, solver, margin=15, spacing=4))
        placed, sheets, messages = job.drawn_result()
        used = [{p[2] for p in placed if p[0] == b} for b in range(3)]
        apart = min(
            distance(box(a[0][0]), box(b[0][0])) for i, a in enumerate(sheets) for b in sheets[:i]
        )
        inside = all(
            0 <= p[2] < len(sheets) and distance(box(p[3]), box(sheets[p[2]][0][0])) < -100
            for p in placed
        )
        check(
            f"{name}: batches of drawn parts have their own sheets",
            left == 0
            and [len(u) for u in used] == [2] * 3
            and len(set_of(used)) == 6
            and apart > 0
            and inside,
            (left, used, apart, inside),
        )

        # every part keeps the margin of the sheet of its own batch, whichever attempt is the best
        off = []

        for seed in range(1, 7):
            job = Job(lib)
            job.drawn_sheet(rectangle(640, 440))

            for batch in range(3):
                for p in quarters(10 * seed + batch, 4, 4):
                    job.drawn_part(p, batch=batch)

            left = job.solve(options(lib, solver, margin=15, spacing=4, seed=seed, fewer_sheets=0))
            placed, sheets, _ = job.drawn_result()
            batch_on = {}

            for p in placed:
                s, q = box(sheets[p[2]][0][0]), box(p[3])
                far = max(s[0] + 15 - q[0], s[1] + 15 - q[1], q[2] - s[2] + 15, q[3] - s[3] + 15)

                if (
                    left
                    or p[2] < 0
                    or far > 1e-3
                    or batch_on.setdefault(p[2], p[0] // 16) != p[0] // 16
                ):
                    off.append((seed, p[:3], round(far, 3)))

        check(
            f"{name}: batches with a margin, every part on a sheet of its batch", not off, off[:3]
        )


def wrong_drawings(lib):
    job = Job(lib)
    job.drawn_sheet(rectangle(30, 30))
    job.drawn_part(rectangle(5, 5))
    check(
        "no usable sheet is an error",
        job.solve(options(lib, 0, margin=20)) == ERR_INPUT
        and "No sheet can be used" in job.error(),
        job.error(),
    )
    check("then with a smaller margin", job.solve(options(lib, 0, margin=2)) == 0, job.error())
    check(
        "drawn and other parts do not mix",
        lib.on_nest_add_group(job.job, 0, *job.rings([rectangle(5, 5)]), 1, 0, 0) == ERR_INPUT,
    )
    check(
        "an outline of two points is refused", job.drawn_part([(0, 0), (1, 0), (0, 0)]) == ERR_INPUT
    )


def turned(points):
    """Direction of the first edge in degrees, 0 to 360."""
    (x0, y0), (x1, y1) = points[:2]

    return round(math.degrees(math.atan2(y1 - y0, x1 - x0)), 3) % 360


def little_time(solver):
    """For a job where the search for fewer sheets has nothing to find and would do all of its work, about 30 seconds."""
    return {"restarts": 0, "seconds": 5} if solver == 2 else {"time_limit": 5}


def max_sheets(lib):
    for solver, name in enumerate(NAMES):
        if not mine():
            continue

        job = Job(lib)
        job.drawn_sheet(rectangle(10, 10), copies=1)
        job.drawn_sheet(rectangle(300, 200, 100), copies=3)
        job.drawn_part(rectangle(200, 150), copies=3)
        left = job.solve(options(lib, solver, max_sheets=2, margin=5, **little_time(solver)))
        used = sorted({p[2] for p in job.drawn_result()[0]})
        check(
            f"{name}: at most two of the sheets that can be used",
            left == 1 and used == [-1, 1, 2],
            (left, used, job.error()),
        )


def angles(lib):
    triangle = [(0, 0), (120, 0), (30, 70), (0, 0)]

    def angles_of(changed, number=0, solver=2):
        job = Job(lib)
        job.drawn_sheet(rectangle(700, 500))
        job.drawn_part(triangle, copies=12, rotations=number)
        left = job.solve(options(lib, solver, **changed))
        check(
            f"{NAMES[solver]}, {sorted(changed)}, own number {number}: all are placed",
            left == 0,
            (left, job.error()),
        )

        return {turned(p[3]) for p in job.drawn_result()[0]}

    few = (C.c_double * 3)(0, 37, 180)
    found = angles_of({"angles": few, "angle_count": 3})
    check("Constructive: only the angles of the list", found <= {0, 37, 180}, found)
    found = angles_of({"angles": few, "angle_count": 3}, 4)
    check("Constructive: a part with its own number keeps it", found <= {0, 90, 180, 270}, found)
    edges = {
        round(q + e, 3) % 360
        for q in range(0, 360, 90)
        for e in (0, turned(triangle[1:]), turned(triangle[2:]))
    }
    edges |= {
        round(-e + q, 3) % 360
        for q in range(0, 360, 90)
        for e in (turned(triangle[1:]), turned(triangle[2:]))
    }

    for solver in (0, 2):
        found = angles_of({"edge_angles": 1, "rotations": 4, "tidy": 0}, solver=solver)
        check(
            f"{NAMES[solver]}: quarter turns and the directions of the edges",
            all(min(abs(f - e) for e in edges | {360}) < 0.01 for f in found),
            found - edges,
        )


def angles_of_groups(lib):
    """The search which parts share a sheet: with edge angles steps are no limit, half turns and the number of a part are."""

    for solver in (0, 2):
        for steps, number, free in ((4, 0, True), (2, 0, False), (4, 4, False)):
            if not mine():
                continue

            job = Job(lib)
            job.drawn_sheet(rectangle(600, 400), copies=12)

            for p in quarters(1, 4, 0):
                job.drawn_part(p, rotations=number)

            left = job.solve(
                options(
                    lib,
                    solver,
                    rotations=steps,
                    edge_angles=1,
                    attempts=1,
                    **({} if free else little_time(solver)),
                )
            )
            layout = job.drawn_result()[0]
            used = len({p[2] for p in layout if p[2] >= 0})
            allowed = number or steps
            exact = all(
                abs(t * allowed / 360 - round(t * allowed / 360)) < 1e-5
                for t in (
                    math.degrees(
                        math.atan2(b[1] - a[1], b[0] - a[0]) - math.atan2(d[1] - c[1], d[0] - c[0])
                    )
                    for part, _, _, (a, b, *_) in layout
                    for c, d, *_ in job.parts[part]
                )
            )
            check(
                f"{NAMES[solver]}, edge angles, rotations {steps}, own number {number}: {used} sheets",
                left == 0 and (used <= 5 if free else exact or number == 0),
                (left, used, exact),
            )


def strips(lib):
    for strip in (1, 2):
        job = Job(lib)
        job.drawn_sheet(rectangle(*((3000, 200) if strip == 1 else (200, 3000))), copies=1)
        job.drawn_part(rectangle(90, 60), copies=12)
        left = job.solve(options(lib, 2, strip=strip, rotations=4))
        length = max(box(p[3])[strip + 1] for p in job.drawn_result()[0])
        check(
            f"Constructive: a strip, length in {'xy'[strip - 1]}",
            left == 0 and length < 420,
            (left, length, job.error()),
        )


def typed_second(lib):
    # a second is not enough for the search for exact rows, whatever the computer
    for solver in (1, 2):
        job = Job(lib)
        job.drawn_sheet(rectangle(400, 300), copies=1)

        for i in range(30):
            wave = [
                ((20 + i) * (1 + 0.3 * math.sin(3 * t + i)), t)
                for t in (math.pi * k / 20 for k in range(40))
            ]
            job.drawn_part(
                [(r * math.cos(t), r * math.sin(t)) for r, t in wave + wave[:1]], copies=6
            )

        limit = {"time_limit": 1} if solver == 1 else {"seconds": 1, "restarts": 0}
        job.solve(options(lib, solver, exact_fit=1, rounds=100, **limit))
        said = [m[3] for m in job.drawn_result()[2] if m[0] == 4]
        check(
            f"{NAMES[solver]}: a typed time ends the search after the solve, and a message says so",
            len(said) == 1 and "time given" in said[0],
            said,
        )


def quarters(seed, sheets, steps):
    """Four convex parts of every full sheet of 600 x 400, turned: by any angle or in steps."""
    r, parts = random.Random(seed), []

    for _ in range(sheets):
        a, b, c, d = [r.uniform(0.3, 0.7) for _ in range(4)]
        x, y = 600 * (a + c) / 2, 400 * (b + d) / 2

        for p in (
            [(0, 0), (600 * a, 0), (x, y), (0, 400 * d)],
            [(600 * a, 0), (600, 0), (600, 400 * b), (x, y)],
            [(x, y), (600, 400 * b), (600, 400), (600 * c, 400)],
            [(0, 400 * d), (x, y), (600 * c, 400), (0, 400)],
        ):
            turn = 2 * math.pi * r.randrange(steps) / steps if steps else r.uniform(0, 2 * math.pi)
            m = [sum(v) / 4 for v in zip(*p)]
            p = [((u - m[0]) * 0.998 + m[0], (v - m[1]) * 0.998 + m[1]) for u, v in p]
            p = [
                (u * math.cos(turn) - v * math.sin(turn), u * math.sin(turn) + v * math.cos(turn))
                for u, v in p
            ]
            parts.append([*p, p[0]])

    r.shuffle(parts)

    return parts


def apart(p, q):
    """The largest gap of two convex outlines over the directions of their edges; below 0 = they overlap by that."""
    gaps = []

    for ring in (p, q):
        for (ax, ay), (bx, by) in zip(ring, ring[1:]):
            n = math.hypot(bx - ax, by - ay)
            u, v = [[((by - ay) * x - (bx - ax) * y) / n for x, y in o] for o in (p, q)]
            gaps.append(max(min(v) - max(u), min(u) - max(v)))

    return max(gaps)


def few(lib, solver, seed=1, **changed):
    """A job with four parts to a sheet and its layout."""
    job = Job(lib)
    job.drawn_sheet(rectangle(600, 400), copies=12)

    for p in quarters(seed, 4, 0):
        job.drawn_part(p)

    o = options(lib, solver, rotations=0, attempts=2, **changed)
    assert job.solve(o) == 0, job.error()

    return job, o, repr(job.result())


def few_parts(lib):
    for solver, name in enumerate(NAMES):
        if not mine():
            continue

        # the limit by work counts from the beginning of every solve
        alone = subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve()), "--few", str(solver), lib._name],
            capture_output=True,
            text=True,
        )
        job, o, first = few(lib, solver)
        found = [first, repr(job.result()) if job.solve(o) == 0 else ""]
        few(lib, (solver + 1) % 3, 2)
        found.append(few(lib, solver)[2])
        few(lib, solver, 3, **({"restarts": 0, "seconds": 2} if solver == 2 else {"time_limit": 2}))
        found.append(few(lib, solver)[2])
        check(
            f"{name}, few parts a sheet: the first solve of a process, the same job again, and after other jobs with other limits",
            set(found) == {alone.stdout.strip()},
            (len(set(found)), alone.stderr[-300:]),
        )

        for seed, steps in ((1, 0), (2, 0), (3, 4)):

            def nest(**changed):
                job = Job(lib)
                job.drawn_sheet(rectangle(600, 400), copies=12)

                for p in quarters(seed, 4, steps):
                    job.drawn_part(p)

                started = time.monotonic()
                left = job.solve(options(lib, solver, rotations=steps, attempts=2, **changed))

                return job, left, time.monotonic() - started

            (plain, left_plain, _), (job, left, _) = nest(fewer_sheets=0), nest()
            before, placed = plain.drawn_result()[0], job.drawn_result()[0]
            used = [len({p[2] for p in layout if p[2] >= 0}) for layout in (before, placed)]
            case = (
                f"{name}, few parts a sheet, {'steps of 90' if steps else 'any angle'}, seed {seed}"
            )
            check(
                f"{case}: {used[0]} -> {used[1]} sheets",
                left == 0 and used[1] <= used[0] and used[1] <= 5,
                (left_plain, left, used, job.error()),
            )
            inside = all(
                -1e-3 <= x <= 600.001 and -1e-3 <= y <= 400.001 for p in placed for x, y in p[3]
            )
            near = min(
                apart(a[3], b[3]) for i, a in enumerate(placed) for b in placed[:i] if a[2] == b[2]
            )
            check(
                f"{case}: a valid layout",
                inside and near > -1e-3 and not job.drawn_result()[2],
                (inside, near),
            )
            turned = [
                math.atan2(b[1] - a[1], b[0] - a[0]) - math.atan2(d[1] - c[1], d[0] - c[0])
                for part, _, _, (a, b, *_) in placed
                for c, d, *_ in job.parts[part]
            ]
            check(
                f"{case}: turned as allowed",
                not steps
                or all(abs(t * 2 / math.pi - round(t * 2 / math.pi)) < 1e-6 for t in turned),
            )

            if seed == 1:
                check(f"{case}: the same layout again", nest()[0].result() == job.result())

        if solver == 2:
            check(
                "Constructive: by default it keeps its 10 seconds, the search comes on top",
                options(lib, 2).seconds == 0 and nest(restarts=0)[2] > 9.5,
            )

        # a given time limit holds for the search too
        limit = (
            {"restarts": 0, "seconds": 4}
            if solver == 2
            else {"time_limit": 4, "generations": 100000}
        )

        if solver != 1:
            job, left, took = nest(**limit)
            check(
                f"{name}, few parts a sheet: 4 seconds hold",
                left == 0 and took < 8,
                f"{took:.1f} s, {left} left out",
            )


def nothing_to_save(lib):
    """By area two never share a sheet, or only their shape forbids it."""

    for w, h in ((500, 300), (410, 210)):
        if not mine():
            continue

        job = Job(lib)
        job.drawn_sheet(rectangle(600, 400), copies=130)
        job.drawn_part(rectangle(w, h), copies=130)
        started = time.process_time()
        left = job.solve(options(lib, 2, rotations=4))
        took = time.process_time() - started
        check(
            f"130 parts of {w} x {h}, one a sheet: the search ends soon",
            left == 0 and took < 30,
            f"{took:.1f} s, {left} left out",
        )


class NcParams(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in "struct_size max_sheets beam_width branch_parts position_limit restarts workers seed rotations flags".split()
    ] + [(n, C.c_double) for n in ("time_limit", "scan_step", "scale")]


NC_LAYOUT_SEARCH, NC_GO_ON = 8192, 524288
SOLVE = C.CFUNCTYPE(
    C.c_int,
    C.c_void_p,
    C.c_int,
    *[C.c_void_p] * 4,
    C.c_int,
    C.c_void_p,
    C.c_void_p,
    C.c_int,
    *[C.c_void_p] * 3,
    C.c_int,
    C.c_double,
    C.c_double,
    C.POINTER(NcParams),
    C.c_void_p,
    C.c_int,
    C.c_void_p,
)


def typed_time(lib, constructive):
    """Few parts to a sheet and a typed time: the solve is one solve. The search between its parts does not make it start again."""
    engine, calls = C.CDLL(constructive), []
    engine.nc_solve.argtypes, engine.nc_solve.restype = SOLVE._argtypes_, C.c_int

    @SOLVE
    def solve(*a):
        p = a[16].contents

        if (
            p.flags & NC_LAYOUT_SEARCH
        ):  # not the fills of single sheets, which the search over the sheets asks for
            calls.append((p.time_limit, bool(p.flags & NC_GO_ON)))

        return engine.nc_solve(*a)

    given = Engines(
        C.sizeof(Engines),
        0,
        None,
        None,
        None,
        C.cast(solve, C.c_void_p),
        C.cast(engine.nc_cancel, C.c_void_p),
        C.cast(engine.nc_last_error, C.c_void_p),
    )
    assert lib.on_set_engines(C.byref(given)) == 0

    try:
        for case, w, h in (
            ("by area no sheet can be saved", 290, 390),
            ("one more could be saved by area", 410, 210),
        ):
            if not mine():
                continue

            sheets = []

            for search in (0, 1):
                calls.clear()
                job = Job(lib)
                job.drawn_sheet(rectangle(600, 400), copies=12)
                job.drawn_part(rectangle(w, h), copies=5)
                left = job.solve(
                    options(lib, 2, rotations=4, restarts=0, seconds=6, fewer_sheets=search)
                )
                sheets.append((left, len({p[2] for p in job.drawn_result()[0]})))

            check(
                f"Constructive, typed time, {case}: no more sheets than without the search",
                sheets[1] <= sheets[0],
                sheets,
            )
            check(
                f"Constructive, typed time, {case}: after the search the solve goes on from its layout",
                [c[1] for c in calls] == [False] + [True] * (len(calls) - 1),
                calls,
            )

            if h == 390:
                check(
                    f"Constructive, typed time, {case}: the solve gets all of it",
                    len(calls) == 2 and sum(c[0] for c in calls) > 0.9 * 6,
                    calls,
                )
    finally:
        given.nc_solve = C.cast(
            engine.nc_solve, C.c_void_p
        )  # null would leave the function above, which ends here
        lib.on_set_engines(C.byref(given))


def one_sheet_less(lib):
    """Twelve parts with round corners fill three sheets exactly; the search has to be asked for it."""
    ring = [
        (
            x + 20 * math.cos(math.radians(turn + 15 * k)),
            y + 20 * math.sin(math.radians(turn + 15 * k)),
        )
        for x, y, turn in ((280, 20, -90), (280, 180, 0), (20, 180, 90), (20, 20, 180))
        for k in range(7)
    ]

    for solver in (1, 2):
        job = Job(lib)
        job.drawn_sheet(rectangle(600, 400), copies=6)
        job.drawn_part(ring, copies=12)
        left = job.solve(options(lib, solver, exact_fit=1))
        used = {p[2] for p in job.drawn_result()[0]}
        check(
            f"{NAMES[solver]}: all placed, and then on one sheet less",
            left == 0 and len(used) == 3,
            (left, used, job.error()),
        )


def many_equal(lib):
    """Of parts that lie on one sheet nothing can be saved but rest: many equal ones are laid in rows for it, a few are not."""
    u = [(0, 0), (160, 0), (160, 110), (130, 110), (130, 28), (30, 28), (30, 110), (0, 110), (0, 0)]

    for copies in (45, 5):
        used, layouts = [], []

        for exact_fit in (0, 1):
            job = Job(lib)
            job.drawn_sheet(rectangle(1000, 700))
            job.drawn_part(u, copies=copies, rotations=2)
            left = job.solve(options(lib, 1, exact_fit=exact_fit, spacing=3))
            layouts.append(job.drawn_result()[0])
            boxes = [box(p[3]) for p in layouts[-1]]
            used.append(min(max(b[2] for b in boxes) / 1000, max(b[3] for b in boxes) / 700))
            check(
                f"Collision, {copies} equal parts, exact_fit {exact_fit}: all on one sheet",
                left == 0 and {p[2] for p in layouts[-1]} == {0},
                (left, job.error()),
            )

        if copies == 45:
            check(
                "Collision: 45 equal parts in rows leave a larger rest",
                used[1] < used[0] - 0.02,
                used,
            )
        else:
            check("Collision: 5 equal parts are not tried in rows", layouts[0] == layouts[1], used)


def set_of(sets):
    return set().union(*sets)


def every_solver(lib):
    for solver, name in enumerate(NAMES):
        if not mine():
            continue

        job = small(lib)
        o = options(lib, solver)
        left = job.solve(o)
        first = job.result()
        check(
            f"{name}: all parts are placed",
            left == 0 and all(p[1] >= 0 for p in first),
            f"{left} left out {job.error()}",
        )
        overlaps = C.c_int(-1)
        check(
            f"{name}: no overlaps",
            lib.on_nest_verdict(job.job, C.byref(overlaps), None) == 0 and overlaps.value == 0,
            overlaps.value,
        )
        check(
            f"{name}: a second solve of the job begins afresh",
            job.solve(o) == 0 and job.result() == first,
        )
        check(
            f"{name}: another job, the same layout",
            (again := small(lib)).solve(o) == 0 and again.result() == first,
        )
        other = options(lib, (solver + 1) % 3)
        check(
            f"{name}: then another solver",
            job.solve(other) == 0 and job.solve(o) == 0 and job.result() == first,
        )

        # a struct that ends after `solver` leaves everything to the defaults
        short, whole = (
            Options(struct_size=8, solver=solver, rotations=1, rounds=-7),
            Options(struct_size=C.sizeof(Options)),
        )
        lib.on_nest_options_default(solver, C.byref(whole))
        two = [Job(lib), Job(lib)]

        for j in two:
            j.sheet(rectangle(300, 200))
            j.part(rectangle(100, 90), copies=2)

        check(
            f"{name}: a shorter struct has the defaults",
            two[0].solve(short) == two[1].solve(whole) == 0
            and (solver == 2 or two[0].result() == two[1].result()),
            two[0].error(),
        )

        # batches: the second one gets a copy of the sheets
        job = Job(lib)
        job.sheet(rectangle(300, 200))

        for batch in (0, 1):
            job.part(rectangle(100, 90), copies=3, batch=batch)

        check(
            f"{name}: batches have their own sheets",
            job.solve(o) == 0 and [p[1] for p in job.result()] == [0] * 3 + [1] * 3,
            job.result(),
        )

        # parts left out
        job = Job(lib)
        job.sheet(rectangle(300, 200))
        job.part(rectangle(290, 190), copies=3)
        check(
            f"{name}: parts left out are counted",
            job.solve(o) == 2 and sorted(p[1] for p in job.result()) == [-1, -1, 0],
            job.error(),
        )

        # stop, before the solve and in the middle of it
        long = options(
            lib,
            solver,
            rounds=100000000,
            generations=100000000,
            restarts=0,
            seconds=60,
            exact_fit=1,
            layout_search=1,
        )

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
            check(
                f"{name}: a stop {'before the solve' if wait is None else 'in the solve'} ends it soon",
                code >= 0 and took < 20,
                f"{took:.1f} s, {code}",
            )


def refused(lib):
    empty = Job(lib)
    check(
        "a job without parts is refused",
        empty.solve(options(lib, 0)) == ERR_INPUT and "Add sheets" in empty.error(),
        empty.error(),
    )
    job = small(lib)
    check(
        "Collision with an order is refused",
        job.solve(options(lib, 1, order=1)) == ERR_INPUT and "order" in job.error(),
        job.error(),
    )
    check("no such solver", job.solve(options(lib, 7)) == ERR_INPUT, job.error())
    check("options without a size are refused", job.solve(Options()) == ERR_INPUT)
    check(
        "a list of angles that is not there is refused",
        small(lib).solve(options(lib, 2, angle_count=2)) == ERR_INPUT,
    )


def engines_in_other_folders(files, folder):
    """Each in a process of its own: a library that is loaded already would be found."""
    alone = Path(folder) / "alone"
    alone.mkdir()
    core = shutil.copy(files[0], alone)

    for where, cwd, physics in (
        ("nowhere", alone, ""),
        ("in the working folder", folder, ""),
        ("given by the program", alone, files[1]),
    ):
        p = subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve()), "--elsewhere", core, physics],
            cwd=cwd,
            capture_output=True,
            text=True,
        )
        check(
            f"an engine {where}",
            p.stdout.strip() == ("missing" if where == "nowhere" else "0"),
            p.stdout + p.stderr,
        )


def main():
    folder = tempfile.mkdtemp()

    try:
        files = [shutil.copy(f, folder) for f in sys.argv[1:4]]
        lib = load(files[0])

        for shared in (
            every_solver,
            drawn,
            max_sheets,
            angles_of_groups,
            few_parts,
            nothing_to_save,
        ):  # they ask for each of their pieces
            shared(lib)

        typed_time(lib, files[2])

        for piece in (
            wrong_drawings,
            angles,
            strips,
            typed_second,
            one_sheet_less,
            many_equal,
            refused,
        ):
            if mine():
                piece(lib)

        if mine():
            engines_in_other_folders(files, folder)
    finally:
        shutil.rmtree(folder, ignore_errors=True)

    print("passed" if not failed else f"{failed} failed")

    return failed != 0


if __name__ == "__main__":
    if sys.argv[1] == "--few":
        print(few(load(sys.argv[3]), int(sys.argv[2]))[2])
        sys.exit()

    sys.exit(elsewhere(*sys.argv[2:4]) if sys.argv[1] == "--elsewhere" else main())
