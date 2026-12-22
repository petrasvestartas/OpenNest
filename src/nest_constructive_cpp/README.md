# OpenNest constructive solver

An independent C++17 solver alongside the existing OpenNest engines. The immediate acceptance target is all 58 boat parts on five sheets, with the original 10 mm clearance and 15 mm sheet margin independently verified. **That target has not yet been achieved by this engine.** Grasshopper integration is deferred until it is.

Two initial 300-second runs, before the newer prefix/pattern search changes, produced independently valid partial layouts:

| Rotation search | Placed on five sheets | Minimum source clearance | Minimum source margin |
| --- | ---: | ---: | ---: |
| Four cardinal angles | 55/58 | 10.7669 mm | 15.0091 mm |
| Eight regular angles plus hull-edge angles | 53/58 | 10.4742 mm | 15.0086 mm |

These are individual bounded runs, not evidence that additional angles are generally worse. Inputs, output CSVs, independent checks, and binary hashes are recorded under `tools/bench3dm/out/constructive_native/baseline_runs_manifest.json`.

The DLL and command-line benchmark perform geometry, search, parallel strategy selection, cached no-fit calculations, and sheet-tail rebuilding in C++. They do not invoke the existing nesting or physics engines. Python utilities only export benchmark geometry and independently validate results.

## Build and test

From the repository root, with Visual Studio 2022 C++ tools and CMake:

```powershell
cmake -S src/nest_constructive_cpp -B src/nest_constructive_cpp/build -A x64
cmake --build src/nest_constructive_cpp/build --config Release --parallel 8
ctest --test-dir src/nest_constructive_cpp/build -C Release --output-on-failure
```

The outputs are `build/Release/nest_constructive.dll` and `build/Release/constructive_bench.exe`. The public ABI is in `include/nest_constructive.h`. Geometry passed to the ABI is already offset for the required spacing; the DLL does not silently add another part offset.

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
src/nest_constructive_cpp/build/Release/constructive_bench.exe input.ncb placements.csv 300 5
python -I tools/bench3dm/validate_constructive_csv.py --input input.ncb --csv placements.csv --out validation
```

Return status zero from the DLL means every requested copy was placed within its input domain. Status one means a partial result. The independent validator must also pass on the original source geometry before claiming a successful benchmark: integer quantization and precomputed offsets can differ from the source outlines.

## Packing axis, layout search, aligned rotations and one-sided proxies

Four options were added after a study of the public record of commercial sequence-based nesting (sources, measurements, wins and losses: `research/nestfab_public/STUDY.md`). All are off by default; with none of them set the solver returns the same layouts as before.

| `NcParams.flags` value | `Config` field | Effect |
| ---: | --- | --- |
| 2048 | `pack_axis=1` | Strip along x: positions are tried column by column from the left and the used length is the measure. For one long sheet of which only the used length counts. |
| 4096 | `pack_axis=2` | Strip along y: row by row, used height is the measure. Values 2048 and 4096 together are rejected. |
| 8192 | `layout_search=0.75` | After the constructions, 75 % of the time limit goes to a local search over whole layouts (below). Without a time limit it runs 100 moves per requested copy and is deterministic for one worker. |
| 16384 | `align_rotations` | A part that is drawn tilted gets a second set of uniform rotations, which starts at the angle that makes its minimum-area bounding rectangle axis-parallel. Explicit angle lists are not changed. |
| 32768 | `tight_proxies` | No-fit polygons are built on outlines that leave the exact outline to the outside only (below). Includes value 2 (proxies). |

Without a packing axis the measure of a sheet is the smaller of its used width and used height (the remnant of a cut across the sheet). On a strip benchmark that measure rewards a single row along the whole strip; use value 2048 there.

**Layout search** (`include/layout_search.hpp`). A layout is one placement sequence per sheet and a pool of unplaced parts. A move lets a pool part enter a sheet, moves a part to another sheet, exchanges two parts, moves a part within its sequence, or gives a part another orientation or packing corner. The edited sheet keeps the placements before the edit and places the rest again in order: every allowed orientation is asked for its first position in the packing direction, and the orientation whose bounding box ends nearest is kept. Parts that no longer fit go to the pool, and the pool is offered to all sheets again. Moves are accepted by simulated annealing on the objective (unplaced area, or sheets and the fill of the emptiest sheet, or the strip length) minus a weight times the sum of squared sheet fills; a stalled search returns to its best layout. Two memos keep the geometry work low: the answer of a position query per set of placements, and "this part has no position on a sheet that holds at least this set". Every layout that leaves the search is checked again with the exact material test.

**What counts in an incomplete layout.** Without value 512 the search follows the solver's rule: the number of placed parts first, then their area. With value 512 the placed area comes first. On a job with more parts than fit the two answers differ: area first fills the sheets with the largest parts and leaves small ones out, parts first leaves out the fewest parts, which are then large ones. Neither is better in general; it is the caller's choice.

**Forced entry (off by default).** On a job with more parts than fit, the search can settle on a layout in which the same parts stay out, because no single move lets one of them in. With `Config::layout_force = n` (or `NC_LS_FORCE=n` for experiments) a stalled search returns to its best layout and lets a waiting part enter by force: the part is put before one of the first `n` parts of a sheet's sequence, or behind them, the sheet is placed again from there, parts that no longer fit go to the pool, and the pool is offered to all sheets. All such entries of the three largest waiting parts are tried once per best layout and are taken in the order of the objective they lead to, one per stall; until the next stall no move may give the entered part up. A complete layout is not affected: with an empty pool nothing enters. On ten generated jobs with more parts than fit (20 s, two seeds) it placed one part more in one job, one part fewer in two and the same number in seven; counted by area it was better on two of five jobs and worse on two. That is no clear gain, so it stays off. It is meant for jobs in which a few large parts decide which parts stay out: measure on the job before relying on it.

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
