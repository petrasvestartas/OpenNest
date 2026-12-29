"""Checks that the texts for developers name files that exist, and that no source file gets too long.

    python tools/check_files.py

No packages needed. A file over LONGEST lines is split by subject. Those in TOO_LONG are older than this rule:
they may get shorter, not longer.
"""

import re
import subprocess
import sys
from fnmatch import fnmatch
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TEXTS = ["DEVELOPING.md", "AGENTS.md", "src/README.md", "src/cpp/*/HOW_IT_WORKS.md", ".agents/*.md"]
LONGEST = 1500
TOO_LONG = {
    "src/api/cpp/opennest.hpp": 2500,
    "src/api/dotnet/nest_lib/OpenNestCore/CoreNative.cs": 1800,
    "src/api/dotnet/nest_rhino_lib/nest_geo.cs": 2500,
    "src/api/grasshopper1/components/SheetSolverComponent.cs": 1700,
    "src/api/grasshopper1/components/component_nest1.cs": 1700,
    "src/api/grasshopper1/components/component_nest2.cs": 1900,
    "src/api/rhino_command/OpenNestCommand.cs": 2400,
    "src/cpp/collision/bench/np_bench.cpp": 1900,
    "src/cpp/command_line/opennest_job.cpp": 2800,
    "src/cpp/constructive/tests/search_tests.cpp": 1600,
    "src/cpp/core/improve/regular_rows.h": 1700,
    "src/cpp/core/on_core_capi.h": 2100,
    "src/cpp/core/prepare/drawing.cpp": 1800,
    "src/cpp/core/prepare/unroll.cpp": 2000,
    "src/cpp/core/tests/core_test.py": 1700,
    "src/cpp/core/tests/tidy_test.py": 3400,
    "src/cpp/nfp/tests/nfp_tests.cpp": 1800,
    "tools/nest_geo_harness/Program.cs": 2400,
}
SOURCE = (".cpp", ".hpp", ".h", ".inc", ".cs", ".py")
NOT_OURS = ("src/cpp/third_party/",)
FILE_NAME = re.compile(r"`([\w.*/-]+\.(?:cpp|hpp|h|inc|cmake|cs|csproj|py|yml))`")


def tracked():
    listed = subprocess.run(
        ["git", "ls-files"], cwd=ROOT, capture_output=True, text=True, check=True
    )
    return [f for f in listed.stdout.splitlines() if (ROOT / f).is_file()]


def missing_files(files):
    """The texts may leave out the first folders of a path."""
    for text in files:
        if not any(fnmatch(text, pattern) for pattern in TEXTS):
            continue

        for name in sorted(set(FILE_NAME.findall((ROOT / text).read_text(encoding="utf-8")))):
            if not any(fnmatch("/" + f, "*/" + name) for f in files):
                yield f"{text}: there is no file {name}"


def long_files(files):
    for f in files:
        if not f.endswith(SOURCE) or f.startswith(NOT_OURS):
            continue

        with open(ROOT / f, encoding="utf-8", errors="replace") as source:
            lines = sum(1 for _ in source)

        if lines > TOO_LONG.get(f, LONGEST):
            yield f"{f}: {lines} lines, allowed are {TOO_LONG.get(f, LONGEST)}: split it by subject"
        elif f in TOO_LONG and lines <= LONGEST:
            yield f"{f}: short enough now, take it out of TOO_LONG"


def main():
    files = tracked()
    faults = [*missing_files(files), *long_files(files)]
    faults += [f"{f}: in TOO_LONG, but there is no such file" for f in TOO_LONG if f not in files]

    for fault in faults:
        print(fault)

    print(f"{len(faults)} faults" if faults else "all named files exist, none is too long")

    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
