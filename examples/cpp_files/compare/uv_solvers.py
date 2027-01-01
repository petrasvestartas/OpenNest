"""Share of the square that every solver and xatlas cover, as a table. A row per model.

    python uv_solvers.py <folder of the programs> [--seconds 30] [--seeds 3] model.obj ...

With several seeds the middle result counts. xatlas needs the option OPENNEST_COMPARE_XATLAS and has no seed; its time
stands beside the result. Nothing else should run on the computer: the solvers work until the time is over.
"""

import argparse
import json
import statistics
import subprocess
import tempfile
from pathlib import Path

SOLVERS = ("opennest2", "collision", "constructive")
XATLAS = {"xatlas": "0", "xatlas, every place": "1"}


def run(program, model, ending, *options):
    """The numbers of one run, or None without a layout that passed the check."""
    with tempfile.TemporaryDirectory() as folder:
        command = [program, model, "--out", folder, *options]
        done = subprocess.run(
            command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False
        )

        if done.returncode != 0:
            return None

        return json.loads((Path(folder) / (model.stem + ending)).read_text(encoding="utf-8"))


def middle(program, model, solver, seconds, seeds):
    results = [
        run(
            program,
            model,
            "_packed.json",
            "--solver",
            solver,
            "--seconds",
            seconds,
            "--seed",
            str(seed),
        )
        for seed in range(1, seeds + 1)
    ]
    covered = [numbers["covered_after"] if numbers else 0 for numbers in results]
    value = statistics.median(covered)

    return f"{100 * value:.1f} %" if value else "no layout"


def with_time(program, model, brute):
    numbers = run(program, model, "_xatlas.json", "--brute", brute)

    if not numbers:
        return "no layout"

    return f"{100 * numbers['covered_after']:.1f} %, {numbers['seconds']:.1f} s"


def find_program(folder, name):
    return next((path for path in (folder / name, folder / (name + ".exe")) if path.exists()), None)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("folder", type=Path)
    parser.add_argument("models", type=Path, nargs="+")
    parser.add_argument("--seconds", default="30")
    parser.add_argument("--seeds", type=int, default=3)
    options = parser.parse_args()

    folder = options.folder.resolve()
    atlas = find_program(folder, "uv_atlas")
    xatlas = find_program(folder, "xatlas_pack")

    if not atlas:
        parser.error(f"uv_atlas is not in {folder}")

    names = [*SOLVERS, *(XATLAS if xatlas else ())]
    print("| Model | " + " | ".join(names) + " |")
    print("| --- |" + " --- |" * len(names))

    for model in options.models:
        cells = [middle(atlas, model, name, options.seconds, options.seeds) for name in SOLVERS]

        if xatlas:
            cells += [with_time(xatlas, model, brute) for brute in XATLAS.values()]

        print(f"| {model.stem} | " + " | ".join(cells) + " |", flush=True)


if __name__ == "__main__":
    main()
