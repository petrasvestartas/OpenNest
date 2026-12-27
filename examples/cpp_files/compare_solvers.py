"""Share of the square that every solver covers after 10, 30 and 120 seconds, as a table.

    python compare_solvers.py <program uv_atlas> [model.obj]

Takes 8 minutes. Nothing else should run on the computer: the solvers work until the time is over.
"""

import json
import subprocess
import sys
import tempfile
from pathlib import Path

PROGRAM = str(Path(sys.argv[1]).resolve())
MODEL = (
    Path(sys.argv[2])
    if len(sys.argv) > 2
    else Path(__file__).resolve().parent / "data" / "annen_plates.obj"
)
SOLVERS = ("opennest2", "collision", "constructive")
TIMES = (10, 30, 120)


def covered(solver, seconds):
    with tempfile.TemporaryDirectory() as folder:
        command = [
            PROGRAM,
            str(MODEL),
            "--solver",
            solver,
            "--seconds",
            str(seconds),
            "--out",
            folder,
        ]
        code = subprocess.run(command, stdout=subprocess.DEVNULL).returncode

        if code != 0:
            return "no layout" if code == 1 else "check failed"

        numbers = json.loads(
            (Path(folder) / (MODEL.stem + "_packed.json")).read_text(encoding="utf-8")
        )

        return f"{100 * numbers['covered_after']:.1f} %"


print("| Solver | " + " | ".join(f"{seconds} s" for seconds in TIMES) + " |")
print("| --- |" + " --- |" * len(TIMES))

for solver in SOLVERS:
    print(
        f"| {solver} | " + " | ".join(covered(solver, seconds) for seconds in TIMES) + " |",
        flush=True,
    )
