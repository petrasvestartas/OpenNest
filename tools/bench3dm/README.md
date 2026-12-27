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

`run` measures one build at several budgets, `table` prints the rows, `sparrow` adds the free program sparrow (MIT) on the
strips. `python tools/bench3dm/test_bench.py` tests the test.

### Rules

* **Instances** (`bench_sets.json`, with source, commit, checksum and licence): 24 for development, 10 strips and 14 jobs
  on sheets with holes, spacing, unequal sheets and leather hides. 16 more (`--instances held`) are only for the last
  check of a change that already passed; never choose or tune with them. Nothing is stored in this repository.
  Two more (`--instances slow`) take a solver minutes or give no layout, whatever the budget: for speed work only.
* **Few parts a sheet** (`--instances few`, 9 jobs; `few_held`, 5): sheets of 1000 x 700 for 4 to 12 parts: long thin strips, sheets cut
  into 4 to 6 parts with 0, 5 or 10 % free room (`few_jobs.py`), two strips of the set with small sheets, plates of the VDA models
  of the project `wood` (a local file, not public). Not in `dev`. `run`, `compare` and `table` also print sheets used, sheets above
  the bound of the area, and the share of the seeds that reach the smallest known number. The verdict does not use these numbers.
* **Solvers** (`gh_solvers.py`) run as in Grasshopper, with its default settings, exact-fit search and tidy finish.
  One difference: on strips Constructive gets its value 2048, shortest length.
* **Budget.** `--work N`: generations, rounds or restarts; the same seed gives the same layout however busy the computer
  is. `--cpu S`: seconds of processor time. For Constructive this is its time limit; for the others, which have none in
  Grasshopper, generations or rounds are set per engine and instance by up to six trial runs. That is no time limit: a job where one
  generation takes longer (`three_sheet_sizes` with OpenNest2) goes beyond it. Use it when a change makes
  a round faster or slower. Constructive is best measured with `--cpu`: its fixed work can take minutes.
* **Every layout is checked** on the outlines as drawn by `tools/validation/layout_validator.py`: overlap, sheet, holes,
  spacing, margin, rotation limits, missing parts.
* **Measure.** Points of filled material: 100 x area of the parts / material used. Full sheets count in full, the emptiest
  one up to the straight cut that leaves the largest rest, a strip up to its used length.
* **Verdict.** Every pass runs all instances with a new seed, old and new alternating. A sequential test (no gain against
  +0.5 points, both errors 5 %) stops at 6 passes. `keep` needs at least 5 seeds, a 95 % interval over the instances above 0,
  half the gain without the best instance, no instance more than 2 points worse, no invalid layout, and no part left out
  that the old version placed. An instance for which neither version gives a layout in time is left out and named. `not sure` means out. The quick mode never says `keep`.
* **Speed work and clean-ups:** `--simplify` keeps what is not worse. "same layout n of n" must be complete for a change
  that promises identical layouts.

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
