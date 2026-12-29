# OpenNest constructive solver

Paths without a folder in front are in `src/cpp/constructive`.

An independent C++17 solver alongside the other OpenNest engines. It places parts one after another on identical
rectangular sheets and searches over order and position. The `OpenNestConstructive` components and the `OpenNest` command
of Rhino use it.

The DLL and command-line benchmark perform geometry, search, parallel strategy selection, cached no-fit calculations, and sheet-tail rebuilding in C++. They do not invoke the existing nesting or physics engines. Python utilities only export benchmark geometry and independently validate results.

## Build and test

From the repository root, with Visual Studio 2022 C++ tools and CMake:

```powershell
cmake -S src/cpp/constructive -B src/cpp/constructive/build -A x64
cmake --build src/cpp/constructive/build --config Release --parallel 8
ctest --test-dir src/cpp/constructive/build -C Release --output-on-failure
```

The outputs are `build/Release/nest_constructive.dll` and `build/Release/constructive_bench.exe`. The public ABI is in `include/nest_constructive.h`. Geometry passed to the ABI is already offset for the required spacing; the DLL does not silently add another part offset.

## Architecture

**Data flow.** `nc_solve` (`capi.cpp`) checks the arrays, turns `NcParams` into a `Config` and the rings into a `Problem`,
calls `solve` (`engine.cpp`) and writes one `NcPlacement` per copy. `nc_poll` reads the best layout so far from another thread.
The interfaces do not call it directly: `src/cpp/core/job/nest_constructive.cpp` prepares the arrays from sheets and parts in world
coordinates (`on_nest_constructive_run`, one call for every run of equal sheets) and turns the answer into world transforms.

| File | Purpose |
| --- | --- |
| `include/nest_constructive.h` | the C interface: append only, no value or meaning changes |
| `capi.cpp` | checks, flags (`enum Flag`, the one place with their values), experiment switches from the environment, live layout |
| `include/constructive.hpp` | `Problem`, `Config`, `Geometry`, `Result`, `solve` |
| `geometry.cpp`, `geometry/` | integer outlines, proxies, convex pieces, no-fit polygons with their cache, the position query, the exact test |
| `engine.cpp` | the stages of a solve (below), in their order |
| `include/solve_job.hpp`, `search_state.hpp`, `solve_clock.hpp` | the job with the score of a layout, a partial layout, the ends of the stages and the threads |
| `include/restarts.hpp`, `construction.hpp` | one restart after the other; one construction, sheet by sheet |
| `include/best_layouts.hpp`, `turns.hpp` | what all restarts have found, and the order in which they publish it |
| `include/layout_phase.hpp`, `layout_options.hpp` | the layout search on several threads, and its options |
| `include/hole_pass.hpp` | the last pass: parts move into holes |
| `include/layout_search.hpp`, `include/layout_search/` | local search over whole layouts: its loop, and its moves, start and memory |
| `include/set_plan.hpp` | which large parts share a sheet, by what is known of every set of them |
| `include/row_starts.hpp` | regular rows of many equal parts on an empty sheet, from `src/cpp/core/improve/regular_rows.h` |
| `include/ordered_search.hpp` | the search for a given order of parts (loose, strict) |
| `include/sheet_patterns.hpp`, `prefix_archive.hpp`, `coverage_archive.hpp` | finished sheets and first sheets that later constructions reuse |
| `include/variant_sampling.hpp`, `search_extensions.hpp` | order of the orientations tried, priority feedback, densest sheets |

**Stages of `solve`.**
1. `Geometry`: every allowed orientation of every part becomes a variant on an integer grid of `1 / scale`.
2. Quick layout (with a time limit): one greedy pass, shown to the caller, never used by the search. With flag 8192, and
   not on a strip, then `Construction::construct_rows`: up to six greedy layouts whose sheets start with regular rows of the parts
   of which there are many. The search does use these.
3. Constructions (`Construction::construct`): sheet after sheet a beam of partial layouts (`fill_sheet`); restarts differ in rank
   of the parts and in the scan direction, and start from first sheets of earlier ones. With an order of parts
   `OrderedSearch` runs instead of stages 3 and 4.
4. Layout search (flag 8192): moves on the best construction until the time is up.
5. Hole pass (`HolePass`): parts on open ground move into free holes; parts left out are tried again.
6. `verified_layout`: the exact test on every copy of the result.

**The position query** (`Geometry::positions`) answers "where can this variant go on this sheet". Its steps: the box the
origin may lie in; the forbidden region = union of the no-fit polygons of the placed parts; proposals (`propose_corners`
for the first position alone, `propose_scan_rows` otherwise, alignments for parts in holes); order by the scan direction,
holes first; choice of up to `limit` positions that lie apart. A proposal is located against the forbidden region
(`EdgeRows`) and then passes `Impl::valid`, the exact test on the full outlines. The orders of the choice are made only as
far as they are read (`OnDemand`), and the exact test keeps its last answers per thread (`Overlaps`): neither changes a layout.

**Round and curved sheets** (`merge_stock`, `stock_region`). Such a sheet arrives as one keep-out per point of its outline. From 40
points on curves on, the keep-outs are joined to the free area of the sheet, simplified to the inside (less than 0.01 % of the area),
and one convolution with the turned part gives all positions inside, once per orientation for every sheet and restart. The points of
the curve give no scan rows. The exact test still uses the keep-outs as given. Other sheets take their keep-outs one by one.

**Invariants.**
- Every position that leaves `positions` has passed the exact test. Proxies and no-fit polygons only propose.
- Same input, seed and work (restarts and moves, no time limit) give the same layout for every number of workers: what the
  constructions find is published in their order (`Turns`), the moves are always divided among two layout searches, and a
  no-fit polygon does not depend on which of the two parts was asked for first. This gives work to about two workers; more
  help little without a time limit. With a time limit nobody waits, and the clock decides how much work is done.
- A rotation that is not in the part's list is never used; extra orientations only come from flags.
- With no flag and no fillable hole the layouts are those of the earlier versions (compared from 2.99 on).

**Where to add things.** A new option: a field in `Config` with its default and reason, a flag value in `capi.cpp` and in the
comment of `nest_constructive.h` (never reuse a value), a line in the table below. A new source of positions: a `propose_*`
function. A new move: `layout_search.hpp`. A constant gets a name and one line that says why it has this value.

**How to test.** `ctest` in the build folder (geometry, search, holes, C interface); `python tools/run_tests.py --only constructive`
adds the jobs of the interfaces checked with shapely. For a change that must not alter layouts, run `constructive_bench`
of both builds on the same `.ncb` files with restarts and `NC_LS_MOVES` fixed and compare the CSV files byte for byte. Time is
compared as CPU seconds of the same work, never as wall time.

**Experiment switches** (environment, no part of the interface): `NC_TRACE`, `NC_PROXY_TOL`, `NC_HOLE_PLACES`, `NC_FILL_HOLES`, `NC_ROWS` (0: no regular rows),
`NC_LS_*` and `NC_LARGE_*` (listed with the layout search below).

## Search options

`NcParams.flags` selects optional behaviour; the values are listed in `include/nest_constructive.h`. With no
flag set the search places the same parts in the same positions as before these options existed, only faster.
`16` (priority feedback) and `1024` (completion guide) are the two that paid off in measurements.
`tools/bench3dm/constructive_suite.py` generates seeded synthetic jobs, runs the benchmark binary on them and
checks each layout with the independent validator.

## Benchmark

Export an instance with `tools/bench3dm/export_constructive.py`. Its `--smart` option adds native edge-aligned orientations only where an explicit angle list is absent. `--conservative-proxies` enables containment-verified outer contour approximations for faster no-fit construction. These approximations can miss feasible placements; accepted placements still undergo full material intersection checks. Holes have a separate, bounded contact search.

```powershell
$env:NC_TRACE='1'
src/cpp/constructive/build/Release/constructive_bench.exe input.ncb placements.csv 300 5
python -I tools/bench3dm/validate_constructive_csv.py --input input.ncb --csv placements.csv --out validation
```

Return status zero from the DLL means every requested copy was placed within its input domain. Status one means a partial result. The independent validator must also pass on the original source geometry before claiming a successful benchmark: integer quantization and precomputed offsets can differ from the source outlines.

## Packing axis, layout search, aligned rotations and one-sided proxies

Four options were added after a study of the public record of commercial sequence-based nesting (sources, measurements, wins and losses: [STUDY.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/nestfab_public/STUDY.md)). All are off by default; with none of them set the solver returns the same layouts as before.

| `NcParams.flags` value | `Config` field | Effect |
| ---: | --- | --- |
| 2048 | `pack_axis=1` | Strip along x: positions are tried column by column from the left and the used length is the measure. For one long sheet of which only the used length counts. |
| 4096 | `pack_axis=2` | Strip along y: row by row, used height is the measure. Values 2048 and 4096 together are rejected. |
| 8192 | `layout_search=0.75` | After the constructions, 75 % of the time limit goes to a local search over whole layouts (below). Without a time limit it runs 100 moves per requested copy, half in each of two searches, and is deterministic. |
| 16384 | `align_rotations` | A part that is drawn tilted gets a second set of uniform rotations, which starts at the angle that makes its minimum-area bounding rectangle axis-parallel. Explicit angle lists are not changed. |
| 32768 | `tight_proxies` | No-fit polygons are built on outlines that leave the exact outline to the outside only (below). Includes value 2 (proxies). |
| 65536 | `large_share=0.1` | Large parts first (below). Ignored without value 8192. Includes value 256. |
| 131072 | `part_order=1` | Loose order: the parts are taken in the order given, copies together. A later part may fill a gap on an earlier sheet. Replaces the constructions and the layout search (`ordered_search.hpp`): random restarts that keep the first parts of the best layout, until the time is up. |
| 262144 | `part_order=2` | Strict order: as 131072, but a part that does not fit closes the sheet, and no later part goes back. Not together with 131072. |
| 524288 | `Problem::start` | Go on: `output` holds the layout of an earlier solve of the same input on entry. No constructions; the layout search goes on from it for the whole time. Only with 8192. |

Without a packing axis the measure of a sheet is the smaller of its used width and used height (the remnant of a cut across the sheet). On a strip benchmark that measure rewards a single row along the whole strip; use value 2048 there.

**Layout search** (`include/layout_search.hpp`). A layout is one placement sequence per sheet and a pool of unplaced parts. A move lets a pool part enter a sheet, moves a part to another sheet, exchanges two parts, moves a part within its sequence, or gives a part another orientation or packing corner. The edited sheet keeps the placements before the edit and places the rest again in order: every allowed orientation is asked for its first position in the packing direction, and the orientation whose bounding box ends nearest is kept. Parts that no longer fit go to the pool, and the pool is offered to all sheets again. Moves are accepted by simulated annealing on the objective (unplaced area, or sheets and the fill of the emptiest sheet, or the strip length) minus a weight times the sum of squared sheet fills; a stalled search returns to its best layout. Two memos keep the geometry work low: the answer of a position query per set of placements, and "this part has no position on a sheet that holds at least this set". Every layout that leaves the search is checked again with the exact material test.

**First layout.** With value 8192 and a time limit, a plain greedy layout of all sheets comes before the constructions
(`quick_start`), so that `nc_poll` soon has a layout with every part, or as many as this simple rule can place. The search does not use it: as a start it
hides partial layouts that lead further (on one job 2.42 instead of 2.36 sheets at 10 s). Eight jobs, one thread: all parts are placed after
0.01 to 0.3 s instead of 1.5 to 8 s on five of them, no change on three whose sheets are nearly full. Used sheets after 10 s: 3.002 before,
3.004 after (32 pairs); after 30 s: 2.985 before, 2.976 after (16 pairs).

**What counts in an incomplete layout.** Without value 512 the search follows the solver's rule: the number of placed parts first, then their area. With value 512 the placed area comes first. On a job with more parts than fit the two answers differ: area first fills the sheets with the largest parts and leaves small ones out, parts first leaves out the fewest parts, which are then large ones. Neither is better in general; it is the caller's choice.

**Forced entry (off by default).** On a job with more parts than fit, the search can settle on a layout in which the same parts stay out, because no single move lets one of them in. With `Config::layout_force = n` (or `NC_LS_FORCE=n` for experiments) a stalled search returns to its best layout and lets a waiting part enter by force: the part is put before one of the first `n` parts of a sheet's sequence, or behind them, the sheet is placed again from there, parts that no longer fit go to the pool, and the pool is offered to all sheets. All such entries of the three largest waiting parts are tried once per best layout and are taken in the order of the objective they lead to, one per stall; until the next stall no move may give the entered part up. A complete layout is not affected: with an empty pool nothing enters. On ten generated jobs with more parts than fit (20 s, two seeds) it placed one part more in one job, one part fewer in two and the same number in seven; counted by area it was better on two of five jobs and worse on two. That is no clear gain, so it stays off. It is meant for jobs in which a few large parts decide which parts stay out: measure on the job before relying on it.

**Large parts first (value 65536, off by default).** Whether the large parts of a job fit on its sheets is decided by a few of them and by the angle they stand at: a plate turned by two degrees lets its neighbour slide under it, a crescent only fits diagonally. A part that has no angle list and whose outline covers at least a tenth of the sheet (`Config::large_share`) therefore gets more orientations: the directions of its four longest convex-hull edges, each in four quarter turns, and a grid of ten degrees (`Config::large_grid`). The constructions do not use them. Before the layout search starts, these parts are placed alone (`LayoutSearch::large_first`, at most `Config::large_time` = 30 % of the search time):

1. Greedy starts place them in each start order. If one of them places all, the first phase ends there.
2. Otherwise the groups are chosen (`partition`). A set of large parts is tested on one sheet, and the answer is remembered; copies of one part share it. A plan is the best split of the large parts into at most as many sets as there are sheets, using sets that are known to fit and sets that are not yet given up; the fuller a set is and the more tests it has failed, the less the plan likes it. The most doubtful set of the plan is tested, from the bottom up: a set is tested only when every set with one part less inside it is known to fit, so a pair that cannot share a sheet takes every set that contains it out of the plans at the price of one cheap test. Then the plan is made again. It ends when the plan uses known sets only, when no plan can place more than the layout in hand, or when the time is up.
3. A test starts from the layouts of the smaller sets and lets the missing part enter in each of its orientations at each of the first places of the sequence. A set that failed is tested again with more effort (each part of the sheet turned in each orientation, then moves of the main search, then eight times as many moves) and is then given up together with every set that contains it. The plans are exact (a table over the subsets of the large parts), so this step needs more than one sheet, at most 14 large parts and at most 6000 sets that fit a sheet by area; on other jobs the greedy result stands.

If the layout of the large parts holds more of them than the usual start of the search does, the search starts from it, keeps each large part's orientation as a wish, rejects every move that would give a large part up, and fills the sheets with the other parts. If it does not, the large parts were no obstacle: nothing of the first phase is kept, and the search runs as it would without the option. Experiment switches: `NC_LARGE_SHARE`, `NC_LARGE_GRID` (degrees, 0 = hull edges only), `NC_LARGE_TIME`. With `NC_TRACE=1` every tested set is printed.

Measured against the same search without it (value 256 on both sides, paired runs of 20 s on one thread, every layout valid). On six generated jobs whose sheets are designed from a few large slanted pieces and small ones (`tools/bench3dm/puzzle_jobs.py`, four seeds) every run of both placed all parts; the emptiest sheet was used less in 16 of 24 runs, the same in 5 and more in 3, by job better on five and worse on one, by 0.005 to 0.03 of a sheet. On the fourteen generated jobs of the suite (two seeds) 17 of 28 runs were identical, 4 better and 7 worse, each by at most 0.05 of a sheet or one part: six of those jobs have no large part, and in the others the large parts are no obstacle or are too many for the grouping step. On strip instances whose parts all have an angle list the option changes nothing (four instances checked with fixed work). The option is therefore off by default. Two things to know before turning it on: the first phase takes its time from the search, and the hold changes which parts stay out of a job that does not fit: the large parts are placed and several small ones may stay out instead, so the number of placed parts can be lower than without it.

The first-position query of the search takes its candidates from the corners of the free region (vertices of the united no-fit polygons and their crossings with the sheet domain) instead of scan rows; `positions()` offers it as direction bit 3 with `limit == 1`. Direction bit 2 selects column-major order.

**One-sided proxies.** Value 2 builds no-fit polygons on a simplified outline: Ramer-Douglas-Peucker at a tolerance of 1/2000 of the shorter sheet side, inflated by that tolerance and accepted only if it contains the exact outline. That is safe, but the inflation pushes every edge out, straight ones included, and closes a notch narrower than twice the tolerance. Value 32768 simplifies to the outside only and inflates nothing: a run of concave vertices is shortened with chords (they lie outside the material), a run of convex vertices with the intersection points of edges that are kept, and straight edges, corners between convex and concave stretches and notches of any width stay exactly where they are. The result must contain the exact outline (checked with a boolean difference) or the inflated outline is used instead; an outline whose turns alternate gains nothing and also falls back. Neither kind ever replaces a part by its box or hull, and every placement is still checked against the exact outlines. `NC_PROXY_TOL` sets the tolerance in model units for experiments.

**Exact contact.** With value 32768 two parts can lie edge to edge on the outlines the caller passed, with no room to spare. Outlines that are offset by half the clearance must therefore reach that distance everywhere. An offset whose rounded corners are polygons with the vertices on the arc is short of it by the sagitta of each chord, a few microns with the usual arc tolerance, and a layout can then miss the nominal clearance by that much. Offset with the chords outside the arc or with mitred corners, or add the sagitta to the distance. For a prepared instance `tools/bench3dm/constructive_suite.py run --cover-offsets` grows each offset outline with mitred corners until it covers half the clearance.

**For callers.** Values 1 and 16384 add angles only to a part that has no explicit angle list (`angle_count == 0`). A caller that passes a list for every part gets no aligned rotations: leave the list empty to get the uniform set with the aligned one, or put the angles in the list. The search is single-threaded per worker; each worker runs its own search from the same start with another random stream, and the best layout is returned.

Published basis: decoding a part sequence with a leftmost-lowest rule and searching the sequence by reinsertion and exchange is the method of Burke, Hellier, Kendall and Whitwell (Operations Research 54(3), 2006; 58(4), 2010); the squared-fill term is Falkenauer's bin-packing fitness (1996). Sheets with a pool, the partial re-decode and the memos are additions made here.

Experiment switches, read only when value 8192 is set: `NC_LS_SHARE` (share of the time limit, 1 = no constructions), `NC_LS_MOVES`, `NC_LS_RULE`, `NC_LS_SQUARES`, `NC_LS_TEMPERATURE`, `NC_LS_COOLING`, `NC_LS_PATIENCE`, `NC_LS_STARTS`, `NC_LS_DIRECTIONS`, `NC_LS_TURN`, `NC_LS_CORNER`, `NC_LS_WISH`, `NC_LS_KICK`, `NC_LS_FOLLOW` (chance that an entering part goes directly behind a part of the same shape, turned the same way; off, because it lost on 7 of 12 synthetic jobs and won on 1), `NC_LS_FORCE` (forced entry, above), `NC_LS_RANK` (start from one greedy order alone: 0 area, 1 length, 2 area times length), `NC_LS_HOLD` (the given number of highest-ranked parts that the start places are never given up), `NC_LS_CERT`, `NC_LS_FASTQ`. `NC_TRACE=1` prints a `[nc-ls]` line every five seconds.

## Reference provenance

OpenNest Constructive is independently maintained C++ code. Historical analysis and provenance records are kept privately by the maintainer. This implementation does not claim original-source or full behavioral equivalence.

Current limitations include bounded cavity placement, heuristic orientation sampling, uniform rectangular stock, approximate bulk contours when enabled, and incomplete benchmark optimization. The historical analysis does not establish equivalent numeric weights or runtime defaults.

Completed-sheet pattern recombination is an independent extension: it combines quantity-compatible sheets from different constructions with a bounded native beam, and offers shorter combinations as prefixes for further construction. Post-compaction refill attempts to use newly opened space on the last mutable sheet. Neither feature is claimed to be recovered original source.
