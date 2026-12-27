# Build & Publish

For developers who build OpenNest from source or contribute to it. A short version is on the [website](https://petrasvestartas.github.io/OpenNest/developing/). This file covers the toolchains, how to build the four native C++ engines and the three managed plug-ins (Grasshopper 1, the Rhino command, and Grasshopper 2), how to load the result into Rhino, and how publishing + docs deploy.

## 1. Prerequisites

| Tool | Version | Used for |
|---|---|---|
| CMake | 3.20+ | Configuring/building the native engines |
| MSVC | Visual Studio 2022 (Windows) | Compiling the C++ DLLs on Windows |
| Clang | default toolchain (macOS) | Compiling the C++ dylibs on macOS |
| .NET SDK | **8.0** or newer; **9.0** for Grasshopper 2 | Building the three managed plug-ins |

> **Note**
>
> You need the SDK even though most targets are `net7.0` / `net48`: Grasshopper 2 is `net8.0`. Building the `net48` target on Windows works because the projects set `EnableWindowsTargeting=true`.

All engines are **fully self-contained** — no external dependencies. Everything they need is **vendored** in-repo: Clipper2 in `src/opennest_cpp` (`nest_constructive` and `opennest_job` use the same files), pocketfft in `src/nest_spectral_cpp`.

## 2. How the code is organised

OpenNest has two layers:

- **C++ does the work.** The four engines solve the nests. The shared core, `src/opennest_core`, does the geometry around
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
C interface    opennest_core/on_core_capi.h: on_nest_create, on_nest_add_sheet_drawn, on_nest_add_part_drawn, on_nest_solve
   |
NestJob        opennest_core/nest_solve.cpp: solve() -> solve_once(), the same steps for every solver
   |
   |  1. prepare   the spacing and the margin go into the outlines (clearance.cpp, ring_math.cpp).
   |               From here on the engines only have to keep outlines from overlapping
   |  2. engine    one of three, for every batch of parts:
   |                 nfp_nest           opennest_cpp            order and angles by a genetic search
   |                 nest_physics       nest_physics_cpp        parts overlap first, then move apart
   |                 nest_constructive  nest_constructive_cpp   one part after another, many tries
   |  3. improve   exact fit, a search for fewer sheets (fewer_sheets.cpp, sheet_groups.cpp),
   |               a tidy finish (tidy_layout.cpp)
   |
result         one transform per copy, and the sheet it lies on (on_nest_result_drawn)
```

Paths are below `src/`. The core calls `nfp_nest` directly and loads the two other engines as libraries (`opennest_core/engines.cpp`). Each engine
can also be used alone, through its own C header. `nest_spectral`, the 3D engine, does not go through `NestJob`.

### Where to start reading

| You want to know | Read, in this order |
| --- | --- |
| what a solve does | `opennest_core/on_core_capi.h` (nesting job), then `NestJob::solve_once` in `opennest_core/nest_solve.cpp` |
| how the NFP engine works | [`opennest_cpp/README.md`](src/opennest_cpp/README.md), then `placeParts` in `opennest_cpp/src/worker/place_parts.inc` |
| how the collision engine works | [`nest_physics_cpp/README.md`](src/nest_physics_cpp/README.md), then `run_strip` in `nest_physics_cpp/solver/driver.hpp` |
| how the constructive engine works | [`nest_constructive_cpp/README.md`](src/nest_constructive_cpp/README.md), then `Search::construct` in `nest_constructive_cpp/engine.cpp` |
| how the 3D engine works | [`nest_spectral_cpp/README.md`](src/nest_spectral_cpp/README.md), then `nest_spectral_cpp/spectral/packer.hpp` |
| how two layouts are compared | `opennest_core/layout_value.h` |

The `.inc` files in `opennest_cpp` are parts of one source file each: `NfpWorker.cpp` and `nfp_nest_capi.cpp` include them.
Other projects list the sources of the engines by name, so a new `.cpp` file breaks their build until their list follows.

### Folders

| Folder | Builds / contains |
|---|---|
| `src/opennest_cpp` | `nfp_nest.dll` — NFP/SVGnest GA engine. Vendored Clipper2 (static). C++17. The C ABI is in `src/capi/nfp_nest_capi.{h,cpp}`. |
| `src/nest_physics_cpp` | `nest_physics.dll` — physics/overlap-relaxation (collision) solver. Header-only, threads only, no external deps. C++20. C ABI in `nest_physics_capi.{h,cpp}`. |
| `src/nest_spectral_cpp` | `nest_spectral.dll` — 3D mesh nesting by spectral/FFT packing (the `OpenNest3D` component). Vendored header-only pocketfft; CPU by default, optional cuFFT backend with `-DNEST_SPECTRAL_CUDA=ON`. C++17. C ABI in `nest_spectral_capi.{h,cpp}`. |
| `src/nest_constructive_cpp` | `nest_constructive.dll` — constructive search on identical rectangular sheets (the `OpenNestConstructive` component). C++17. C ABI in `include/nest_constructive.h`. |
| `src/opennest_core` | The shared core described above. No library of its own: its sources are compiled into `nfp_nest`. C ABI in `on_core_capi.h`, tests in `tests/core_test.py`. |
| `src/opennest_job` | `opennest_job` — command-line worker, JSON in and out, on top of `nest_physics`. See [Command line](docs/api/command_line.md). |
| `src/opennest_2` | `opennest_2.gha` — the C# **Grasshopper 1** plug-in (components) + the shared nesting/`nest_geo`/`nest_sheets` logic the other managed projects reuse. |
| `src/opennest_commands` | `opennest_commands.rhp` — the **Rhino command** plug-in (`OpenNest` command). Reuses `opennest_2` via a project reference. |
| `src/opennest_gh2` | `opennest_gh2.rhp` — the **Grasshopper 2** plug-in (Rhino 9 only). Built against the released Grasshopper 2 SDK. |
| `src/opennest_console` | Console program (`net9.0`) for trying the engines without Rhino. |
| `tools/` | `gen_example_docs.py` (generates the C++/C# example pages), `pack_examples.py` (zips the per-language download projects), `gen_figures.py` (figures), `gen_players.py` (interactive examples), `test_players.py` (clicks through them), `derive_ghx.py` (the script-made Grasshopper examples), `check_docs.py` (links and example files). |
| `examples/downloads/{cpp,csharp,python}` | Self-contained, runnable example projects (one per API example) that are zipped into `docs/api/*/downloads/`. |
| `docs/` | MkDocs Material source. `overrides/` holds the header template override (inline section tabs). |
| `grasshopper_plugin/` | Yak manifests per platform (`opennest_win/`, `opennest_mac/`). |
| `.github/` | CI workflows (`publish.yml`, `docs.yml`), PR/issue templates. |

> **The Python package uses the same C++**
>
> The Python package **[compas_nest](https://github.com/petrasvestartas/compas_nest)** does **not** keep its own copy of the engines. It includes *this repo* as a git submodule and compiles the C++ sources from it. Updating compas_nest to a new engine is just bumping that submodule, so the C++ here is the one source both packages build from.

## 3. Build the native engines

Each engine is its own standalone CMake project, so you *can* configure and build them **one folder at a time**. Each produces a self-contained shared library (no `lib` prefix, to match the P/Invoke names). Build **all of them** — the `.gha` copies whichever ones it finds and warns about the rest (see [§4](#4-build-the-managed-plug-ins)).

> **Or build them all at once**
>
> The repo-root `CMakeLists.txt` is an `ExternalProject` superbuild over the four standalone projects (their own `CMakeLists.txt` files are used unchanged), and it puts each library where §4 expects it: `src/<engine>/build/Release/` on Windows, `src/<engine>/build/` on macOS and Linux:
>
> ```powershell
> cmake -S . -B build -A x64
> cmake --build build --config Release
> ```
>
> Drop `-A x64` on macOS and Linux; there, add `-DCMAKE_BUILD_TYPE=Release`. The per-folder commands below are still the way to pass per-engine flags such as `-DNEST_SPECTRAL_CUDA=ON` or `-DCMAKE_OSX_ARCHITECTURES`.
>
> **Self-contained DLLs**
>
> Every engine links the **static MSVC runtime** (`/MT`) on Windows (and `-static-libgcc -static-libstdc++` under GCC), so the resulting DLL/dylib has no external runtime dependency and loads in Rhino without the VC++ redistributable.

### Windows (MSVC, x64)

```powershell
# nfp_nest.dll  ->  src/opennest_cpp/build/Release/nfp_nest.dll
cmake -S src/opennest_cpp -B src/opennest_cpp/build -A x64
cmake --build src/opennest_cpp/build --config Release

# nest_physics.dll  ->  src/nest_physics_cpp/build/Release/nest_physics.dll
cmake -S src/nest_physics_cpp -B src/nest_physics_cpp/build -A x64
cmake --build src/nest_physics_cpp/build --config Release

# nest_spectral.dll  ->  src/nest_spectral_cpp/build/Release/nest_spectral.dll
cmake -S src/nest_spectral_cpp -B src/nest_spectral_cpp/build -A x64
cmake --build src/nest_spectral_cpp/build --config Release

# nest_constructive.dll  ->  src/nest_constructive_cpp/build/Release/nest_constructive.dll
cmake -S src/nest_constructive_cpp -B src/nest_constructive_cpp/build -A x64
cmake --build src/nest_constructive_cpp/build --config Release
```

### macOS (Clang)

Drop `-A x64`. To match CI's universal build, pass the OSX arch flag (every engine needs it explicitly):

```bash
cmake -S src/opennest_cpp      -B src/opennest_cpp/build      -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"
cmake --build src/opennest_cpp/build --config Release

cmake -S src/nest_physics_cpp  -B src/nest_physics_cpp/build  -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"
cmake --build src/nest_physics_cpp/build --config Release

cmake -S src/nest_spectral_cpp -B src/nest_spectral_cpp/build -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64"
cmake --build src/nest_spectral_cpp/build --config Release
```

### Linux (GCC)

There is no Rhino for Linux, but the engines build there. This is useful for tests and for `compas_nest`:

```bash
cmake -S src/opennest_cpp     -B build/nfp     -DCMAKE_BUILD_TYPE=Release
cmake --build build/nfp --target nfp_nest -j2          # build/nfp/nfp_nest.so

cmake -S src/nest_physics_cpp -B build/physics -DCMAKE_BUILD_TYPE=Release
cmake --build build/physics --target nest_physics -j2  # build/physics/nest_physics.so
```

`nest_spectral` and `nest_constructive` build the same way.

> **Optional flags**
>
> `nest_physics` can additionally build a standalone CLI with `-DNEST_PHYSICS_BUILD_CLI=ON`. `nest_spectral` builds CPU-only by default; `-DNEST_SPECTRAL_CUDA=ON` adds the cuFFT backend (needs the CUDA toolkit to build, but not to run — the DLL still loads and falls back to the CPU path on machines without a GPU).

## 4. Build the managed plug-ins

Build them with the .NET SDK:

```powershell
dotnet build src/opennest_2/opennest_2.csproj             -c Release   # GH1 components (.gha)
dotnet build src/opennest_commands/opennest_commands.csproj -c Release   # Rhino command (.rhp)
dotnet build src/opennest_gh2/opennest_gh2.csproj          -c Release   # Grasshopper 2 (.rhp, Rhino 9)
```

> **SDK version for Grasshopper 2**
>
> `opennest_2` builds with SDK 8.0. With SDK 8.0.428, restoring `opennest_gh2` stops with error `NU1107`, because
> Grasshopper 1 and 2 ask for different RhinoCommon versions. SDK 9.0.321 builds it.

| Project | Output | Target frameworks | Loaded by |
|---|---|---|---|
| `opennest_2` | `opennest_2.gha` | `net7.0-windows`, `net7.0`, `net48` | Grasshopper 1 (Rhino 8, and classic GH in Rhino 9). All three TFMs build against the **Grasshopper 8** SDK — `net48` is the Rhino-8/.NET-Framework build, **not** a Rhino 7 build |
| `opennest_commands` | `opennest_commands.rhp` | `net7.0-windows`, `net7.0`, `net48` | Rhino's command line. Built for Rhino 8; Rhino 9 loads the same file |
| `opennest_gh2` | `opennest_gh2.rhp` | `net8.0`, `net48` | Grasshopper 2 (Rhino 9 only). The packages contain the `net8.0` build |

A `PostBuild` target copies each native engine library next to the `.gha`, straight out of its CMake build directory (guarded by `Exists(...)`, so a missing source is skipped — with a build warning, see below):

| Native lib | Windows source | macOS source |
|---|---|---|
| `nest_physics` | `../nest_physics_cpp/build/Release/nest_physics.dll` | `../nest_physics_cpp/build/nest_physics.dylib` |
| `nfp_nest` | `../opennest_cpp/build/Release/nfp_nest.dll` | `../opennest_cpp/build/nfp_nest.dylib` |
| `nest_spectral` | `../nest_spectral_cpp/build/Release/nest_spectral.dll` | `../nest_spectral_cpp/build/nest_spectral.dylib` |
| `nest_constructive` | `../nest_constructive_cpp/build/Release/nest_constructive.dll` | `../nest_constructive_cpp/build/nest_constructive.dylib` |

> **Build the engines before the plug-in**
>
> Nothing is staged by hand any more. `nest_physics.dll` used to be copied from a **checked-in DLL next to the csproj**, so a rebuilt engine never reached the `.gha` (and never reached users); that file is gone and the copy now reads `build/Release/` like its siblings. Skip step 3 and each missing engine produces a build warning — `<engine> engine not built - <component> will fail at runtime` — and the corresponding P/Invoke throws `DllNotFoundException` once you run the component in Rhino.

## 5. Run it locally

### Users — Rhino Package Manager

Run `_PackageManager`, search **OpenNest**, install. The Package Manager picks the distribution matching your Rhino (it installs on Rhino 8 **and** 9), delivering the **Grasshopper 1 components** and the **`OpenNest` Rhino command**. No build required.

> **Both Rhino 8 .NET runtimes are covered**
>
> Rhino 8 on Windows runs on either .NET Core or .NET Framework 4.8 (`_SetDotNetRuntime`), and a .NET Core `.gha` cannot load under .NET Framework. The `rh8_0-win` package therefore ships **both** builds in per-framework folders (`net48/` and `net7.0/`), so the components appear whichever runtime Rhino is on — **no manual runtime switch**. See [§7](#7-how-publishing-works).

### Grasshopper 2 (Rhino 9)

On Windows `opennest_gh2.rhp` is in the root of the Rhino 9 package, next to `opennest_2.gha` and the engines. Rhino finds it
there and Grasshopper 2 shows the OpenNest tab. Tried in Rhino 9.2 with Grasshopper 1 open at the same time; an early
Rhino 9 WIP crashed on it.

> **To try on a Mac**
>
> The Mac package still has the files in the subfolder `grasshopper2/`, and users load `opennest_gh2.rhp` once by hand,
> because nobody has tried the root there:
>
> 1. Take a Rhino 9 SR2 or newer without OpenNest. Older ones show "initialization failed" for every Grasshopper 2
>    plug-in (RH-99884).
> 2. Put `opennest_gh2.rhp`, `opennest_2.gha`, `opennest_commands.rhp` and the engines in one folder and start Rhino with
>    the environment variable `RHINO_PACKAGE_DIRS` set to it.
> 3. The OpenNest tab is there in Grasshopper 1 and in Grasshopper 2, also when both are open, and each nests an example.
> 4. The command `OpenNest` works before Grasshopper was opened.
>
> If this works, remove the special case for `mac` in `Build-Pkg` (`publish.yml`) and the manual step from the docs.

### Developers — load your local build

Close Rhino, then copy the built `.gha` + the native DLLs into the Grasshopper **Libraries** folder (`%AppData%\Grasshopper\Libraries`), and the `.rhp`s where Rhino/GH2 expect them.

> **Quit Rhino fully before refreshing**
>
> Rhino file-locks the loaded `.gha`/`.rhp` and native DLLs while running, so a rebuild cannot overwrite the installed copy. **Close Rhino completely** before copying a new build in, then restart.

## 6. Run the tests

None of these need Rhino. One command builds the engines into `build/tests` and runs the tests of all engines:

```bash
python tools/run_tests.py                 # after every change, about a minute plus the build
python tools/run_tests.py --full          # before a release: more seeds and jobs, about ten minutes
python tools/run_tests.py --base main     # also: the layouts are the same as in main
```

Run it with a Python that has `numpy`, `scipy`, `shapely` and `rhino3dm`. A test that lacks something is listed as
`NOT RUN`, and then `--full` does not pass. `--only NAME` runs a part of the tests.

After a change that must only make things faster, use `--base`: it compares the layouts of the NFP and 3D engines bit
for bit with the other version. A change that is meant to give other layouts fails this comparison.

To run a single test by hand, build its engine first ([section 3](#3-build-the-native-engines)) and replace `<nfp_nest>`
by the path of the library, for example `build/nfp/nfp_nest.so`:

| What | Command |
| --- | --- |
| Shared core, for example box packing and inscribed circles | `python src/opennest_core/tests/core_test.py <nfp_nest>` |
| All steps of a nest in one call | `python src/opennest_core/tests/solve_test.py <nfp_nest> <nest_physics> <nest_constructive>` |
| Cut lines | `python src/opennest_core/tests/cut_lines_test.py <nfp_nest> [<nest_physics>]` |
| Labels | `python src/opennest_core/tests/labels_test.py <nfp_nest>` |
| Plug-in without Rhino, older callers and files | `python tools/plugin_test/plugin_test.py <nfp_nest> <nest_physics> <nest_constructive>` |
| Flat plates | `python src/opennest_core/tests/plates_test.py <nfp_nest>` |
| Bodies with pockets, meshes | `python src/opennest_core/tests/bodies_test.py <nfp_nest>` |
| Repair of drawings | `python src/opennest_core/tests/drawing_test.py <nfp_nest>` |
| Nest report | `python src/opennest_core/tests/report_test.py <nfp_nest>` |
| Rotation limits per part | `python src/opennest_cpp/tests/part_rotations_test.py <nfp_nest>` |
| Input order | `python src/opennest_cpp/tools/input_order_test.py <nfp_nest>` |
| Input order, strict | `python src/opennest_cpp/tests/strict_order_test.py <nfp_nest>` |
| `nest_constructive` | `cmake --build src/nest_constructive_cpp/build --config Release`, then `ctest --test-dir src/nest_constructive_cpp/build -C Release` |
| Grasshopper 2 plug-in: ids, icons, rules for opening Grasshopper 1 files | `dotnet run -c Release --project tools/gh2_test/gh2_test.csproj` |
| Documentation | `python tools/check_docs.py`, then `mkdocs build --strict` |

Test the command-line worker with an example job, then check the layout it wrote. The check measures the real gaps
between the parts and needs the Python package `shapely`:

```bash
cmake -S src/opennest_job -B build/job -DCMAKE_BUILD_TYPE=Release
cmake --build build/job --config Release
build/job/opennest_job src/opennest_job/examples/clearance.json result.json
python tools/opennest_job_check.py src/opennest_job/examples/clearance.json result.json
```

The C++ and C# example programs also work as a quick test of the engines:

```bash
cmake -S examples -B examples/build
cmake --build examples/build --config Release
cmake --build examples/build --target run_examples --config Release
```

> **What the tests do not cover**
>
> No automatic test runs the Grasshopper components or the Rhino command. Try them in Rhino with real geometry before
> you open a pull request.

## 7. How publishing works

Publishing is automated by the **Build & Publish (Windows + macOS → Yak)** workflow (`.github/workflows/publish.yml`).

- **Trigger:** every **push to `main`** auto-publishes a new version. A manual **Actions → Run workflow** is also available, with a `bump` input (`minor` / `patch` / `major`).
- **Version auto-bump:** the canonical version is `grasshopper_plugin/opennest_win/manifest.yml`; the base is the **max** of that and the live Yak version, bumped to a 4-part `X.Y.Z.0` string in both manifests.
- **Build matrix:** the `mac` job builds the engines as **universal** (`x86_64;arm64`) dylibs; the `windows` job (`needs: mac`) builds the Windows x64 DLLs + all three plug-ins, then assembles **four Yak distributions of one package** on the Windows runner.
- **Four distributions, one package:** the same `OpenNest` version ships as `rh8_0-win`, `rh8_0-mac` and `rh9_0-win`, `rh9_0-mac`. The Package Manager installs the one matching the running Rhino — so GH1 + the command auto-install on **Rhino 8 and 9, Windows and macOS**.
- **`rh8_0-win` is .NET multi-targeted:** it is the only configuration where two runtimes exist, so that package uses Yak's per-framework folders (supported since Rhino 8.2, [RH-76604](https://mcneel.myjetbrains.com/youtrack/issue/RH-76604)) instead of a flat root:

    ```text
    opennest-<next version>-rh8_0-win.yak   # yak lowercases the package name and drops the manifest's
                                            # trailing 4th component: 2.93.0.0 -> opennest-2.93.0-…
    ├── manifest.yml          # at the ROOT, outside the framework folders
    ├── icon.png
    ├── net48/                # .NET Framework 4.8 payload  — .gha + managed deps + 3 engines + .rhp
    └── net7.0/               # .NET Core payload           — .gha + deps.json/runtimeconfig + 3 engines + .rhp
    ```

    Rhino picks the folder matching the running runtime. **The package root must contain no `.rhp`/`.gha`** — a single loadable file there switches Rhino back to root-only probing and the `net48/` build is ignored again. The workflow asserts this after staging. `net7.0` is the folder name from McNeel's own guide and rolls forward to newer .NET (the payload is the `net7.0-windows` build).
- **The other three stay flat, on purpose:** Rhino 9 on Windows and both Mac versions run on .NET Core only, so one payload is enough.
- **Only Grasshopper 2 is built for Rhino 9.** Grasshopper 1 and the Rhino command are the same Rhino 8 builds in all four packages.
- **Grasshopper 2 only in the Rhino 9 packages:** `rh9_0-win` has `opennest_gh2.rhp` in the root, `rh9_0-mac` in the subfolder `grasshopper2/`, where the user loads it by hand. There is no separate package for Grasshopper 2. Why the two differ: see [§5](#5-run-it-locally).
- **The guid keywords are hand-written:** `yak build` does not find the ids of `opennest_2.gha` in every layout. Grasshopper's [Package Restore](https://developer.rhino3d.com/guides/yak/package-restore-in-grasshopper/) matches a missing component by plug-in name and then plug-in ID, and our name (`opennest_2`) never matches the package name (`OpenNest`), so those ids are the only restore path. They are declared by hand in both `grasshopper_plugin/*/manifest.yml`, and the **Verify Yak package contents** step re-reads them out of each built `.yak` and fails the release if either is gone.
- **Every shipped package is re-opened and checked before it is pushed.** Releases up to and including 2.93.0.0 shipped an `rh8_0-win` package with a *single* .NET Core payload in a flat root — `opennest_2.gha` and `opennest_commands.rhp` both carrying `TargetFrameworkAttribute .NETCoreApp,Version=v7.0`, and no `net48/` anywhere — which is why Rhino 8 Windows users left on the .NET Framework runtime saw the package install but no components, and had to run `_SetDotNetRuntime`. Nothing in the release failed while producing it. So **Verify Yak package contents** now unzips each `.yak` and, for every framework payload the workflow staged, asserts: the `.gha`, the `.rhp` and all three native engines are present; the assembly's own `TargetFrameworkAttribute` matches the folder it sits in (a `net48/` folder holding a .NET Core build is rejected, as is a `net48/` folder containing a `runtimeconfig.json`); the `net48/` payload carries the six BCL assemblies .NET Framework 4.8 does not provide (`System.Buffers`, `System.Memory`, `System.Numerics.Vectors`, `System.Runtime.CompilerServices.Unsafe`, `System.Drawing.Common`, `System.Resources.Extensions`) — without them the `.gha` throws `FileNotFoundException` on load, which fails exactly as visibly as shipping no `net48/` at all; and that every file the build emitted for that TFM survived into the zip. A hard-coded policy list additionally requires `rh8_0-win` to be multi-targeted, so *deleting* the framework-folder arguments from its `Build-Pkg` call fails the release instead of quietly reintroducing the bug.
- **Release + tag:** the run prepends this version's entry to `CHANGELOG.md` (the commit subjects since the previous tag — so don't hand-maintain that file, just write clear commit subjects), commits the bumped manifests + the changelog, tags `v<version>`, and creates a GitHub Release with the `.yak` files attached. The Yak **push** is skipped when `YAK_TOKEN` is absent; everything else still runs.
- **`[skip ci]` guard:** the bot's release commit ends with `[skip ci]`, so its own commit to `main` doesn't re-trigger the run.

> **git pull after every push to main**
>
> CI pushes a release commit (version bump + changelog) back to `main`, so your local `main` falls behind after each push. Run `git pull --rebase` before your next push.

### MCP server

`mcp/` holds the Python package `opennest-mcp` ([AI (MCP)](docs/mcp.md)). It has its own workflow, `.github/workflows/mcp.yml`,
which runs only for tags `mcp-v<version>`: tests, PyPI, then the MCP registry. For a new version change the number in
`mcp/pyproject.toml`, `mcp/server.json` and `mcp/desktop/`. The solvers come from the
released `compas_nest`.

After a release with new engines, by hand:

1. compas_nest: move `external/nest` to the release, test, tag, push. PyPI follows.
2. Only when the first or second number of compas_nest rises: raise its range in `mcp/pyproject.toml` and release the server.
3. Only when `mcp/` has changed: new version, tag `mcp-v<version>`. PyPI and the registry follow.

The [store plugins](https://github.com/petrasvestartas/opennest-mcp-plugin) follow by themselves within a day. `chain.yml` looks every day and is
red when a step is more than two days behind: `python tools/check_chain.py`.

## 8. Maintainer setup

1. **Workflow permissions** — Settings → Actions → General → **Read and write permissions** (both workflows need `contents: write`).
2. **`YAK_TOKEN` secret** — Settings → Secrets and variables → Actions. Generate with `yak login --ci`. Without it the run still builds, bumps, tags, and releases — only the Yak push is skipped. Yak tokens expire; re-run `yak login --ci` if pushes start being skipped.
3. **Pages source** — Settings → Pages → Source = **Deploy from a branch**, branch = **`gh-pages`**.

## 9. How the docs deploy

The **Docs** workflow (`.github/workflows/docs.yml`) builds and deploys this site.

- **Trigger:** push to `main` touching `docs/**`, `mkdocs.yml`, or the workflow (also `workflow_dispatch`).
- **What it does:** on `ubuntu-latest`, installs `mkdocs-material` and runs `mkdocs gh-deploy --force --no-history`, force-pushing a single-commit `gh-pages` branch that GitHub Pages serves.
- **Example pages are generated:** the C++/C# example pages + the per-language download zips are produced by `tools/gen_example_docs.py` and `tools/pack_examples.py` — run them after changing an example under `examples/downloads/`.
- **Figures are generated:** `python tools/gen_figures.py --libs <folder with the engine libraries>` runs the solvers on made-up parts and draws the results. The output in `docs/_figures/` is committed. The script needs the Python package `shapely`.
- **Interactive examples are generated:** see [below](#interactive-examples).
- **Live solvers in the pages:** the engines are compiled to WebAssembly in `docs/javascripts/wasm/`, about 1 MB each, loaded only when a reader presses Run. After a change in an engine run `tools/web/wasm.sh` (needs Emscripten, see the first lines of the script), then `python tools/web/check.py`, which compares the layouts with the native engines. The hooks in the engines are compiled only with `OPENNEST_WEB`. Pages call `OpenNestLive.nest({...})`, described at the top of `docs/javascripts/opennest_live.js`.
- **One pattern for every page:** title, one sentence, one figure, then closed rows (`## Inputs { .fold }`) and the example files. `tools/docs_hooks.py`
  makes the rows and keeps the addresses of joined pages. `python tools/gen_home_pictures.py` draws the three pictures of the home page.
- **Figures of the solver pages:** `docs/javascripts/solver_figures*.js` draw them. `node tools/web/figures.mjs` and `python tools/web/compare.py` make the stored results, `node tools/web/stills.mjs` writes the snippets `docs/_figures/solver_*.html`. `python tools/web/test_figures.py --site site --live` uses every figure in headless Chrome.
- **Grasshopper 1 examples saved in Rhino 9:** run `python tools/ghx_version.py`. It writes the version 1.0.0008 into every `.ghx`; Rhino 8 asks a question
  about each file of a newer version. `pack_grasshopper_examples.py`, `align_grasshopper.py` and `derive_ghx.py` do the same.
- **Check before you push:** `python tools/check_docs.py`, then `mkdocs build --strict`. For a preview in the browser run `mkdocs serve` (`pip install mkdocs-material` first).

The published site is at <https://petrasvestartas.github.io/OpenNest/>.

### Interactive examples

`python tools/gen_players.py [name ...] --libs <engines> --rhino <results>` reads the graph from the `.ghx` of the example and the
layouts from results of Rhino, checks every layout for overlap, gap and edge distance, and writes
`docs/assets/players/<name>.json` and `docs/_figures/player_<name>.html`. Both are committed. A page includes one with
`--8<-- "player_<name>.html"`.

- **Behaviour:** the finished definition with its result comes first; Play builds it in about seven seconds with a still camera, or the reader
  connects the wires. `data.apart` splits a file with several nests; the reader switches between them.
- **Steps and texts** are in `tools/players/examples.py` and `examples_rhino.py`. The help on the inputs comes from the tables of the
  component pages, so run the generator again after changing a table.
- **Results from Rhino** (not committed): `rhino_jobs.py` lists the files and the values to try, `dump.cs` holds the C# functions that
  set a value in an open definition and write every parameter to JSON. Call them from any Rhino plug-in once the solver has finished.
- **Needs** `compas_nest`, `shapely`, `rhino3dm`; `--pictures` (the still picture without JavaScript) also `playwright` and Chrome.
- **Components** are photos from Grasshopper 1, one per state (value, toggle, message). `tools/players/photos.py` lists the photos a player
  needs and packs them into `docs/assets/players/<name>_gh1.webp`; positions and wires are the numbers of Grasshopper. Without photos a player draws simple boxes.
- **Grasshopper 2:** the `.ghz` has the same objects as the `.ghx`. `tools/players/gh2.py` writes `<name>_gh2.json` and `.webp` from the photos and results
  of Grasshopper 2; the player loads them when a reader chooses it. Layouts are stored twice only where the two versions give another one.
- **Not screenshots:** the page draws the wires, grips and marks. A picture called a screenshot is a capture of the running program, only cropped or
  scaled. Allowed: a white canvas set in the program and results baked as black hatches. One repair for Grasshopper 1 under Wine: the picture tool paints
  the S-shaped wires (Wine draws them straight) and the left edge of the components (Wine leaves it out). No other change, no texts of our own.
- **Places:** `tools/players/align.py` puts the components in columns: inputs, sheets and parts, options, solver, results. The places in the example file do not matter.
- **Pins:** `python tools/check_players.py` compares the inputs and outputs of every example with the C# source. After a new pin: new photos.
- **Test:** `mkdocs build --strict -d site`, then `python tools/test_players.py site`. It drags every wire, presses every Run and
  every value, with mouse and touch, light and dark.

## 10. Contributing

1. Work on a feature/fix **branch** (or a fork).
2. Open a **pull request** using `.github/PULL_REQUEST_TEMPLATE.md`: builds locally (native engines from source + the `.gha`), tested in Rhino with real geometry, docs updated if behavior/inputs/options changed, and no prebuilt binaries committed (CI builds from source).
3. File **issues** with the templates in `.github/ISSUE_TEMPLATE/` (attach a `.gh`/`.ghx` or `.3dm` for bugs).

> **Note**
>
> Don't commit built binaries — CI builds everything from source and publishes on merge to `main`.

### Style of the code

**Formatting.** `.clang-format` in the root folder decides for C++. Format the lines you change with `git clang-format`.
Older files do not follow it everywhere yet. C# has four spaces and braces on their own lines.

**Names.** In C++ types are `CamelCase`. Functions and variables are `snake_case`; in `src/opennest_cpp` they are `camelCase`.
Private members end with `_`. A name says what the thing is: `free_area`, not `fa`. One letter is fine for an index, a
coordinate, or a value that lives for a few lines. Names that others use stay as they are: exported functions, public C# members,
component names and GUIDs.

**Functions.** One function does one thing and fits on a screen or two, about 60 lines. When a block needs a heading, make it a
function with that name. Return or `continue` early instead of nesting deeper than three levels. One statement per line.

**Files.** Below about 600 lines. The first lines say what the file is for.

**Comments** say why, not what:

- Keep the reason, and the number that proves it: "without this the part is lost, because ...".
- Describe the code as it is now. How it was before belongs in the commit message.
- Long measurements belong in `research/`; the comment keeps the result and names the file.

**Layouts are results.** The same input, seed and amount of work give the same layout. A cleanup must not change one, not even in the
last digit: keep the order of floating-point operations, random numbers and containers. Say so in the commit message when
a change is meant to give other layouts.

**Commits.** One kind of change per commit: move, rename, format or change behaviour, never two of them together.

OpenNest is released under the **MIT License** (2019–2026 Petras Vestartas).
