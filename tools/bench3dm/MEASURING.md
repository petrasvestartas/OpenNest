# How the solvers are measured

The rules of the fair test, `tools/bench3dm/bench.py`.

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
