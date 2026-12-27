"""Regression jobs for defects of the nest_physics post-passes and of opennest_job's offsets.

    python -I src/cpp/command_line/tests/opennest_job_defects.py --binary build/opennest_job/opennest_job [--only NAME] [--keep DIR]

Each case is a small synthetic job solved for several seeds. A case fails when a layout breaks spacing or margin
(src/cpp/command_line/tests/opennest_job_check.py, shapely, original outlines), a part is turned to an angle it may not have, more
parts are left out than the case allows, or the engine's own verdict disagrees with the check.
Exit code: number of failing cases. Needs shapely.
"""

import argparse
import contextlib
import io
import json
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import opennest_job_check  # noqa: E402


def rect(w, h, x=0.0, y=0.0):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


def job(parts, sheet, count=1, spacing=2.0, margin=2.0, units="mm"):
    return {
        "schema": "opennest.job/1",
        "units": units,
        "spacing": spacing,
        "margin": margin,
        "parts": [{"id": f"p{i}", "rotations": 1, **p} for i, p in enumerate(parts)],
        "sheets": [{"id": "s", "count": count, "outer": sheet}],
    }


def star(n, r_in, r_out, phase):
    return [
        [
            r_out + (r_out if k % 2 == 0 else r_in) * math.cos(phase + math.pi * k / n),
            r_out + (r_out if k % 2 == 0 else r_in) * math.sin(phase + math.pi * k / n),
        ]
        for k in range(2 * n)
    ]


def metre_job():
    """Metres: 0.1 mm spacing, 0.2 mm margin; stars and rectangles of 10 to 40 cm, free rotation."""
    parts = [
        {"outer": star(6, 0.05 + 0.004 * k, 0.1 + 0.008 * k, 0.37 * k), "rotations": 0}
        for k in range(12)
    ]
    parts += [{"outer": rect(0.3, 0.12), "qty": 6, "rotations": 0}]

    return job(parts, rect(1.5, 1.0), 3, 0.0001, 0.0002, "m")


# name: (what the defect was, job, seeds, parts that may be left out, tolerance of the check in job
# units)
CASES = {
    "cavity_rotation": (
        "filling a part's hole turned a part whose rotation is fixed",
        job(
            [{"outer": rect(60, 130), "holes": [rect(30, 100, 15, 15)]}, {"outer": rect(90, 20)}],
            rect(200, 140),
        ),
        (1, 2, 3),
        0,
        1e-3,
    ),
    "gap_rotation": (
        "moving a part to an earlier sheet turned a part whose rotation is fixed",
        job([{"outer": rect(60, 90)}, {"outer": rect(90, 20)}], rect(100, 100), 2),
        (1, 2, 3),
        0,
        1e-3,
    ),
    "limited_rotation": (
        "the same for parts with 2 and 4 permitted rotations",
        job(
            [
                {"outer": rect(60, 90), "rotations": 2},
                {"outer": rect(70, 20), "rotations": 2, "qty": 3},
                {"outer": rect(40, 25), "rotations": 4, "qty": 4},
            ],
            rect(100, 100),
            3,
        ),
        (1, 2, 3),
        0,
        1e-3,
    ),
    "metre_grid": (
        "offsets were rounded to 1e-4 units: in metres the clearance was lost and the layout called clean",
        metre_job(),
        (1, 2, 3),
        0,
        1e-6,
    ),
    "fixed_too_tall": (
        "a part that fits the sheet only in a rotation it may not use failed the whole job",
        job([{"outer": rect(20, 120)}, {"outer": rect(30, 30)}], rect(200, 100)),
        (1,),
        1,
        1e-3,
    ),
    "corner_demotion": (
        "with margin < spacing / 2 a part in a sheet corner was thrown off the sheet",
        job([{"outer": rect(40, 40), "qty": 4}], rect(100, 100), 3, margin=0.0),
        (1, 2, 3, 4, 5, 6),
        0,
        1e-3,
    ),
    "hole_corner": (
        "with margin < spacing / 2 parts came closer than the margin to the corners of a sheet hole",
        {
            **job(
                [
                    {"outer": rect(46, 46), "qty": 30},
                    {"outer": [[0, 0], [40, 0], [0, 40]], "qty": 12, "rotations": 4},
                ],
                rect(300, 300),
                1,
                spacing=10.0,
                margin=1.0,
            ),
            "sheets": [
                {
                    "id": "s",
                    "count": 1,
                    "outer": rect(300, 300),
                    "holes": [rect(100, 100, 100, 100)],
                }
            ],
        },
        (1, 2, 3, 4, 5, 6),
        42,
        1e-3,
    ),
    "notch_corner": (
        "the same at the inner corner of an L-shaped sheet",
        job(
            [
                {"outer": rect(46, 46), "qty": 30},
                {"outer": [[0, 0], [40, 0], [0, 40]], "qty": 12, "rotations": 4},
            ],
            [[0, 0], [300, 0], [300, 150], [150, 150], [150, 300], [0, 300]],
            1,
            spacing=10.0,
            margin=1.0,
        ),
        (1, 2, 3, 4, 5, 6),
        42,
        1e-3,
    ),
    "hole_neck": (
        "with margin < spacing / 2 a hole with a narrow middle: that is closed when the hole shrinks, and must not be lost",
        {
            **job(
                [{"outer": rect(60, 40), "qty": 24}, {"outer": rect(30, 30), "qty": 10}],
                rect(300, 300),
                1,
                spacing=20.0,
                margin=0.0,
            ),
            "sheets": [
                {
                    "id": "s",
                    "count": 1,
                    "outer": rect(300, 300),
                    "holes": [
                        [
                            [80, 130],
                            [100, 130],
                            [100, 148],
                            [200, 148],
                            [200, 130],
                            [220, 130],
                            [220, 170],
                            [200, 170],
                            [200, 152],
                            [100, 152],
                            [100, 170],
                            [80, 170],
                        ]
                    ],
                }
            ],
        },
        (1, 2, 3, 4, 5, 6),
        34,
        1e-3,
    ),
    "space_left": (
        "a part that fits beside the placed ones was left out",
        job(
            [{"outer": rect(60, 90)}, {"outer": rect(50, 90)}, {"outer": rect(30, 90)}],
            rect(100, 100),
        ),
        (1, 2, 3, 4, 5, 6),
        1,
        1e-3,
    ),
    "small_sheets_first": (
        "sheets too small for any part, before and between the large ones, were counted as used",
        {
            **job(
                [
                    {"outer": rect(60, 40), "qty": 14},
                    {"outer": [[0, 0], [50, 0], [0, 50]], "qty": 8, "rotations": 4},
                ],
                rect(200, 150),
            ),
            "sheets": [
                {"id": "left-over", "count": 2, "outer": rect(30, 30)},
                {"id": "full", "count": 1, "outer": rect(200, 150)},
                {"id": "strip", "count": 1, "outer": rect(400, 20)},
                {"id": "full 2", "count": 2, "outer": rect(200, 150)},
            ],
        },
        (1, 2, 3),
        0,
        1e-3,
    ),
    # Parts that fill their sheet exactly (on_nest_exact_fit after the collision solver).
    "exact_row": (
        "four parts that fill the sheet as a row were not all placed",
        job([{"outer": rect(300, 200), "qty": 4, "rotations": 0}], rect(1200, 200), 1, 0.0, 0.0),
        (1, 2, 3),
        0,
        1e-3,
    ),
    "exact_shifted": (
        "the same as a grid, parts and sheet drawn away from the origin",
        job(
            [{"outer": rect(300, 200, 77, 913), "qty": 4, "rotations": 4}],
            rect(600, 400, 5000, -300),
            1,
            0.0,
            0.0,
        ),
        (1, 2, 3),
        0,
        1e-3,
    ),
    "exact_turned": (
        "the same where every part must be turned by a quarter",
        job([{"outer": rect(300, 200), "qty": 6, "rotations": 4}], rect(200, 1800), 1, 0.0, 0.0),
        (1, 2, 3),
        0,
        1e-3,
    ),
    "exact_metres": (
        "the same in metres",
        job(
            [{"outer": rect(0.3, 0.2), "qty": 4, "rotations": 0}], rect(1.2, 0.2), 1, 0.0, 0.0, "m"
        ),
        (1, 2, 3),
        0,
        1e-6,
    ),
    "exact_spacing": (
        "the same with spacing and margin: 290 x 190 at 10 apart and 5 from the edge fill 1200 x 200",
        job([{"outer": rect(290, 190), "qty": 4, "rotations": 0}], rect(1200, 200), 1, 10.0, 5.0),
        (1, 2, 3),
        0,
        1e-3,
    ),
    "exact_two_sheets": (
        "the same on two different sheets, the second drawn elsewhere",
        {
            **job(
                [{"outer": rect(300, 200), "qty": 8, "rotations": 4}], rect(600, 400), 1, 0.0, 0.0
            ),
            "sheets": [
                {"id": "grid", "count": 1, "outer": rect(600, 400)},
                {"id": "row", "count": 1, "outer": rect(1200, 200, 3000, 50)},
            ],
        },
        (1, 2, 3),
        0,
        1e-3,
    ),
    "one_rotation": (
        "num_rotations 1 turned parts without a limit of their own",
        {
            **job(
                [{"outer": rect(300, 200), "qty": 6, "rotations": 0}], rect(200, 1800), 1, 0.0, 0.0
            ),
            "params": {"num_rotations": 1},
        },
        (1, 2, 3),
        6,
        1e-3,
    ),
    "sheet_too_small": (
        "one sheet too small for the margin failed the whole job; now it is left out and the others keep their numbers",
        {
            **job([{"outer": rect(100, 60), "qty": 5}], rect(200, 150), margin=20.0),
            "sheets": [
                {"id": "small", "count": 2, "outer": rect(30, 30)},
                {"id": "a", "outer": rect(200, 150)},
                {"id": "small too", "outer": rect(300, 37)},
                {"id": "b", "count": 4, "outer": rect(200, 150)},
            ],
        },
        (1, 2),
        0,
        1e-3,
    ),
    "one_rotation_fits": (
        "num_rotations 1: parts that fit as drawn are placed as drawn",
        {
            **job(
                [{"outer": rect(300, 200), "qty": 4, "rotations": 0}], rect(1300, 450), 1, 0.0, 0.0
            ),
            "params": {"num_rotations": 1},
        },
        (1, 2, 3),
        0,
        1e-3,
    ),
}


def solve(binary, j, stem):
    jp, rp = stem.with_suffix(".job.json"), stem.with_suffix(".result.json")
    jp.write_text(json.dumps(j))
    rp.unlink(missing_ok=True)
    env = {"PATH": os.environ.get("PATH", ""), "NP_WORKERS": os.environ.get("NP_WORKERS", "2")}

    with open(stem.with_suffix(".log"), "w") as f:
        rc = subprocess.run(
            [str(binary), str(jp), str(rp), "--max-wall", "120"], stdout=f, stderr=f, env=env
        ).returncode

    if not rp.exists():
        return jp, rp, {"status": "error", "error": f"no result, exit {rc}", "placements": []}

    return jp, rp, json.loads(rp.read_text())


def check(name, binary, folder):
    _, j, seeds, may_miss, tol = CASES[name]
    rotations = {p["id"]: int(p.get("rotations", 0)) for p in j["parts"]}
    required = sum(int(p.get("qty", 1)) for p in j["parts"])
    found = []

    for seed in seeds:
        jp, rp, res = solve(
            binary,
            {
                **j,
                "params": {**j.get("params", {}), "iter_mode": 1, "iter_budget": 500, "seed": seed},
            },
            Path(folder) / f"{name}_s{seed}",
        )

        if res.get("status") == "error":
            found.append(f"seed {seed}: {res.get('error')}")
            continue

        placed = [p for p in res["placements"] if p["sheet"] >= 0]

        for p in placed:
            n = rotations[p["part"]] or (
                1 if j.get("params", {}).get("num_rotations") == 1 else 0
            )  # 1 = parts are not turned

            if n > 0:
                k = p["angle"] / (2 * math.pi / n)

                if abs(k - round(k)) * (2 * math.pi / n) > 1e-4:
                    found.append(
                        f"seed {seed}: {p['part']} is at {math.degrees(p['angle']):.2f} deg, {n} rotation(s) permitted"
                    )

        out = io.StringIO()

        with contextlib.redirect_stdout(out):
            bad = opennest_job_check.main([str(jp), str(rp), "--tol", str(tol)])

        q = res.get("quality", {})
        claims = int(q.get("overlap_pairs", 0)) + int(q.get("out_of_bounds", 0))

        if bad:
            found.append(
                f"seed {seed}: "
                + "; ".join(out.getvalue().strip().splitlines()[2:5])
                + f" (engine reports {claims} defects)"
            )
        elif claims:
            found.append(
                f"seed {seed}: the layout passes the check but the engine reports {claims} overlapping or out-of-sheet parts"
            )

        on = sorted({p["sheet"] for p in placed})

        if res.get("n_sheets") != len(on) or res.get("sheets_used") != on:
            found.append(
                f"seed {seed}: parts lie on sheets {on}, the result says n_sheets {res.get('n_sheets')}, sheets_used {res.get('sheets_used')}"
            )

        if name == "sheet_too_small" and (
            res.get("sheets_not_used") != [0, 1, 3] or min(on) != 2 or max(on) > 7
        ):
            found.append(
                f"seed {seed}: sheets_not_used {res.get('sheets_not_used')}, parts lie on {on}"
            )

        if required - len(placed) > may_miss:
            found.append(
                f"seed {seed}: {required - len(placed)} of {required} parts left out, {may_miss} allowed"
            )

    return found


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--binary", type=Path, required=True)
    ap.add_argument("--only", choices=CASES)
    ap.add_argument("--keep", type=Path, help="write jobs, results and logs here")
    a = ap.parse_args()
    failed = 0

    with tempfile.TemporaryDirectory() as tmp:
        folder = a.keep or Path(tmp)
        folder.mkdir(parents=True, exist_ok=True)

        for name in [a.only] if a.only else CASES:
            found = check(name, a.binary.resolve(), folder)
            failed += bool(found)
            print(f"{'FAIL' if found else 'ok  '} {name}: {CASES[name][0]}")

            for f in found:
                print("      ", f)

    return failed


if __name__ == "__main__":
    sys.exit(main())
