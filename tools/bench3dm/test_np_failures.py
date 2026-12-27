"""OpenNestCollision must come back from jobs in which a thread of its own meets an error.

    python -I tools/bench3dm/test_np_failures.py        (or pytest)        BENCH3DM_NP_DLL names the library; needs shapely

Fit 3 (group & fill) tests groups of large parts on its own threads. An exception on such a thread ends the
whole program, and with it Rhino (the kind of 4640236). This job is built to stress that path: a plate that fits
the sheet by its size but nowhere between the keep-outs. The versions before the guards of 2026-12-23 also pass
it, so it protects the behaviour (no crash, the plate reported as not placed, all else valid) and is not the proof
of a past fault; `np_geom_test` (threads) is the test that fails without the guard. Every run is its own
process, so a crash is a failed test and not the end of the test run.
"""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent


def rect(w, h, x=0.0, y=0.0):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


def blocked_plate_job():
    """Sheets 1000 x 600 with a keep-out bar across the middle: two free bands 270 high. The 400 x 300 plate
    fits the sheet's size but no band; the other plates and the small parts fit."""
    bar = rect(980, 60, 10, 270)
    parts = [dict(outer=rect(400, 300), rot=0, holes=[])]
    parts += [dict(outer=rect(260, 200), rot=0, holes=[]) for _ in range(4)]
    parts += [dict(outer=rect(60 + 7 * i, 40 + 3 * i), rot=0, holes=[]) for i in range(10)]

    return dict(
        name="fit3_blocked_plate",
        group="test",
        parts=parts,
        sheets=[dict(outer=rect(1000, 600), holes=[bar]) for _ in range(3)],
        fit_mode=3,
        spacing=0.0,
        part_holes_mode=0,
        num_rotations=32,
    )


def run(job, library, tmp, seed=1, rounds=600):
    path, out = Path(tmp) / (job["name"] + ".json"), Path(tmp) / (job["name"] + ".jsonl")
    path.write_text(json.dumps(job))
    p = subprocess.run(
        [
            sys.executable,
            "-I",
            str(HERE / "np_versions.py"),
            "run",
            library,
            str(path),
            str(seed),
            str(rounds),
            str(out),
        ],
        capture_output=True,
        text=True,
        timeout=900,
    )
    assert p.returncode == 0, (
        f"{job['name']}: the solver ended the process (exit {p.returncode})\n{p.stderr[-600:]}"
    )

    return json.loads(out.read_text().splitlines()[-1])


def test_blocked_plate():
    library = os.environ.get("BENCH3DM_NP_DLL")
    assert library, "set BENCH3DM_NP_DLL to the nest_physics library"

    with tempfile.TemporaryDirectory() as tmp:
        for fit in (3, 0):
            row = run(dict(blocked_plate_job(), fit_mode=fit), library, tmp)
            assert row["valid"], (fit, row)  # what is placed is placed correctly
            assert row["placed"] == row["n"] - 1, (
                fit,
                row,
            )  # everything but the plate that fits nowhere


if __name__ == "__main__":
    test_blocked_plate()
    print("ok")
