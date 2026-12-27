finished

# Sheets that are not rectangles, second round

The first round is in main since 11:07 UTC (`8557e6c8`). This round takes up what it had left open: right-angled jobs with many parts, and parts
that are left out although they fit. `solved` = every part on the known fewest number of sheets, layout checked by the independent validator
(overlap, spacing, margin, angles; tolerance a millionth of the sheet).

Closed set 2 (new seeds, opened once, after the last repair was chosen), seed 1, one thread, defaults (Constructive: 40 restarts instead of 10 seconds):

| | OpenNest2 | Collision | Constructive |
|---|---|---|---|
| before both rounds (`b26b44d9`) | 41 of 90 | 42 | 43 |
| main with the first round (`1d7e35db`) | 79 | 79 | 75 |
| **this branch** | **89** | **89** | **88** |
| processor seconds, main -> branch | 298 -> 99 | 414 -> 224 | 1024 -> 743 |

One commit came after it (`on_sheet_ring` put back); OpenNest2 was run again only to compare: 90 of 90 layouts the same.
No job that main solves is lost. No layout is invalid on any version; one entry of Constructive is a refusal, see below.

![L](L.svg)
![U](U.svg)
![hole](hole.svg)
![slanted](slanted.svg)

| closed set 2, main -> branch | OpenNest2 | Collision | Constructive |
|---|---|---|---|
| not rectangles | 63 -> 71 of 72 | 63 -> 71 | 59 -> 70 |
| rectangles | 16 -> 18 of 18 | 16 -> 18 | 16 -> 18 |
| L | 15 -> 18 of 18 | 15 -> 18 | 14 -> 18 |
| U | 16 -> 17 of 18 | 16 -> 17 | 15 -> 17 |
| with a hole | 15 -> 18 of 18 | 15 -> 18 | 13 -> 17 |
| slanted | 17 -> 18 of 18 | 17 -> 18 | 17 -> 18 |
| right-angled cuts | 34 -> 44 of 45 | 34 -> 44 | 33 -> 44 |
| slanted cuts | 45 -> 45 of 45 | 45 -> 45 | 42 -> 44 |

Development set on the merged branch: 88 of 90 with each solver, no layout invalid.

## Causes, each shown on single cases first

| cause | single case | repair |
|---|---|---|
| **The search.** Which parts fill a sheet without a gap was tried with general means, a few thousand layouts a second | `rect-right-90-1`, 25 parts: open after 15 s, now 0.1 s | `full_sheets.cpp`, new: in every corner of the free room a part must lie; the corner with the fewest possible parts is next, a corner that nothing fits ends the way. It replaces the filling "from one side on" of the first round, which is deleted |
| **Positions missing at holes of the sheet**, OpenNest2. The forbidden zone was the convex hull, right for convex parts only | an L of 830 x 320 round the corner of a hole, 40 mm of play: never placed, on an empty sheet | `nfp_cache.inc`: the exact zone when the part or the hole is not convex |
| **Tolerance.** The margin was computed on a grid of 5e-6, the usable sheet could get 1e-5 too small, parts give way by 5e-6 only | sheet 1005 x 655, margin and spacing 5, part 995 x 645: left out by OpenNest2 and Constructive; on 1000 x 650 not. Rectangles too | `margin_ring` in `ring_math.cpp`: a finer grid for a solve. `on_sheet_ring` is unchanged |
| **An empty sheet was not used.** The search over which parts share a sheet filled only sheets that held something | a bar that fits a slanted sheet at one angle only: left out by all three | `sheet_groups.cpp`, `fewer_sheets.cpp` |
| Limit missed by a hair: 30 parts a sheet did not count as 30 when their outlines are a hair smaller | `rect-right-90-0` of the training seeds | `few_parts` in `fewer_sheets.cpp` |

Check for missing positions: every part of the non-rectangular training jobs alone on an empty sheet, where it is known to fit.
Left out of 4354 parts: OpenNest2 176 before both rounds, 90 with the first round, 0 on this branch; Constructive 79, 56, 0. (Collision not run: slow on such jobs.)

## Rectangular sheets

`on_nest_solve` on the public development jobs of `bench.py` (`dev` 24, `few` 7 without the source `wood`), seeds 1 to 3, fixed work, one thread, from before
both rounds to this branch:

| | same layout | mean change of filled material | invalid | all parts placed | processor seconds |
|---|---|---|---|---|---|
| OpenNest2 | 72 of 93 | -0.01 points | 0 -> 0 | 93 -> 93 | 882 -> 873 |
| Collision | 72 of 93 | +0.05 | 0 -> 0 | 93 -> 93 | 679 -> 649 |
| Constructive | 72 of 87 | +0.01 | 0 -> 0 | 87 -> 87 | 10777 -> 10709 |

- The 22 `dev` jobs with rectangular sheets keep their layout bit for bit. Different are `hides1` and `hides5` (hides, no rectangles) and five generated `few` jobs.
  No job needs more sheets.
- **With a margin rectangles do not stay bit for bit**: the usable sheet differs in the sixth decimal. So the `dev` jobs once more with a margin and spacing of
  0.5 % of the sheet, main (`1d7e35db`) -> branch, 22 jobs, 3 seeds, OpenNest2 and Collision: -0.04 points (standard error 0.04) and -0.03 (0.03), 118 and
  120 sheets on both, all parts placed, none invalid, 562 -> 490 and 270 -> 197 processor seconds. `bins_shirts` was down 0.8 and 0.7; with 8 further seeds 0.01 (0.37).
  With the old margin put back every compared layout on rectangles is bit for bit that of main (72 random jobs, 36 public runs): nothing else touches them.
- `few_strips_straight` with OpenNest2 looked worse: -0.35 points (standard error 0.14) with seeds 1 to 39. With 70 further seeds: -0.02 (0.07).
  All 109 together: -0.14. The number of sheets is always the same; what changes is the size of the rest. I take it for chance, but it is the one weak spot.
- Measured before the last merges of main and not repeated: smaller work than the defaults (OpenNest2 4 generations and 1 attempt, Collision 800 rounds,
  Constructive 2 restarts), and without the new step of Collision from main.

## Tests

| | result |
|---|---|
| `tools/run_tests.py --full`, with main up to `99a943aa` | 84 passed, 0 failed, 0 not run, with the C# tests |
| `tools/run_tests.py`, final state, with main up to `f987c889` | 84 passed, 0 failed, 0 not run |
| `--full --base origin/main` before that | two of the five comparisons bit for bit pass (NFP layouts, 3D), **three fail, as intended by two repairs** |

The three: `input order as in the base` (sheets with holes: OpenNest2 now goes round their corners), `without kerf and grain as in the base` and `plain random
jobs as in the base` (jobs with a margin, see above; with the old margin all 72 random jobs are the same). They will differ once, when this is merged.
On 480 random jobs with holes in the sheets 106 layouts differ from main: 3 jobs leave out fewer parts, none more, none breaks a rule.

New in `cut_sheets_test.py`: a part round the corner of a hole, a part as large as the sheet inside its margin, a margin of half the spacing in
inches, and jobs with 26, 18 and 23 parts that leave no waste. 33 of its quick checks failed before both rounds.

## Not solved, not tested, to know

- **More than about 60 parts without waste on many sheets** stay open: 10 sheets of 6 parts are found, 4 sheets of 10 or 18 are not. One sheet can then be
  filled in many wrong ways. With 40 instead of 30 parts a job, about half are solved.
- A cut 1 to 3 mm beside a corner leaves an edge that the spacing takes away. The parts then have a small gap, the new search does not apply, and the older one
  finds the layout often, not always (`L-right-free-2`, `rect-slanted-free-0` of the development set; the first round solved both).
- `U-right-90-1` of the closed set is missed by all three.
- `hole-slanted-90-2` of the closed set: the generator made a part that touches itself in one point. Constructive refuses it, on main too; the others solve it.
- **Collision lets a part exactly as long as the sheet stick out by about 0.015 on 1200**, alone on a sheet, on main too. That is within the tolerance its header
  names (relative to the size), but not exact. Not changed here, because other branches work on that engine. No benchmark job shows it.
- The C# interfaces that call `on_sheet_ring` or `on_offset_ring` themselves, instead of handing over the outlines as drawn, keep the coarser margin.
- `full_sheets.cpp` is a new file: other projects that list the sources by name (compas_nest) need it in their list.
- Not run: Constructive on `gardeyn9` and `three_sheet_sizes` (over ten minutes a run), the held-out jobs, jobs of `wood`, `bench.py compare` itself (it does not
  call the search over which parts share a sheet). Not tested: Windows, macOS, WebAssembly, Rhino, Grasshopper.
- Compiler: no warning in the build with GCC, none in the changed files with Clang.

## Recommendation

Merge. More layouts are found on every kind of sheet, also on rectangles, in less time, and ordinary jobs keep their layout. `cloud/` is not needed in main.
Rows of all runs: `cloud/rows` (`before` = before both rounds, `main` = with the first round).
