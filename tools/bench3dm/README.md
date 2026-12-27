# bench3dm: measuring the 2D solvers

## The fair test

`bench.py` decides whether a change of a solver stays. It needs Python with numpy; `--cpu` also needs Linux and gcc.

```bash
python tools/bench3dm/bench.py fetch                                                                 # once: the instances
python tools/bench3dm/bench.py compare --a OLD --b NEW --solver collision --work 4000 --quick          # a minute on 2 cores
python tools/bench3dm/bench.py compare --a OLD --b NEW --solver collision --work 4000 --out rows.jsonl       # the full test
```

`OLD` and `NEW` are build folders (such as `build/tests` of two worktrees). `--solver` is `opennest2`, `collision` or
`constructive`. For one build with two settings give it twice and add `--b-set KEY=VALUE` (any field of the settings in
`gh_solvers.py`, also `extendedSearch=1`) or `--b-env NP_X=1`.

The rules, the instances and when a change stays: [tools/bench3dm/MEASURING.md](MEASURING.md). In short: every layout is checked on the
outlines as drawn, old and new run in turn on 24 instances, `keep` needs at least 5 seeds and a gain that is not chance, `not sure` means out.

`run` measures one build at several budgets, `table` prints the rows, `sparrow` adds the free program sparrow (MIT) on the
strips. `python tools/bench3dm/test_bench.py` tests the test.

## Sheets that are not rectangles

`cut_sheets.py` cuts L-, U-shaped, holed and slanted sheets, and rectangles to compare with, completely into 4 to 30 parts, so the fewest
sheets are known, and counts how often each solver finds them through `on_nest_solve`:

```
python tools/bench3dm/cut_sheets.py run build/tests --out rows.jsonl          90 jobs, about ten minutes on 4 cores
python tools/bench3dm/cut_sheets.py table before.jsonl after.jsonl
```

`--set closed` and `--set closed2` have other seeds, for the last check of one change each: both have been used once. Needs shapely.

## A Rhino job as a benchmark

Turns a job from Rhino (`.3dm`) into `instance.json`, runs the engines on it as Grasshopper does and measures the layouts on the outlines as drawn.
Every script explains its options with `--help`. It needs numpy and shapely, the first step also rhino3dm.

```bash
python -I tools/bench3dm/rhino3dm_to_instance.py --parts parts.3dm --sheet sheet.3dm --margin 15 --clearance 10 --sheets 10 --out OUT
python -I tools/bench3dm/engines.py --instance OUT/instance.json --config gh_np --seed 100 --cap 900 --out OUT/run
python -I tools/bench3dm/evaluate.py --instance OUT/instance.json --placements OUT/run/placements.json --out OUT/run
python -I tools/bench3dm/run_matrix.py --instance OUT/instance.json --configs gh_np,gh_nfp --seeds 100,101,102 --out OUT/matrix
```

- **Spacing** is in the outlines: parts grow by half the clearance, the sheet shrinks by the margin less half the clearance. The engines get 0.
- **Place of a part:** `sheet_world_origin[sid] + (inset, inset) + R(angle) * p_local + (tx, ty)`, with the first point of the part as origin.
- **Libraries:** `--dll`, then `BENCH3DM_NP_DLL` and `BENCH3DM_NFP_DLL`, then `out/dll_baseline`, then the build folders.
- **Settings** are named in `configs.json`; `--set KEY=VALUE` changes one. Below 500 rounds `nest_physics` makes only a preview.
- `reference_eval.py` measures a layout made by hand or by another program. `evaluate.py --identity --3dm` checks the way back into Rhino.
- `multisheet.py` calls the search over several sheets, `groupfill_nfp.py` is the first form of group and fill (`src/cpp/collision/solver/group_fill.hpp`).
