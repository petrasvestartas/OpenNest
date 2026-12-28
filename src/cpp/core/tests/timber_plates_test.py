"""16 timber plates that need one sheet fewer than a layout sheet by sheet gives them: 2 of 5000 x 2000, or 3 of 3500 x 2000.

    python timber_plates_test.py path/to/nfp_nest.so path/to/nest_constructive.so path/to/nest_physics.so

10 mm between plates and to the edge. The search over sheet groups and the step pack_together end by work, not by the clock. Every
seed found the fewest sheets when this was written; the test asks it of one of them, as another compiler may round differently.
"""

import ctypes as C
import json
import sys
import time
from pathlib import Path

import sheet_groups_test as s
import tidy_test as t
from shapely.geometry import Polygon
from sheet_groups_test import Job
from sheet_groups_test import Settings
from tidy_test import P
from tidy_test import check
from tidy_test import lib
from tidy_test import rect

ENGINES = (
    "np_nest np_cancel np_last_quality nc_solve nc_cancel nc_last_error np_poll_layout np_progress nc_poll np_nest_multi"
).split()
SEEDS = (1, 2, 3, 4)


class Engines(C.Structure):
    _fields_ = [("struct_size", C.c_int), ("reserved", C.c_int), *((name, P) for name in ENGINES)]


def load_collision(path):
    physics = C.CDLL(path)
    given = Engines(
        C.sizeof(Engines),
        0,
        *(C.cast(getattr(physics, n), P) if n.startswith("np_") else P() for n in ENGINES),
    )
    assert lib.on_set_engines(C.byref(given)) == 0

    return physics


def plates():
    """In cm, as the sheets of `Job` lie 1000 units apart. Half of the distance is part of every plate, so they may touch."""
    rings = json.loads((Path(__file__).parent / "timber_plates.json").read_text(encoding="utf-8"))[
        "plates"
    ]
    grown = [Polygon(ring).buffer(5, join_style="mitre") for ring in rings]

    return [[(x / 10, y / 10) for x, y in p.exterior.coords[:-1]] for p in grown]


def sheets_needed(parts, width, height, seed, together):
    s.W, s.H = width / 10 - 1, height / 10 - 1  # the other half of the distance to the edge
    job = Job(parts, [[rect(s.W, s.H)]] * len(parts))
    lib.on_nest_fewer_sheets(
        job.h, C.byref(Settings(C.sizeof(Settings), seed, 0, 0, 0, together, 0.0, 3e8, s.FILL))
    )
    check(
        job.left() == 0 and not job.problem(),
        f"{width} x {height}, seed {seed}: a valid layout {job.problem()}",
    )

    return job.used()


def main():
    physics, parts = (
        load_collision(sys.argv[3]),
        plates(),
    )  # the library stays loaded as long as it has a name
    assert physics

    for width, height, fewest in ((5000, 2000, 2), (3500, 2000, 3)):
        started = time.process_time()
        alone = [sheets_needed(parts, width, height, seed, 0) for seed in SEEDS]
        with_step = [sheets_needed(parts, width, height, seed, 1) for seed in SEEDS]
        print(
            f"{width} x {height}: {alone} without the step, {with_step} with it, {time.process_time() - started:.0f} s"
        )
        check(
            all(b <= a for a, b in zip(alone, with_step)),
            f"{width} x {height}: the step costs no sheet",
        )
        check(min(with_step) == fewest, f"{width} x {height}: {fewest} sheets are found")

    sys.exit(t.bad)


if __name__ == "__main__":
    main()
