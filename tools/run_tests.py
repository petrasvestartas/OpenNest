"""Builds the engines and runs the tests: a quick set for every change, everything before a release.

    python tools/run_tests.py                 quick: about ten minutes after the build
    python tools/run_tests.py --full          every test with all its seeds
    python tools/run_tests.py --base REF      also: the NFP and 3D engines give the layouts of git version REF
    python tools/run_tests.py --only NAME     only the tests whose name contains NAME; --list shows the names

The quick set runs the same tests with fewer seeds and instances. Builds go to build/tests and are reused. A test
that needs something missing (shapely, numpy, the .NET SDK) is listed as NOT RUN, and --full then fails: a release
must not pass because tests were left out. Exit code 0 = passed.
"""

import argparse
import importlib.util
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build" / "tests"
PY = [sys.executable, "-B"]
EXE = ".exe" if os.name == "nt" else ""
LIB = {"nt": ".dll"}.get(os.name, ".dylib" if sys.platform == "darwin" else ".so")

# name: source folder, CMake options
ENGINES = {
    "nfp": ("src/cpp/nfp", ["-DNFP_BUILD_TESTS=ON"]),
    "physics": ("src/cpp/collision", ["-DNEST_PHYSICS_BUILD_TESTS=ON"]),
    "job": ("src/cpp/command_line", []),
    "spectral": ("src/cpp/packing_3d", ["-DNEST_SPECTRAL_BUILD_CLI=ON"]),
    "constructive": ("src/cpp/constructive", ["-DBUILD_TESTING=ON"]),
    "files": (
        "examples/cpp_files",
        ["-DOPENNEST_FILES_TESTS=ON"],
    ),  # downloads one header the first time
}
OLD_FOLDERS = {
    "nfp": "opennest_cpp",
    "spectral": "nest_spectral_cpp",
}  # in src, of a base version before the sources moved


def built(engine, file, base=False):
    """Path of a built file; Visual Studio puts it into a Release folder."""
    folder = BUILD / (engine + "_base" if base else engine)

    return next(
        (p for p in (folder / "Release" / file, folder / file) if p.exists()), folder / file
    )


def shared(parts, name, command, *needs):
    """A long test as several, so that --jobs runs them side by side: each does its part of the pieces, see shares.py."""

    for part in range(1, parts + 1):
        yield f"{name}, {part} of {parts}", [[*command, "--part", f"{part}/{parts}"]], *needs


def tests(full, base):
    """(name, commands, engines, Python packages or programs it needs)"""
    nfp, job = str(built("nfp", "nfp_nest" + LIB)), str(built("job", "opennest_job" + EXE))
    spectral = str(built("spectral", "nest_spectral" + LIB))
    quick = [] if full else ["--quick"]
    order = [*PY, "src/cpp/nfp/tools/input_order_test.py", nfp, *quick]
    sweep = [*PY, "src/cpp/nfp/tools/exact_mode_sweep.py", nfp]
    yield "files and texts", [[*PY, "tools/check_files.py"]], [], []
    yield "core", [[*PY, "src/cpp/core/tests/core_test.py", nfp]], ["nfp"], []
    yield (
        "cut lines",
        [
            [
                *PY,
                "src/cpp/core/tests/cut_lines_test.py",
                nfp,
                str(built("physics", "nest_physics" + LIB)),
                *quick,
            ]
        ],
        ["nfp", "physics"],
        ["numpy", "shapely"],
    )
    yield "attempts", [[*PY, "src/cpp/core/tests/attempts_test.py", nfp]], ["nfp"], []
    yield "labels", [[*PY, "src/cpp/core/tests/labels_test.py", nfp, *quick]], ["nfp"], ["shapely"]
    yield (
        "check before cutting",
        [
            [
                *PY,
                "src/cpp/core/tests/check_test.py",
                nfp,
                str(built("nfp", "tool_path_run" + EXE)),
                *quick,
            ]
        ],
        ["nfp"],
        ["numpy", "shapely"],
    )
    yield (
        "plates",
        [[*PY, "src/cpp/core/tests/plates_test.py", nfp, *quick]],
        ["nfp"],
        ["numpy", "shapely"],
    )
    yield (
        "tool path",
        [
            [
                *PY,
                "src/cpp/core/tests/tool_path_test.py",
                str(built("nfp", "tool_path_run" + EXE)),
                nfp,
                *quick,
            ]
        ],
        ["nfp"],
        ["numpy", "shapely"],
    )
    yield (
        "bodies",
        [[*PY, "src/cpp/core/tests/bodies_test.py", nfp, *quick]],
        ["nfp"],
        ["numpy", "shapely"],
    )
    yield "polygon files", [[*PY, "src/cpp/core/tests/polygon_file_test.py", nfp]], ["nfp"], []
    yield (
        "drawings",
        [[*PY, "src/cpp/core/tests/drawing_test.py", nfp]],
        ["nfp"],
        ["numpy", "shapely"],
    )
    yield "unroll", [[*PY, "src/cpp/core/tests/unroll_test.py", nfp, *quick]], ["nfp"], ["numpy"]
    yield (
        "mesh unroll",
        [[*PY, "src/cpp/core/tests/mesh_unroll_test.py", nfp, *quick]],
        ["nfp"],
        ["numpy", "shapely"],
    )
    yield (
        "offcuts",
        [
            [
                *PY,
                "src/cpp/core/tests/offcuts_test.py",
                nfp,
                str(built("constructive", "nest_constructive" + LIB)),
                str(built("physics", "nest_physics" + LIB)),
                *quick,
            ]
        ],
        ["nfp", "constructive", "physics"],
        ["shapely"],
    )
    yield "report", [[*PY, "src/cpp/core/tests/report_test.py", nfp, *quick]], ["nfp"], ["shapely"]
    yield from shared(
        4,
        "tidy layouts",
        [
            *PY,
            "src/cpp/core/tests/tidy_test.py",
            nfp,
            str(built("physics", "nest_physics" + LIB)),
            str(built("constructive", "nest_constructive" + LIB)),
        ],
        ["nfp", "physics", "constructive"],
        ["shapely"],
    )
    yield (
        "fewer sheets",
        [
            [
                *PY,
                "src/cpp/core/tests/sheet_groups_test.py",
                nfp,
                str(built("constructive", "nest_constructive" + LIB)),
                *quick,
            ]
        ],
        ["nfp", "constructive"],
        ["shapely"],
    )
    yield (
        "all parts at once onto fewer sheets",
        [
            [
                *PY,
                "src/cpp/core/tests/pack_together_test.py",
                nfp,
                str(built("constructive", "nest_constructive" + LIB)),
                str(built("physics", "nest_physics" + LIB)),
            ]
        ],
        ["nfp", "constructive", "physics"],
        ["shapely"],
    )
    yield (
        "timber plates onto fewer sheets",
        [
            [
                *PY,
                "src/cpp/core/tests/timber_plates_test.py",
                nfp,
                str(built("constructive", "nest_constructive" + LIB)),
                str(built("physics", "nest_physics" + LIB)),
            ]
        ],
        ["nfp", "constructive", "physics"],
        ["shapely"],
    )
    yield (
        "sheets that are not rectangles",
        [
            [
                *PY,
                "src/cpp/core/tests/cut_sheets_test.py",
                nfp,
                str(built("physics", "nest_physics" + LIB)),
                str(built("constructive", "nest_constructive" + LIB)),
                *quick,
            ]
        ],
        ["nfp", "physics", "constructive"],
        ["numpy", "shapely"],
    )
    yield from shared(
        4,
        "two solves at once",
        [
            *PY,
            "src/cpp/core/tests/two_solves_test.py",
            nfp,
            str(built("constructive", "nest_constructive" + LIB)),
            str(built("physics", "nest_physics" + LIB)),
            *quick,
        ],
        ["nfp", "constructive", "physics"],
        ["shapely"],
    )
    yield "part rotations", [[*PY, "src/cpp/nfp/tests/part_rotations_test.py", nfp]], ["nfp"], []
    yield from shared(
        5, "same seed, same layout", [*PY, "src/cpp/nfp/tests/same_seed_test.py", nfp], ["nfp"], []
    )
    yield "mixed sheets", [[*PY, "src/cpp/nfp/tests/mixed_sheets_test.py", nfp]], ["nfp"], []
    yield "round parts", [[*PY, "src/cpp/nfp/tests/round_parts_test.py", nfp]], ["nfp"], []
    yield "nfp regressions", [[str(built("nfp", "nfp_tests" + EXE))]], ["nfp"], []

    for part in ("sequence", "trace", "repeat"):
        yield "input order, " + part, [[*order, "--only", part]], ["nfp"], []

    yield (
        "extended search",
        [[*PY, "src/cpp/nfp/tests/extended_search_test.py", nfp, *quick]],
        ["nfp"],
        ["shapely"],
    )
    yield "regular rows", [[*PY, "src/cpp/nfp/tests/rows_test.py", nfp]], ["nfp"], ["shapely"]
    yield from shared(
        4,
        "input order, strict",
        [*PY, "src/cpp/nfp/tests/strict_order_test.py", nfp, *quick],
        ["nfp"],
        ["shapely"],
    )
    yield (
        "nfp layouts are valid",
        [
            [*sweep, *(("60", "3") if full else ("20", "2"))],
            [*sweep, *(("30", "2") if full else ("6", "1")), "curved"],
        ],
        ["nfp"],
        ["shapely"],
    )
    yield (
        "collision geometry and threads",
        [[str(built("physics", "np_geom_test" + EXE))]],
        ["physics"],
        [],
    )
    yield (
        "collision short cuts",
        [[str(built("physics", "np_speed_equiv_test" + EXE))]],
        ["physics"],
        [],
    )
    yield (
        "collision defects",
        [[*PY, "src/cpp/command_line/tests/opennest_job_defects.py", "--binary", job]],
        ["job"],
        ["shapely"],
    )
    yield (
        "collision, jobs that nearly fit",
        [
            [
                *PY,
                "src/cpp/collision/bench/near_fit_test.py",
                str(built("physics", "nest_physics" + LIB)),
                *quick,
            ]
        ],
        ["physics"],
        ["shapely"],
    )
    yield (
        "collision, group and fill",
        [
            [
                *PY,
                "src/cpp/collision/bench/groups_test.py",
                str(built("physics", "nest_physics" + LIB)),
            ]
        ],
        ["physics"],
        ["shapely"],
    )
    yield (
        "3D against plain loops",
        [[str(built("spectral", "correlator_test" + EXE))]],
        ["spectral"],
        [],
    )
    yield "3D clearance", [[str(built("spectral", "gap_test" + EXE)), *quick]], ["spectral"], []
    yield (
        "3D jobs",
        [[*PY, "src/cpp/packing_3d/tools/pack_bench.py", spectral, *quick]],
        ["spectral"],
        [],
    )
    yield (
        "constructive",
        [
            [
                "ctest",
                "--test-dir",
                str(BUILD / "constructive"),
                "-C",
                "Release",
                "--output-on-failure",
            ]
        ],
        ["constructive"],
        [],
    )
    yield (
        "examples with files",
        [["ctest", "--test-dir", str(BUILD / "files"), "-C", "Release", "--output-on-failure"]],
        ["files"],
        [],
    )
    yield (
        "constructive jobs",
        [
            [
                *PY,
                "src/cpp/core/tests/constructive_job_test.py",
                nfp,
                str(built("constructive", "nest_constructive" + LIB)),
            ]
        ],
        ["nfp", "constructive"],
        ["shapely"],
    )
    constructive, physics = (
        str(built("constructive", "nest_constructive" + LIB)),
        str(built("physics", "nest_physics" + LIB)),
    )
    api = ["nfp", "physics", "constructive"]
    yield from shared(
        4,
        "whole solve",
        [*PY, "src/cpp/core/tests/solve_test.py", nfp, physics, constructive],
        api,
        [],
    )
    yield (
        "kerf",
        [[*PY, "src/cpp/core/tests/kerf_test.py", nfp, physics, constructive, *quick]],
        api,
        ["shapely"],
    )
    yield (
        "grain",
        [[*PY, "src/cpp/core/tests/grain_test.py", nfp, physics, constructive, *quick]],
        api,
        ["shapely"],
    )
    yield (
        "random jobs",
        [[*PY, "src/cpp/core/tests/random_jobs_test.py", nfp, physics, constructive, *quick]],
        api,
        ["numpy", "shapely"],
    )
    yield from shared(
        4,
        "batches on their sheets",
        [*PY, "src/cpp/core/tests/batch_sheets_test.py", nfp, physics, constructive, *quick],
        api,
        [],
    )
    yield from shared(
        4,
        "round sheets",
        [*PY, "src/cpp/core/tests/round_sheet_test.py", nfp, constructive, physics, *quick],
        api,
        ["shapely"],
    )
    yield "API in step", [[*PY, "tools/api_test/consistency_test.py"]], [], []
    # one command after the other: they share build folders
    yield (
        "C# API",
        [
            [*PY, "tools/api_test/api_test.py"],
            [*PY, "tools/api_test/nesting_test.py", nfp, physics, constructive],
            [*PY, "tools/api_test/same_layout_test.py", nfp, physics, constructive],
            *(
                [[*PY, "tools/api_test/examples_test.py", nfp, physics, constructive, spectral]]
                if full
                else []
            ),
        ],
        api + (["spectral"] if full else []),
        [".NET SDK", "shapely"],
    )
    dotnet = (
        os.environ.get("DOTNET_ROOT")
        and str(Path(os.environ["DOTNET_ROOT"], "dotnet" + EXE))
        or "dotnet"
    )
    yield (
        "plug-in, older callers and files",
        [
            [*PY, "tools/plugin_test/plugin_test.py", nfp, physics, constructive, *quick],
            [dotnet, "run", "-c", "Release", "--project", "tools/gh2_test/gh2_test.csproj"],
        ],
        api,
        [".NET SDK", "cc"],
    )

    if full:
        yield (
            "geometry of the plug-in",
            [
                [
                    dotnet,
                    "run",
                    "-c",
                    "Release",
                    "--project",
                    "tools/nest_geo_harness",
                    "-p:NfpNest=" + nfp,
                ]
            ],
            ["nfp"],
            [".NET SDK"],
        )

    validation = ROOT / "tools" / "validation"

    if validation.exists():
        yield (
            "layout validator",
            [[*PY, str(validation / "test_layout_validator.py")]],
            [],
            ["numpy"],
        )
        yield (
            "cutting simulation",
            [[*PY, str(validation / "test_cut_sim.py"), *quick]],
            [],
            ["numpy", "shapely"],
        )
        yield (
            "input order, validator",
            [
                [
                    *order,
                    "--only",
                    "validator",
                    "--validator",
                    str(validation / "layout_validator.py"),
                ]
            ],
            ["nfp"],
            ["numpy"],
        )

    for file in sorted((ROOT / "tools" / "bench3dm").glob("test_*.py")):
        source = file.read_text(encoding="utf-8")
        needs = [m for m in ("numpy", "shapely") if m in source]
        needs += ["rhino3dm"] if file.stem == "test_bench_geom" else []
        yield (
            "bench3dm, " + file.stem[5:],
            [[*PY, str(file)]],
            {
                "test_engines": ["nfp", "physics"],
                "test_bench": ["nfp", "physics", "constructive"],
                "test_multisheet": ["physics"],
                "test_np_failures": ["physics"],
            }.get(file.stem, []),
            needs,
        )

    if base:
        yield (
            "nfp layouts as in the base",
            [[*order, "--only", "off", "--base", str(built("nfp", "nfp_nest" + LIB, True))]],
            ["nfp"],
            [],
        )
        yield (
            "input order as in the base",
            [
                [
                    *PY,
                    "src/cpp/nfp/tests/strict_order_test.py",
                    nfp,
                    *quick,
                    "--only-base",
                    "--base",
                    str(built("nfp", "nfp_nest" + LIB, True)),
                ]
            ],
            ["nfp"],
            ["shapely"],
        )
        yield (
            "without kerf and grain as in the base",
            [
                [
                    *PY,
                    "src/cpp/core/tests/kerf_test.py",
                    nfp,
                    physics,
                    constructive,
                    "--only-before",
                    str(built("nfp", "nfp_nest" + LIB, True)),
                    *quick,
                ]
            ],
            api,
            ["shapely"],
        )
        yield (
            "plain random jobs as in the base",
            [
                [
                    *PY,
                    "src/cpp/core/tests/random_jobs_test.py",
                    nfp,
                    physics,
                    constructive,
                    "--only-before",
                    str(built("nfp", "nfp_nest" + LIB, True)),
                    *quick,
                ]
            ],
            api,
            ["numpy", "shapely"],
        )
        yield (
            "3D layouts as in the base",
            [
                [
                    *PY,
                    "src/cpp/packing_3d/tools/pack_bench.py",
                    spectral,
                    *quick,
                    "--base",
                    str(built("spectral", "nest_spectral" + LIB, True)),
                ]
            ],
            ["spectral"],
            [],
        )


def missing(need):
    if need == ".NET SDK":  # also found by its folder alone
        return (
            not shutil.which("dotnet")
            and not Path(os.environ.get("DOTNET_ROOT") or "-", "dotnet" + EXE).exists()
        )

    if need == "cc":  # not on Windows: the test puts a small library in the place of Rhino's
        return os.name == "nt" or not shutil.which(os.environ.get("CC") or "cc")

    return importlib.util.find_spec(need) is None


def build(engine, jobs, base_source=None):
    """Returns the build log when the build fails."""
    source, options = ENGINES[engine]

    if base_source and not (base_source / source).exists():
        source = Path("src", OLD_FOLDERS[engine])

    folder = BUILD / (engine + "_base" if base_source else engine)
    platform = ["-A", "x64"] if os.name == "nt" else ["-DCMAKE_BUILD_TYPE=Release"]

    for command in (
        [
            "cmake",
            "-S",
            str((base_source or ROOT) / source),
            "-B",
            str(folder),
            *platform,
            *options,
        ],
        ["cmake", "--build", str(folder), "--config", "Release", "--parallel", str(jobs)],
    ):
        p = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)

        if p.returncode:
            log = (p.stdout + p.stderr).splitlines()
            return "\n".join([line for line in log if "error" in line.lower()][:10] or log[-10:])

        warnings = [line for line in (p.stdout + p.stderr).splitlines() if " warning: " in line]

        if warnings and base_source is None and os.name != "nt":
            return "\n".join(["compiler warnings:", *warnings[:10]])

    return None


def checkout(ref):
    """The sources of git version `ref`, unpacked under build/tests."""
    commit = subprocess.run(
        ["git", "rev-parse", "--verify", ref + "^{commit}"],
        cwd=ROOT,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    folder = BUILD / "base_source"

    if not (folder / commit).exists():
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        archive = folder / "src.tar"
        subprocess.run(["git", "archive", "-o", str(archive), commit, "src"], cwd=ROOT, check=True)
        shutil.unpack_archive(archive, folder)
        archive.unlink()

        for file in folder.rglob(
            "*"
        ):  # they have the time of the commit: older than the last build, make would keep that one
            os.utime(file)

        (folder / commit).touch()

    return folder


def run(test, broken):
    name, commands, engines, needs = test
    lacks = [n for n in needs if missing(n)]

    if lacks:
        return name, "NOT RUN", 0, "needs " + ", ".join(lacks)

    for engine in engines:
        if engine in broken:
            return name, "FAIL", 0, f"{engine} does not build"

    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
    env.setdefault("NFP_THREADS", "2")
    env.setdefault("NP_WORKERS", "1")
    env.setdefault("BENCH3DM_NFP_DLL", str(built("nfp", "nfp_nest" + LIB)))
    env.setdefault("BENCH3DM_NP_DLL", str(built("physics", "nest_physics" + LIB)))
    start = time.monotonic()

    for command in commands:
        p = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True)

        if p.returncode:
            return (
                name,
                "FAIL",
                time.monotonic() - start,
                " ".join(command) + "\n" + p.stdout[-3000:] + p.stderr[-3000:],
            )

    return name, "ok", time.monotonic() - start, ""


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--full", action="store_true")
    ap.add_argument("--base", metavar="REF")
    ap.add_argument("--only", metavar="NAME", default="")
    ap.add_argument("--list", action="store_true")
    ap.add_argument(
        "--jobs", type=int, default=2, help="tests at a time, and compiler processes (default 2)"
    )
    a = ap.parse_args()

    def pick():
        return [t for t in tests(a.full, a.base) if a.only in t[0]]

    if a.list:
        print("\n".join(t[0] for t in pick()))
        return 0

    start = time.monotonic()
    engines = {e for t in pick() for e in t[2]}
    broken = {e: log for e in sorted(engines) if (log := build(e, a.jobs))}

    if a.base:
        source = checkout(a.base)

        for engine in sorted(engines & {"nfp", "spectral"}):
            log = build(engine, a.jobs, source)

            if log:
                raise SystemExit(f"{engine} of {a.base} does not build\n{log}")

    for engine, log in broken.items():
        print(f"{engine} does not build\n{log}")

    print(f"build {time.monotonic() - start:.0f} s", flush=True)

    start = time.monotonic()
    count = {"ok": 0, "FAIL": 0, "NOT RUN": 0}

    with ThreadPoolExecutor(a.jobs) as pool:
        for name, verdict, seconds, text in pool.map(lambda t: run(t, broken), pick()):
            count[verdict] += 1
            print(
                f"{verdict:<8}{name:<34}{seconds:6.1f} s" + (f"  {text}" if text else ""),
                flush=True,
            )

    print(
        f"{count['ok']} passed, {count['FAIL']} failed, {count['NOT RUN']} not run, {time.monotonic() - start:.0f} s"
    )

    return 1 if count["FAIL"] or not count["ok"] or (a.full and count["NOT RUN"]) else 0


if __name__ == "__main__":
    sys.exit(main())
