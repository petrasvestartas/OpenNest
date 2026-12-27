"""Random jobs through the step "all parts at once onto one sheet fewer": one line of JSON per job, with what is wrong with its layout.

    python cloud/random_jobs.py LIBRARY_FOLDER FIRST_SEED LAST_SEED

Every seed gives one kind of sheet (plain, with a hole, slanted, unequal, too few of them) and one rotation limit. Two builds
that should pack the same give the same `layout`.
"""
import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FOLDER, FIRST, LAST = Path(sys.argv[1]).resolve(), int(sys.argv[2]), int(sys.argv[3])
sys.path.insert(0, str(ROOT / "src/cpp/core/tests"))
sys.argv[1:] = [str(FOLDER / f) for f in ("nfp_nest.so", "nest_constructive.so", "nest_physics.so")]
from sheet_groups_test import H, Job, Settings, W, cut_parts, lib  # noqa: E402
from tidy_test import C, P, rect  # noqa: E402

KINDS = ("plain", "hole", "slanted", "unequal", "too few")


def sheets_of(kind, count):
    plain, hole = [rect(W, H)], [rect(W, H), rect(40, 40, 130, 80)[::-1]]
    slanted = [[(0, 0), (W, 0), (W - 40, H), (0, H)]]
    if kind == "unequal":
        return [plain] * (count - 1) + [[rect(W + 10, H)]]
    return [{"hole": hole, "slanted": slanted}.get(kind, plain)] * count


def search(job, seed, steps, step):
    lib.on_nest_fewer_sheets(job.h, C.byref(Settings(C.sizeof(Settings), seed, steps, 0, 0, step, 0.0, 1.0, P())))


def main():
    for seed in range(FIRST, LAST + 1):
        kind, steps = KINDS[seed % 5], (0, 4, 2, 1)[seed % 4]
        full = 2 + seed % 3
        parts = cut_parts(seed, full, steps)
        job = Job(parts, sheets_of(kind, full + 2 if kind == "too few" else len(parts)), steps)
        search(job, seed, steps, 0)
        before, left = job.used(), job.left()
        search(job, seed, steps, 1)
        print(json.dumps(dict(seed=seed, kind=kind, steps=steps, before=before, after=job.used(), left_before=left, left=job.left(),
                              problem=job.problem(steps), layout=hashlib.md5(repr(job.result()).encode()).hexdigest()[:8])), flush=True)


if __name__ == "__main__":
    main()
