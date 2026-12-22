# Speed of the NFP + genetic algorithm solver (src/opennest_cpp)

Measured 2026-12-22 on branch `speed-nfp`. Tools: `src/opennest_cpp/tools/speed_bench.py` (fixed seed and
generations, CPU seconds, layout hash, two libraries in turn), `tools/speed_latency.py` (first layout, fitness
per generation, cancel), the `NFP_PROFILE` timers and counters of the library, and a SIGPROF sampler loaded with
LD_PRELOAD (`perf` is blocked on this machine). All numbers are for one thread and the call the Grasshopper
component makes: mode 1, population 10, 10 generations, exact outlines, smart rotations, no compaction.

## Jobs

| job | parts | points | sheets | what it covers |
|---|---|---|---|---|
| fu, jakobs1, trousers | 12, 25, 64 | 52, 160, 388 | 1 | polygons with few points, one long sheet |
| shirts | 99 | 629 | 1 | 8 shapes, many copies |
| swim | 48 | 978 | 1 | curves with many points (3 generations) |
| shirts_sheets, jakobs1_sheets | 99, 25 | | 8, 6 | several sheets |
| shirts_full | 99 | | 2 | more parts than the sheets hold |
| concave, holes, identical, multi_sheet(_large), over_capacity | 34, 25, 36, 55 (110), 18 | 1914, 1248, 1296, 1738 (3486), 504 | 3, 3, 3, 9 (14), 2 | validation cases with spacing: every outline carries rounded offsets, so 30 to 60 points per part. This is what a Grasshopper job with spacing looks like, and it is where the seconds are |
| jakobs1_compact, _squeeze, trousers_extended, _inputorder, swim_simplified | | | 1 | the engine's compaction, squeeze placement, and the search options |

## Where the time goes (before the changes)

Share of CPU time by phase, from the `NFP_PROFILE` timers and the sampler.

| phase | fu / jakobs1 / trousers | shirts (copies) | concave | holes | multi_sheet | calls and growth | data structure | verdict |
|---|---|---|---|---|---|---|---|---|
| union of the pair NFPs of all placed parts (Clipper) | 45 % | 39 % | 44 % | 19 % | 52 % | once per part, orientation and candidate; 190 ns per input point; n placed parts x points each time, so quadratic in parts per candidate. Cached per (part, rotation) inside one sheet, which only helps copies | Clipper64 sweep, paths copied in and out | the algorithm itself: see proposals |
| difference sheet region minus union (Clipper) | 13 % | 19 % | 7 % | 9 % | 8 % | same count | same | fine |
| contact length of near-tie positions | 10-15 % | 23 % | 23 % | 47 % | 8 % | up to 64 positions per orientation, each every part edge x every edge of the near parts | nested loops over NFP points | improved (commit 6018dd3) |
| pair NFP computation (Minkowski sums) | 2 % | 0 % | 16 % | 16 % | 14 % | once per (pair, relative angle): 5660 for 34 parts, 33430 for 55 parts with smart rotations (about 22 relative angles per pair). Mostly on demand inside the candidates | cache map under a shared mutex | NFP agent's area; see findings |
| pair lookup, rotate, shift, convert to integers | 7-16 % | 4 % | 4 % | 6 % | 7 % | one per placed part per orientation: 926 000 on multi_sheet; 86 % need a rotated copy | allocation of a new NFP, then a second pass to integers (libm llround) | small: one pass possible (not done) |
| inner-fit polygon of the sheet | <1 % | <1 % | 2 % | 18 % | 4 % | cached per (sheet shape, part, rotation); an EMPTY result was not cached | Clipper sweep + difference; hull of all vertex sums for sheet holes | improved (c4ab278) |
| converting the free region, edge samples, scoring positions | 3 % | 7 % | 2 % | 3 % | 1 % | 13 million positions on holes; arithmetic only | two copies of each region | fine |
| orientations that end with no free position | 0 | 0 | 14 % of orientations | 4 % | 64 % of orientations (shirts_sheets 65 %, shirts_full 69 %) | every remaining part is tried on a full sheet, each orientation a full union and difference | none | improved for copies (20cc5a6); for parts without copies see proposals |
| genetic algorithm, cloning parts, snapshots, C interface | <1 % | 1 % | <1 % | <1 % | <1 % | | | fine |
| compaction (off in the Grasshopper call) | jakobs1_compact: 49 % | | | | | per pass, every part: a union of all others from scratch | | leave: unused by the plug-in |
| squeeze scoring (placement type 2) | jakobs1_squeeze: 40 % | | | | | hull per position | merge of sorted points | fine |

Memory: 40 MB for the strip jobs, 106 MB for multi_sheet, 286 MB for multi_sheet_large (110 parts): the pair
cache. It is per solve and is cleared at the start of the next one; nothing is kept between solves, so a second
solve of the same definition computes every pair again.

## Waiting and waste

- **Repeated individuals: none.** Over 30 generations 0 of 271 evaluated individuals repeated an earlier one
  (11 of 271 on the 12-part job). The first parts of an individual equal those of an earlier one for 10 to 17 %
  of the sequence, 2 to 5 % weighted by cost. A cache of layouts would save nothing.
- **Generations that find nothing: most of them.** Best fitness after generation 1, 3, 10, 30: concave improved
  last in generation 3 of 30 (27 generations, 90 % of the time, for nothing); fu last in 6; trousers 17;
  jakobs1 and shirts still improve at 28-30, in small steps. The cause is not duplicates: every
  child gets about 0.2 x n mutations (10 % per gene, twice), so it is a random reshuffle near largest-first, and
  with all rotations tried at placement the rotation genes hardly matter. This is a search question (order
  mutation, stopping rule), handed to the solver owners.
- **Threads.** One generation runs min(threads, population) candidates side by side; the orientations inside a
  candidate run one after another. With population 10, a 32-thread machine uses 10 threads, a 16-thread machine
  10. Pairs that are missing are computed inside the candidates, and two candidates that miss the same pair both
  compute it.
- **First layout** appears when the first generation is complete: 0.02 to 0.17 s on the strip jobs, 2.0 s of 28 s
  on concave (one thread). **Cancel** returns in 5 to 10 ms.
- **Rectangle shortcut**: only for exact four-point rectangles. With spacing the outlines arrive with rounded
  corners, so a job of rectangles (over_capacity) goes through the full search.

## What changed

Interleaved A/B, one thread, CPU seconds, minimum of the repetitions. "same" = every returned number equal.

| commit | change | effect | layouts |
|---|---|---|---|
| ecdbaba | timing tool, counters | - | same |
| 6018dd3 | contact scoring: placed edges kept at their positions, reduced per position to those near the part | geometric mean 0.88 over 18 jobs; holes 11.38 -> 6.33 s, identical 1.26 -> 0.81, concave 12.34 -> 9.27, swim 0.54 -> 0.44 | same |
| 20cc5a6 | an orientation with no free position on a sheet is not tried again on that sheet | shirts_sheets 1.27 -> 0.65 s, shirts_full 1.20 -> 0.59; orientations evaluated 48282 -> 20061 | same |
| c4ab278 | "does not fit the sheet at this angle" is cached | jakobs1_sheets 0.58 -> 0.17 s | same |
| 5ef8423 | angles at which a symmetric part looks the same are evaluated once | geometric mean 0.87; over_capacity 0.44 -> 0.29, jakobs1 0.56 -> 0.40, holes 5.35 -> 4.27 | differ: quality test below |


All changes together against integration 2211dda (3 repetitions in turn, CPU seconds, minimum; every layout checked by
the independent validator: all valid). Layouts differ only through the symmetry change (the reported angle of a
symmetric part); with `NFP_X_SKIPEQUIVALENTROTATIONS=0` the layouts of 11 jobs checked are identical to integration.

| job | integration | speed-nfp | ratio | layout |
|---|---|---|---|---|
| fu | 0.099 | 0.077 | 0.78 | differ |
| jakobs1 | 0.536 | 0.381 | 0.71 | differ |
| shirts | 1.431 | 1.067 | 0.75 | same |
| trousers | 0.987 | 0.790 | 0.80 | same |
| swim | 0.512 | 0.424 | 0.83 | same |
| jakobs1_sheets | 0.431 | 0.098 | 0.23 | differ |
| shirts_sheets | 0.863 | 0.370 | 0.43 | same |
| shirts_full | 0.577 | 0.232 | 0.40 | same |
| concave | 9.215 | 7.086 | 0.77 | same |
| holes | 11.097 | 4.184 | 0.38 | differ |
| identical | 0.954 | 0.594 | 0.62 | same |
| multi_sheet | 18.382 | 17.085 | 0.93 | differ |
| over_capacity | 0.458 | 0.260 | 0.57 | differ |
| jakobs1_compact | 1.252 | 1.093 | 0.87 | differ |
| jakobs1_squeeze | 0.844 | 0.622 | 0.74 | differ |
| trousers_extended | 1.057 | 0.848 | 0.80 | same |
| trousers_inputorder | 0.856 | 0.707 | 0.83 | same |
| swim_simplified | 0.312 | 0.282 | 0.90 | same |
| multi_sheet_large | 66.079 | 51.239 | 0.78 | differ |

Geometric mean of the ratios: 0.65.

Quality test of the symmetry change (10 generations, seeds 1-5, option off and on, 10 jobs: strips dagli, fu,
jakobs1, shirts, trousers; cases holes, identical, mixed_sheets, rotations, over_capacity): best, median and worst
score are the same in every job, all 100 layouts valid. Of angles that give the same shape the smallest is the one
evaluated, so the choice does not depend on the rotation gene.
`tools/input_order_test.py --base OLD` compares every number with an older library and reports its "off" group as
failed once OLD lacks this change (the angle of a symmetric part differs, the shape on the sheet does not); with
`NFP_X_SKIPEQUIVALENTROTATIONS=0` it passes against integration (756 solves, 0 failures).

## Tried without gain

- **Area bound** (skip a part larger than the free area of the sheet): 0 hits in 14 000 failed placements. The
  parts that fail are 1 to 2 % of the sheet with 14 to 47 % of it free but in pieces.
- **Cache of whole layouts or of layout beginnings**: see "repeated individuals".

## Proposed, not done

| proposal | gain | effort | risk |
|---|---|---|---|
| Union and difference in one Clipper pass (sheet region minus all pair NFPs) for parts without a further copy on the sheet, where the cached union is never read | about 15 % on jobs without copies | small | results differ in the last digit (other rounding of crossing points): needs the quality test |
| Union in spatial groups (neighbouring NFPs first, then the groups) | the union is 40 to 50 % and grows with the square of the points; expect up to 2x on it for many placed parts | medium | as above; the levelled union of the pair sums needed a fix for holes, so a randomised comparison with the flat union first |
| Reject parts that cannot fit a nearly full sheet with a coarse grid of the free space (largest free circle against the part's inscribed circle) | up to half of the multi-sheet time for parts without copies | medium to large | a new geometric shortcut: must only ever reject; randomised test against the plain path |
| Orientations of one candidate on the idle threads when threads > population | wall time on 16+ threads, up to threads / population | small (the code path exists: `UseParallel`) | none for results; could not be measured here (2 threads allowed) |
| Compute a missing pair once when several candidates ask for it at the same time | first generation on many threads | small | none |
| Rotate, shift and convert a cached pair NFP in one pass, without the intermediate copy | 2 to 3 % | small | none |
| Rounded rectangles (rectangle plus spacing) through the rectangle shortcut | such jobs in milliseconds | small in the engine, but it changes the layout style | quality decision |
| Search: fewer, larger mutations; stop when nothing improves | most generations add nothing | - | solver owners |
| Keep the pair cache between solves of the same parts | second solve of a definition skips 10 to 16 % | medium (key by geometry hash, memory limit) | stale entries if the key is wrong |

## Maintenance

- `NfpWorker.cpp` (3300 lines) holds five things: geometry helpers, rotation candidates, the pair and inner-fit
  caches, placement, compaction. Split in this order, one step per commit, no behaviour change: (1) contact and
  scoring helpers to `PlacementScore.h`; (2) rotation candidates (`computeOwnAngles`, `smartCandidateAngles`,
  `computeFitAngles`, `rotationalSymmetry`) to `RotationCandidates.cpp`; (3) pair and inner-fit construction and
  cache to `NfpCache.cpp`; (4) `placeParts` into `collectCandidates`, `evaluateOrientation`, `pickBest`;
  (5) compaction to its own file.
- `launchWorkers` and `launchWorkersParallel` repeat the set-up of the genetic algorithm and of the sheets;
  `BackgroundStart` and `evaluateCandidate` repeat the pair collection. One helper each.
- Dead: `NfpWorker::addHoleFillRegions` is declared and never defined; `cacheProcess` is only used by the faithful
  path; `callCounter`, `LastPlacePartTime` serve the profile line only.
- Cache keys are 64-bit hashes without a check of the full key. A collision would return the wrong NFP. Store
  the key fields in the entry and compare.
- Run `tools/speed_bench.py NEW --against OLD` for every change to placement: it shows speed and whether
  layouts moved.
