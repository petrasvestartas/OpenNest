# nfp: the no-fit polygon solver (OpenNest1/2)

Paths without a folder in front are in `src/cpp/nfp`.

Builds `nfp_nest` (shared library, C ABI in `capi/nfp_nest_capi.h`). It also carries `src/cpp/core`.
Grasshopper, the Rhino command, compas_nest, the .NET API and the MCP server all call this one library.

    cmake -S src/cpp/nfp -B build/nfp -DCMAKE_BUILD_TYPE=Release -DNFP_BUILD_TESTS=ON
    cmake --build build/nfp -j2

## Architecture

### Data flow

    nfp_nest_ex (flat arrays, NfpParams, NfpOptions)
      -> solve()          capi/nfp_nest_capi.cpp   the stages in order, each calls solve() again
      -> search()         capi/search.inc          NestConfig, NestingContext; rectangles go to RectPack.h
      -> NestingContext   one genetic search: GeneticAlgorithm proposes order + angle per part,
         NestingEngine    evaluates a generation (launchWorkersParallel),
         NfpWorker        places one individual (placeParts) and returns its fitness
      -> readOutputs()    one position per copy, relative to the sheet's lowest corner

`Job` and `Layout` (`capi/solve.h`) are views of the caller's input and output arrays. A stage is one function
`int xSolve(job, params, options, out)`: it builds its own arrays, makes a `Job` of them, calls `solve()` and maps
the positions back. `capi/solve.h` names every stage and holds the state of a call; each part includes it and
compiles alone (target `nfp_capi_parts`), so the include order does not matter.

### Stages of a call

| stage | file | what it does | runs when |
|---|---|---|---|
| holes of parts | `capi/stage_holes.inc` | nests small parts into every hole first, offers a part with its filled holes as one block, keeps the better of this and the usual search | a part has holes, no order to keep |
| tidy | `capi/stage_tidy.inc` | the search, then `on_core::tidy_layout` | `tidy` |
| exact fit | `capi/stage_exact_fit.inc` | the search; if parts that can fit are left out or sheets wasted: searches with exact positions, boxes, plain quarter turns (a quarter as long when the sheets cannot hold all parts) | `exactFit` 1 |
| thin outlines | `capi/stage_thin_outlines.inc` | outlines with fewer points, never smaller, notches kept | `thinOutlines` |
| blocks | `capi/stage_blocks.inc` | the search, then the job with pairs and rows of four as one part | `blocks`, no order |
| simplified search | `capi/stage_simplified_search.inc` | search on enclosing outlines, one placement on the given ones | `simplifiedSearch` |
| search | `capi/search.inc` | rectangle packer or genetic search | always |

The interfaces set `exactFit` and `thinOutlines`, and `extendedSearch` with the gravity placement when OpenNest2 is the solver asked for (`src/cpp/core/job/nest_job.cpp`; the engine leaves it out with a strict order); Tidy adds `tidy` and `blocks`.

### Placing one individual (`NfpWorker::placeParts`, `worker/place_parts.inc`)

`placeParts` is the loop over sheets and parts; each step of a placement is a named function of the same file:

| step | function | state it uses |
|---|---|---|
| parts as drawn, symmetry, parts at the angles of their genes | `startIndividual` | fills `Individual` |
| the angles at which a part fits the empty sheet | `collectCandidates` (`CandidateList`: own angles, grid, rescue) | `Individual`, the sheet's regions |
| first part of a sheet | `firstPosition` | candidates |
| box or hull of the layout so far | `measureLayout` | `OpenSheet` |
| per candidate angle: free region = sheet region minus the union of the no-fit polygons | `freeRegion` | `Step` (read-only, shared by threads) |
| per candidate angle: score of every corner, near ties by contact length | `bestPosition`, `mostContact` | `Step`, `LayoutSoFar` |
| all angles (threads), best one | `evaluateCandidates`, `pickWinner` | `CandResult` per angle |
| score of the finished sheet | `measureSheet` | `OpenSheet` |

`Individual`: what stays the same for all parts of the individual. `OpenSheet`: the sheet being filled (placed
parts, positions, union cache, angles without room). `Step`: one part to be added. Pair polygons come from
`getOuterNfp` (cached per pair and relative angle), inner-fit regions from `getInnerNfp`; Clipper2 works on an
integer grid of `1 / clipperScale`.

Fitness = sheets (by area) + width used on the last sheet + a large penalty per part left out.

What is left in `placeParts` (about 250 lines) is the order of things: opening and closing sheets, the fitness
sum, and the rules of strict order (`placeTogether`, which places a sheet anew through `placeParts` itself, and
the breaks that close a sheet). These share six or more variables of the two loops and leave them with `break`
and `continue`; as functions they would take all of them as arguments and return which loop to leave. That
would move the complexity, not remove it, so the split stops there.

### Invariants

- **C ABI is append-only.** `NfpParams` is frozen at 152 bytes; new options go to the end of `NfpOptions`,
  read only when `structSize` covers them (`NFP_HAS_OPTION`). `tools/api_test` compares the header with C#.
- **Same seed, same layout**, whatever the number of threads: threads only fill caches and evaluate
  candidates whose results are merged in a fixed order. Caches are keyed by geometry and angle only.
- **Rotation limits hold exactly**: a part with its own number of steps never leaves its grid
  (`rotationCount`); stages that turn parts map the angle back onto it.
- **Order**: loose and strict never reorder parts (`NestConfig::inputOrder`, `strictOrder`); holes, tidy and
  blocks are off then.
- **No part smaller than drawn**: every stage that changes outlines only grows them (holes only shrink).
- **Stop** (`nfp_cancel`) holds for the whole call and returns the best layout so far; progress never steps back.
- One call at a time per process: the engine keeps state in globals (`capi/solve.h`, `NfpWorker` statics).
- One translation unit each for the C API and for `NfpWorker`: `opennest_job`, `tools/web/wasm.sh` and compas_nest
  (another repository) list the engine's sources by name, so the parts are `.inc` files included by
  `capi/nfp_nest_capi.cpp` and `NfpWorker.cpp`. A new `.cpp` needs a line in all three lists at the same time.
  The parts of `NfpWorker.cpp` (`worker/*.inc`) are member functions of one class and share its file-local
  helpers; they are a split by task, not modules.

### Where to add things

- A new option: append to `NfpOptions` (header, static_assert, C# `NfpNestWrapper.cs`, ctypes mirrors in
  `tools/`), then either a field of `NestConfig` set in `searchConfig()` or a new `stage_*.inc`: its function
  declared in `capi/solve.h`, one line in `solve()`, one in `NFP_CAPI_PARTS` of CMakeLists.txt.
- A new placement rule: `PlacementTypeEnum` and the scoring loop of `placeParts`.
- Shared geometry (areas, offsets, reduced rings, tidy): `src/cpp/core`, not here.
- Constants live beside their use with the measurement that chose them (`kThinAllowanceShare`, `kGain`, ...).

### Testing

    python tools/run_tests.py                         quick set
    python tools/run_tests.py --full --base v2.107.0.0 also: same layouts as that version
    python src/cpp/nfp/tools/speed_bench.py NEW.so --against OLD.so     CPU time and layout hash per job
    python src/cpp/nfp/tools/version_compare.py run --libs old=OLD.so,new=NEW.so --out DIR
    python src/cpp/nfp/tools/version_compare.py table DIR/*.jsonl       parts, sheets, length, CPU, validity

    python src/cpp/nfp/tools/version_compare.py same old new DIR/*.jsonl  same layouts, number for number?

A refactoring commit must pass `same`; a commit that changes layouts shows its table. CPU seconds under load
differ by 5 % between two runs: for smaller claims count work (`NFP_PROFILE`) or repeat in turn (`--reps`). `NFP_PROFILE=1` prints the time per phase of `placeParts`; `NFP_THREADS=N` limits threads.

[RESEARCH_NOTES.md](https://github.com/petrasvestartas/OpenNest/blob/research/src/cpp/nfp/RESEARCH_NOTES.md) is the log of experiments, [speed/nfp.md](https://github.com/petrasvestartas/OpenNest/blob/research/research/speed/nfp.md) the speed study.
