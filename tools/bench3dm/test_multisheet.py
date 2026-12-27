"""Warm-start fidelity of the global multi-sheet search (np_nest_multi).

    python -I tools/bench3dm/test_multisheet.py        (or pytest)

BENCH3DM_NP_DLL names the nest_physics library, as for engines.py; without it, the build of multisheet.py is used.

A generated instance whose parts TOUCH in the solve outlines (fill 1.0: the known layout has zero slack, like
a real incumbent packed to the clearance) is handed back as the incumbent with a budget of one round. The
native code must accept every part of it and return a strictly valid complete layout. It did not while the
incumbent was judged in the coordinates of the wide k-column strip: float32 rounding there (a few
thousandths of a mm at 10-30 m) made touching parts count as overlapping.
"""

import json
import os
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import multisheet as M  # noqa: E402
import multisheet_synth as S  # noqa: E402


def run_case(seed, sheets, parts, tmp):
    inst, known, _ = S.make_instance(seed, sheets, parts, 1.0)
    d = Path(tmp) / f"case_{seed}_{sheets}"
    d.mkdir(parents=True, exist_ok=True)
    (d / "instance.json").write_text(json.dumps(inst))
    (d / "known.json").write_text(
        json.dumps({"schema": "opennest.bench3dm.placements/1", "instances": known})
    )
    os.environ["NP_MS_VERBOSE"] = "0"
    library = os.environ.get("BENCH3DM_NP_DLL", str(M.DEFAULT_DLL))

    for strategy in ("0", "1"):
        os.environ["NP_MS_STRATEGY"] = strategy
        out = d / f"run_{strategy}"
        rc = M.main(
            [
                "--dll",
                library,
                "--instance",
                str(d / "instance.json"),
                "--sheets",
                str(sheets),
                "--warm",
                str(d / "known.json"),
                "--iters",
                "1",
                "--seed",
                "1",
                "--holes-mode",
                "0",
                "--out",
                str(out),
                "--no-viz",
            ]
        )
        s = json.loads((out / "summary.json").read_text())
        assert s["strict_valid"], (seed, sheets, strategy, s)
        assert s["placed"] == s["total"] == len(inst["parts"]), (
            seed,
            sheets,
            strategy,
            s["placed"],
            s["total"],
        )
        assert rc == 0, (seed, sheets, strategy, rc)


def test_touching_incumbent_is_accepted():
    with tempfile.TemporaryDirectory() as tmp:
        for seed, sheets, parts in ((1, 3, 18), (2, 5, 40), (3, 6, 36)):
            run_case(seed, sheets, parts, tmp)


if __name__ == "__main__":
    test_touching_incumbent_is_accepted()
    print("ok")
