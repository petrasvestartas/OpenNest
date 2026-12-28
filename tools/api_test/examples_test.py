"""Builds and runs every C# example of the documentation and compares its declarations with the C headers.

python tools/api_test/examples_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE NEST_SPECTRAL     the four built libraries
"""

import json
import os
import shutil
import subprocess
import sys

from api_test import ROOT
from api_test import Comparison
from api_test import Header
from api_test import build
from api_test import dotnet
from api_test import measure
from api_test import output

# what the output has to say, besides ending without an error
SAYS = {
    "01_collision": "rc=0",
    "02_nfp": "placed 12/12",
    "04_offset": "placed 8/8",
    "08_text": "stroke(s)",
    "09_multi_sheet": "fit 3 group & fill  rc=0",
    "10_constructive": "placed 28/28",
    "11_nest_3d": "placed 20/20",
    "12_rotation_and_order": "strict",
    "13_cut_lines": "placed 14/14",
    "14_all_solvers": "Constructive: placed 29/29",
    "15_exact_fit": "exactFit 1: placed 4/4",
    "16_offcuts": "lines to cut on the rest",
    "18_fabrication": "16 plates on 2 sheets",
}


def main():
    net = dotnet()
    # as a user runs them: run_tests.py lets Collision make fewer attempts
    env = {k: v for k, v in os.environ.items() if k != "NP_WORKERS"}
    source, shared = (
        ROOT / "examples/downloads/csharp",
        ROOT / "examples/downloads/csharp/_shared/example.csproj",
    )
    folder = ROOT / "build/tests/examples"
    header = Header()
    sizes = measure(header, ROOT / "build/tests/api")
    dump, failed = build(net) / "api_test.dll", 0

    for example in sorted(p for p in source.iterdir() if p.name != "_shared"):
        work = folder / example.name
        work.mkdir(parents=True, exist_ok=True)
        shutil.copy(example / "Program.cs", work)
        shutil.copy(shared, work)

        for data in (ROOT / "examples/downloads/_data").iterdir():
            if data.name in (example / "Program.cs").read_text(encoding="utf-8"):
                shutil.copy(data, work)

        out = work / "bin/Release/net8.0"
        p = subprocess.run(
            [
                net,
                "build",
                str(work / "example.csproj"),
                "-c",
                "Release",
                "-m:1",
                "-nodeReuse:false",
                "-p:UseSharedCompilation=false",
                f"-p:OpenNest={ROOT}",
            ],
            capture_output=True,
            text=True,
        )
        faults = (
            []
            if p.returncode == 0 and " 0 Warning(s)" in p.stdout
            else ["does not build without warnings\n" + p.stdout[-1500:]]
        )

        if not faults:
            for library in [a for a in sys.argv[1:] if a != "--show"]:
                shutil.copy(library, out)

            managed = json.loads(output([net, dump, out / "example.dll"]))[str(out / "example.dll")]
            comparison = Comparison(header, sizes, managed, False)
            comparison.run()
            faults += comparison.faults
            p = subprocess.run(
                [net, str(out / "example.dll")],
                capture_output=True,
                text=True,
                encoding="utf-8",
                timeout=300,
                cwd=work,
                env=env,
            )

            if p.returncode or SAYS.get(example.name, "") not in p.stdout or not p.stdout:
                faults.append(f"ends with {p.returncode}\n{p.stdout[-1500:]}{p.stderr[-1500:]}")

        failed += bool(faults)
        print(
            ("FAIL  " if faults else "ok    ") + example.name,
            *faults,
            sep="\n      " if faults else "",
        )

        if "--show" in sys.argv:
            print(p.stdout)

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
