# Build & Publish

For developers. The short version is on the [website](https://petrasvestartas.github.io/OpenNest/developing/).

## 1. Prerequisites

| Tool | Version | For |
|---|---|---|
| CMake | 3.20 or newer | the solvers |
| Visual Studio 2022, Clang or GCC | C++20 | the solvers on Windows, Mac, Linux |
| .NET SDK | 8.0; 9.0 for Grasshopper 2 | the plug-ins |

The solvers need no other library: Clipper2 and pocketfft are in `src/cpp/third_party`.

## 2. How the code is organised

OpenNest has two layers:

- **C++ does the work.** The four engines solve the nests. The shared core, `src/cpp/core`, does the geometry around
  them: offsets, hulls, simplification, sheet layout, box packing, inscribed circles. The core is compiled into
  `nfp_nest`, so there is no extra library to ship.
- **C# and Python are the interface.** The Grasshopper components, the Rhino command and `compas_nest` read the input,
  turn Rhino geometry into plain number arrays, call the C++ functions, and draw or bake the result.

New solver or geometry logic goes into C++, so that all interfaces give the same result. The functions are plain C
functions (a *C ABI*): those of the core start with `on_` and are listed in `on_core_capi.h`. Add new ones at the end;
do not change or remove existing ones.

### How a solve runs

```
interface      Grasshopper, Rhino command, compas_nest: reads curves, hands over plain number arrays
   |
C interface    on_nest_create, on_nest_add_sheet_drawn, on_nest_add_part_drawn, on_nest_solve
   |
NestJob        solve() -> solve_once(), the same steps for every solver
   |
   |  1. prepare   the spacing and the margin go into the outlines (geometry/).
   |               From here on the engines only have to keep outlines from overlapping
   |  2. engine    one of three, for every batch of parts:
   |                 nfp_nest           order and angles by a genetic search
   |                 nest_physics       parts overlap first, then move apart
   |                 nest_constructive  one part after another, many tries
   |  3. improve   exact fit, a search for fewer sheets (fewer_sheets.cpp, sheet_groups.cpp, full_sheets.cpp,
   |               pack_together.cpp),
   |               a tidy finish (tidy/)
   |
result         one transform per copy, and the sheet it lies on (on_nest_result_drawn)
```

All of this except the engines is in `src/cpp/core/`. It calls `nfp_nest` directly and loads the two other engines as libraries
(`job/engines.cpp`). Each engine can also be used alone, through its own C header. `nest_spectral`, the 3D engine, does not go through `NestJob`.

### Where to start reading

| You want to know | Read, in this order |
| --- | --- |
| what a solve does | `src/cpp/core/on_core_capi.h` (nesting job), then `NestJob::solve_once` in `src/cpp/core/job/nest_solve.cpp` |
| how `nfp_nest` works | [how it works](src/cpp/nfp/HOW_IT_WORKS.md), then `placeParts` in `src/cpp/nfp/worker/place_parts.cpp` |
| how `nest_physics` works | [how it works](src/cpp/collision/HOW_IT_WORKS.md), then `solve_steps` in `src/cpp/collision/solver/job/solve_job.hpp` and `run_strip` in `src/cpp/collision/solver/sheets/strip_run.hpp` |
| how `nest_constructive` works | [how it works](src/cpp/constructive/HOW_IT_WORKS.md), then `solve` in `src/cpp/constructive/engine.cpp` and `construct` in `src/cpp/constructive/include/construction.hpp` |
| how `nest_spectral` works | [how it works](src/cpp/packing_3d/HOW_IT_WORKS.md), then `src/cpp/packing_3d/spectral/packer.hpp` |
| how two layouts are compared | `src/cpp/core/job/layout_value.h` |

The sources are listed once, in `src/cpp/core/sources.cmake` and `src/cpp/nfp/sources.cmake`. A program that compiles them
includes these files instead of naming the sources, then a new or moved one does not break its build.

A file with a folder of the same name beside it, as `multi_sheet.hpp` and `multi_sheet/`, is the entry of that folder: read it first.

### Folders

| Folder | What is in it |
|---|---|
| `src/cpp` | everything that calculates: [the solvers and the shared core](src/README.md) |
| `src/api` | everything that calls it: C++, C#, Grasshopper, Rhino, the MCP server |
| `docs` | the website |
| `examples` | programs that use OpenNest, also the ones to download |
| `grasshopper_plugin` | manifests of the Rhino packages |
| [branch `research`](https://github.com/petrasvestartas/OpenNest/tree/research/research) | experiments, studies, long measurements; not in main |
| `tools` | tests, benchmarks, release; `tools/docs` makes the website's pictures and examples |

[compas_nest](https://github.com/petrasvestartas/compas_nest) has this repository as a submodule and compiles the same C++ files.

## 3. Build the native engines

All four, each into its own folder `build`, where the plug-ins look for them:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release      # Windows: -A x64 instead; Mac: add -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"
cmake --build build --config Release
```

One alone: `cmake -S src/cpp/nfp -B build/nfp`, then build it the same way. The libraries hold their C++ runtime, so that they load in Rhino without another installation.

| Library | Folder | C functions |
|---|---|---|
| `nfp_nest` | `src/cpp/nfp`, with `src/cpp/core` | `capi/nfp_nest_capi.h`, `on_core_capi.h` |
| `nest_physics` | `src/cpp/collision` | `nest_physics_capi.h` |
| `nest_constructive` | `src/cpp/constructive` | `include/nest_constructive.h` |
| `nest_spectral` | `src/cpp/packing_3d` | `nest_spectral_capi.h` |

## 4. Build the managed plug-ins

```bash
dotnet build src/api/grasshopper1/opennest_2.csproj -c Release            # Grasshopper 1
dotnet build src/api/rhino_command/opennest_commands.csproj -c Release    # Rhino command
dotnet build src/api/grasshopper2/opennest_gh2.csproj -c Release          # Grasshopper 2, needs SDK 9.0 (8.0 stops with NU1107)
```

| File | Frameworks | Loaded by |
|---|---|---|
| `opennest_2.gha` | `net7.0-windows`, `net7.0`, `net48` | Grasshopper 1 in Rhino 8 and 9. `net48` is for Rhino 8 on .NET Framework, not for Rhino 7 |
| `opennest_commands.rhp` | the same | Rhino 8 and 9 |
| `opennest_gh2.rhp` | `net8.0`, `net48` | Grasshopper 2 in Rhino 9; the packages have `net8.0` |

Build the solvers first: the build copies them beside the `.gha`. If one is missing, the build warns and the component fails in Rhino.

## 5. Run it locally

Close Rhino first, it locks the files. Then copy `opennest_2.gha`, the solver libraries and `opennest_commands.rhp` into one folder, for Grasshopper
`%AppData%\Grasshopper\Libraries`.

On Windows `opennest_gh2.rhp` is in the root of the Rhino 9 package and Rhino finds it. The Mac package still has it in the subfolder `grasshopper2/`,
where users load it by hand, because nobody has tried the root there.

> **To try on a Mac**
>
> 1. Take a Rhino 9 SR2 or newer without OpenNest. Older ones show "initialization failed" for every Grasshopper 2 plug-in (RH-99884).
> 2. Put `opennest_gh2.rhp`, `opennest_2.gha`, `opennest_commands.rhp` and the solvers in one folder and start Rhino with the environment
>    variable `RHINO_PACKAGE_DIRS` set to it.
> 3. The OpenNest tab is there in Grasshopper 1 and 2, also when both are open, and each nests an example.
> 4. The command `OpenNest` works before Grasshopper was opened.
>
> If this works, remove the special case for `mac` in `Build-Pkg` (`publish.yml`) and the manual step from the docs.

## 6. Run the tests

None of them needs Rhino. The solvers are built into `build/tests`.

```bash
python tools/run_tests.py                 # after every change, about ten minutes plus the build
python tools/run_tests.py --full          # before a release: more seeds and jobs, about 16 minutes on four cores
python tools/run_tests.py --base main     # also: the layouts are the same as in main
python tools/run_tests.py --only labels   # some of them; --list shows the names
```

Python needs `numpy`, `scipy`, `shapely` and `rhino3dm`. A test that lacks something is listed as `NOT RUN`, and then `--full` does not pass.
After a change that must only make things faster use `--base`: it compares the layouts of the NFP and 3D solvers number for number.

Long tests are split: `whole solve, 2 of 4` does the second of every four pieces of `solve_test.py`, called with `--part 2/4`
(`src/cpp/core/tests/shares.py`). So `--jobs` runs them side by side; without `--part` a test does all of its pieces.

Documentation: `python tools/check_docs.py`, then `mkdocs build --strict`.

`.github/workflows/checks.yml` runs on every pull request and on every push to `main`: the format, the texts (`check_docs.py`), and
`python tools/check_files.py`, which finds texts for developers that name files that are gone, and source files over 1500 lines.

No automatic test runs the Grasshopper components or the Rhino command. Try them in Rhino before you open a pull request.

## 7. How publishing works

`.github/workflows/publish.yml` runs on every push to `main` and publishes a new version. By hand: Actions, Run workflow, with `minor`, `patch` or `major`.
A commit with `[skip ci]` in its message publishes nothing.

- **Version:** the higher one of `grasshopper_plugin/opennest_win/manifest.yml` and the version on Yak, raised by one, in four numbers (`X.Y.Z.0`).
- **One package, four files:** `rh8_0-win`, `rh8_0-mac`, `rh9_0-win`, `rh9_0-mac`. The Package Manager takes the one for the running Rhino. Grasshopper 1 and
  the command are the same Rhino 8 build in all four; Grasshopper 2 is only in the two for Rhino 9.
- **`rh8_0-win` has two folders,** `net48/` and `net7.0/`, because Rhino 8 on Windows runs on .NET Framework or on .NET. Its root must have no `.rhp` or
  `.gha`: with one, Rhino ignores the folders ([RH-76604](https://mcneel.myjetbrains.com/youtrack/issue/RH-76604)). The other packages are flat.
- **Manifests** (`grasshopper_plugin/*/manifest.yml`): ASCII only, and `version:` with a number only once, because the release replaces every such place.
- **Ids in the manifest** are written by hand under `keywords:`. Grasshopper's [Package Restore](https://developer.rhino3d.com/guides/yak/package-restore-in-grasshopper/)
  finds the package only by them.
- **Check before the push to Yak:** the step "Verify Yak package contents" opens every package and compares files, frameworks and ids. Up to 2.93 a package
  without the `net48/` folder went out, and many users of Rhino 8 saw no components.
- **After it:** the workflow turns `## [Unreleased]` in `CHANGELOG.md` into the entry of the version, commits, sets the tag `v<version>` and makes the GitHub
  release. So run `git pull --rebase` after every push to `main`. Without the secret `YAK_TOKEN` only the push to Yak is left out.

### MCP server

`src/api/mcp/` holds the Python package `opennest-mcp` ([AI (MCP)](docs/mcp.md)). It has its own workflow, `.github/workflows/mcp.yml`,
which runs only for tags `mcp-v<version>`: tests, PyPI, then the MCP registry. For a new version change the number in
`src/api/mcp/pyproject.toml`, `src/api/mcp/server.json` and `src/api/mcp/desktop/`. The solvers come from the
released `compas_nest`.

After a release with new engines, by hand:

1. compas_nest: move `external/nest` to the release, test, tag, push. PyPI follows.
2. Only when the first or second number of compas_nest rises: raise its range in `src/api/mcp/pyproject.toml` and release the server.
3. Only when `src/api/mcp/` has changed: new version, tag `mcp-v<version>`. PyPI and the registry follow.

The [store plugins](https://github.com/petrasvestartas/opennest-mcp-plugin) follow by themselves within a day. `chain.yml` looks every day and is
red when a step is more than two days behind: `python tools/check_chain.py`.

## 8. Maintainer setup

1. Settings, Actions, General: **Read and write permissions**.
2. Secret `YAK_TOKEN`, from `yak login --ci`. It expires; make a new one when the push to Yak is left out.
3. Settings, Pages: **Deploy from a branch**, `gh-pages`.

## 9. How the docs deploy

`.github/workflows/docs.yml` builds the website with MkDocs on every push to `main` that touches `docs/` or `mkdocs.yml`, and writes it to `gh-pages`.
Preview: `pip install mkdocs-material`, then `mkdocs serve`.

Pictures, example pages, downloads and the interactive examples are made by scripts: [tools](tools/README.md).

## 10. Change a solver

Using the solvers is one thing, improving them another. A better solver is mostly a better version of a function that is
already there, not a new one beside it.

| Solver | Decides where a part lies | Decides what is tried next |
| --- | --- | --- |
| `nfp_nest` | `placeParts` in `nfp/worker/place_parts.cpp` | `NestingEngine.cpp`, `nfp/capi/stage_*.cpp` |
| `nest_physics` | `collision/solver/sampler.hpp`, `overlap.hpp` | `optimizer.hpp`, `multi_sheet.hpp`, `group_fill.hpp` |
| `nest_constructive` | `constructive/geometry.cpp` with `geometry/`, `include/construction.hpp` | `include/layout_search.hpp` with its folder, `restarts.hpp` |
| all, after the engine | `core/improve/tidy/` | `core/job/nest_solve.cpp`, `core/improve/sheet_groups.cpp` with `groups/`, `core/improve/pack_together.cpp` |

1. **Show the fault.** Make a small job that goes wrong, or measure the jobs in `tools/bench3dm`.
2. **Read the function that decides it**, and the `HOW_IT_WORKS.md` of the solver: what always holds there must still hold.
3. **Clean first, then change**, in two commits. The first gives the same layouts to the last digit
   (`python tools/run_tests.py --base main`), the second does one thing.
4. **Change the function that is there.** Replace the old way and delete it. No wrapper, no copy with a new name, no switch that stays
   to choose between old and new. Something that helps all solvers goes into `src/cpp/core`.
5. **Measure** old against new with [the fair test](tools/bench3dm/README.md). First count parts placed and sheets used, then the
   material, then the time. A change that is not clearly better stays out, even when the idea is good.
6. **Add a test** that fails without the change.
7. **Review** with [the list for reviewers](.agents/skills/review/SKILL.md), by hand or with an assistant.

A new option comes last: first the field in the C interface, at its end, then every interface.

## 11. Contributing

One topic per pull request, tests run, tried in Rhino, docs updated when behaviour changes, no built binaries. For a bug attach the `.gh`,
`.ghx` or `.3dm` file. Code or an idea from elsewhere: name the source in the file and in [CREDITS.md](CREDITS.md), and keep the
notices that are there.

### Style of the code

The style follows [COMPAS](https://github.com/compas-dev/compas_framework/tree/c3-upgrade). `python tools/format_code.py`
formats everything: C++ with `.clang-format`, C# with CSharpier, Python with Ruff. What the tools do not do:

- **Lines** have at most 100 columns. More than three arguments: one per line. The body of `if` and `for` has its own line.
- **Blank lines** separate setup, every loop or branch, and the return.
- **One variable per line**, also in classes, with its comment on the right.
- **Types are written out.** `auto` only for iterators, lambdas and pairs taken apart; no `var` in C#.
- **`if` and `else`** instead of `? :` for a returned value. A lambda only when it is shorter than a function.
- **Text output** goes through `std::cout` and `std::cerr`, not `printf`.
- **No chains.** An intermediate result gets a name when the line would be too long.
- **Simple first.** The simplest code that does all that is needed. No options, layers or hooks for later, no dead code.
- **Functions** have one task and fit on a screen. A block that needs a heading becomes a function with that name. Return early.
- **Files** have one subject, named in their first lines, and at most 1500 lines. Older ones over it may only get shorter.
- **Names** say what a thing is: `free_area`, not `fa`. The same thing has the same name everywhere. C++: types `CamelCase`,
  the rest `snake_case` (`camelCase` in `src/cpp/nfp`), private members end with `_`.
- **Documentation comments**: one sentence with `///` above types and functions, after a blank line, saying what the thing is or
  does. The C interfaces also say units, what 0 and null mean, and what is returned.
- **Other comments** say why, with the number that proves it: "without this the part is lost, because ...". What the code was
  before belongs in the commit message, long measurements on the branch `research`.
- **Layouts are results.** A cleanup changes no layout, not even the last digit: keep the order of floating-point operations,
  random numbers and containers. The C interfaces only grow.
- **Commits** do one thing: move, rename, format or change behaviour. A changed rule or a repaired fault comes with a test.

OpenNest is released under the **MIT License** (2019–2026 Petras Vestartas).
