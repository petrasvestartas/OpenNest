"""The same job with the same seed gives the same layout in every language.

    python tools/api_test/same_layout_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE [--compas PYTHON]

C++ (class nesting of opennest.hpp) and C# (class Nesting) have the same options and defaults, and load the three given
libraries. --compas also runs compas_nest and the worker of the MCP server with a Python that has them; its engines must be
built from the same sources. OpenNestConstructive runs without a time limit and with one thread, otherwise the clock decides.

What cannot be the same, and is not compared:
- compas_nest with a spacing. It moves the grown outlines to another origin than the C# side; the coordinates differ in the last
  digits, and a search takes another path. Both layouts are valid. Here only the number of placed parts must agree.
- compas_nest, Collision with sheets as needed. The copies lie far to the right, compas_nest counts from the corner of every sheet,
  and Collision has single precision. Again the number of placed parts must agree.
- compas_nest, Collision and Constructive with the tidy step: it works on the drawn outlines and the spacing, C# on the grown
  outlines, and compas_nest leaves it out when the parts have an order.
- The MCP server with Collision and Constructive: it gives them a time, not a number of rounds, so the clock decides.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys

from api_test import HERE
from api_test import ROOT
from api_test import build
from api_test import dotnet
from api_test import output

PLATE = [[(0, 0), (300, 0), (300, 200), (0, 200)], [(50, 40), (250, 40), (250, 160), (50, 160)]]
TRIANGLE, ELL = (
    [[(0, 0), (120, 0), (0, 90)]],
    [[(0, 0), (100, 0), (100, 30), (30, 30), (30, 120), (0, 120)]],
)
STRIP = [[(0, 0), (180, 0), (180, 25), (0, 25)]]
RECTANGLE = {"copies": 3, "rings": [[(0, 0), (600, 0), (600, 400), (0, 400)]]}
OFFCUT = {
    "copies": 1,
    "rings": [[(100, 50), (500, 50), (500, 250), (250, 250), (250, 450), (100, 450)]],
}
HOLED = {
    "copies": 4,
    "rings": [
        [(1000, 0), (1600, 0), (1600, 400), (1000, 400)],
        [(1500, 300), (1560, 300), (1560, 360), (1500, 360)],
    ],
}
SETTINGS = {
    "seed": 7,
    "spacing": 0,
    "margin": 0,
    "rotations": 4,
    "order": 0,
    "use_holes": 1,
    "mirror": 0,
    "rounds": 200,
    "generations": 2,
    "restarts": 3,
    "threads": 1,
    "layout_search": 0,
    "tidy": 1,
    "exact_fit": 1,
    "kerf": 0,
}
NAMES = ["NFP", "Collision", "Constructive"]
TOL = 1e-9
SMALL = {"copies": 1, "rings": [[(-200, 0), (-170, 0), (-170, 30), (-200, 30)]]}
BROKEN = {
    "copies": 1,
    "rings": [
        [(-900, 0), (-300, 0), (-300, 400), (-900, 400)],
        [(-800, 100), (-790, 100), (-780, 100)],
    ],
}


def jobs(compas):
    parts = [(PLATE, 3, 2), (TRIANGLE, 9, 0), (ELL, 6, 0), (STRIP, 4, 1)]
    parts = [{"rings": r, "copies": c, "rotations": t} for r, c, t in parts]
    kinds = [
        ("rectangles", [RECTANGLE], {"spacing": 4, "margin": 6}),
        ("offcut and sheet hole", [OFFCUT, HOLED], {"spacing": 2, "margin": -1}),
        ("any angle", [RECTANGLE], {"rotations": 0, "seed": 3}),
        ("default angles", [RECTANGLE], {"rotations": -1}),
        ("empty holes", [RECTANGLE], {"use_holes": 0}),
        ("loose", [RECTANGLE], {"order": 1}),
        ("strict", [RECTANGLE], {"order": 2}),
        ("mirror", [RECTANGLE], {"mirror": 1}),
        ("sheets as needed", [OFFCUT, RECTANGLE | {"copies": 0}, HOLED | {"copies": 0}], {}),
        ("kerf", [OFFCUT, HOLED], {"spacing": 4, "margin": 0, "kerf": 2}),
        ("grain", [RECTANGLE | {"copies": 1}, HOLED | {"grain": 90}], {}),
    ]
    grained = [
        parts[0] | {"rotations": 0, "grain": 90},
        parts[1] | {"grain": 30, "not_opposite": True},
        parts[2],
        parts[3] | {"rotations": 0, "grain": 0},
    ]

    for solver in range(3):
        for name, sheets, changed in kinds:
            if solver and "spacing" not in changed:
                changed = changed | {"tidy": 0}

            if solver == 1 and "order" in changed or solver != 2 and "mirror" in changed:
                continue

            yield {
                "name": name,
                "solver": solver,
                "set": SETTINGS | changed,
                "sheets": sheets,
                "parts": grained if name == "grain" else parts,
            }

    if not compas:  # compas_nest refuses the whole job
        for solver in range(3):
            yield {
                "name": "sheets too small",
                "solver": solver,
                "set": SETTINGS | {"spacing": 4, "margin": 20},
                "sheets": [SMALL, RECTANGLE, BROKEN, RECTANGLE],
                "parts": parts,
            }


def words(job):
    """The job as numbers, for the C++ and C# programs."""

    def rings(all):
        return [len(all)] + [v for r in all for v in [len(r), *(c for p in r for c in p)]]

    s = job["set"]
    out = [
        job["solver"],
        *(
            s[k]
            for k in (
                "seed",
                "spacing",
                "margin",
                "rotations",
                "order",
                "use_holes",
                "mirror",
                "rounds",
                "generations",
                "restarts",
                "threads",
                "layout_search",
                "tidy",
                "exact_fit",
                "kerf",
            )
        ),
        len(job["sheets"]),
    ]

    for sheet in job["sheets"]:
        out += [sheet["copies"], sheet.get("grain", 0), *rings(sheet["rings"])]

    out.append(len(job["parts"]))

    for part in job["parts"]:
        out += [
            part["copies"],
            part["rotations"],
            int("grain" in part),
            part.get("grain", 0),
            int(part.get("not_opposite", False)),
            *rings(part["rings"]),
        ]

    return " ".join(map(str, out))


def rows(text):
    return [[float(v) for v in line.split()] for line in text.splitlines()]


def difference(a, b):
    """The first difference of two layouts, or "". Parts that are left out have no place."""

    if len(a) != len(b):
        return f"{len(a)} and {len(b)} placements"

    for p, q in zip(a, b):
        if (
            p[:3] != q[:3]
            or p[2] >= 0
            and any(abs(x - y) > TOL * max(1, abs(x)) for x, y in zip(p, q))
        ):
            return f"{p}\n            {q}"

    return ""


def build_cpp():
    folder = ROOT / "build" / "tests" / "same_layout"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.16)\nproject(same_layout CXX)\nset(CMAKE_CXX_STANDARD 17)\nfind_package(Threads REQUIRED)\n"
        f'add_executable(same_layout "{(HERE / "same_layout.cpp").as_posix()}")\n'
        "target_link_libraries(same_layout Threads::Threads ${CMAKE_DL_LIBS})\n",
        encoding="utf-8",
    )
    output(
        [
            "cmake",
            "-S",
            folder,
            "-B",
            folder / "build",
            *(["-A", "x64"] if os.name == "nt" else ["-DCMAKE_BUILD_TYPE=Release"]),
        ]
    )
    output(["cmake", "--build", folder / "build", "--config", "Release"])
    file = "same_layout" + (".exe" if os.name == "nt" else "")

    return next(
        p for p in (folder / "build" / "Release" / file, folder / "build" / file) if p.exists()
    )


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("libraries", nargs=3)
    ap.add_argument("--compas", metavar="PYTHON")
    a = ap.parse_args()
    cpp, net = build_cpp(), dotnet()
    folder = build(net)

    for library in a.libraries:
        shutil.copy(library, folder)
        shutil.copy(library, cpp.parent)

    all_jobs = list(jobs(a.compas))
    env = dict(os.environ, NFP_THREADS="2", PYTHONPATH=str(ROOT / "src" / "api" / "mcp" / "src"))
    layouts = {
        "C++": [rows(output([cpp], input=words(j), cwd=cpp.parent)) for j in all_jobs],
        "C#": [
            rows(t)
            for t in output(
                [net, folder / "api_test.dll", "same"], input="\n".join(map(words, all_jobs)) + "\n"
            ).split("\n\n")[: len(all_jobs)]
        ],
    }
    failed = 0

    if a.compas:
        p = subprocess.run(
            [a.compas, "-B", str(HERE / "same_layout_python.py")],
            input=json.dumps(all_jobs),
            env=env,
            capture_output=True,
            text=True,
        )

        if p.returncode:
            raise SystemExit(p.stderr[-3000:])

        answer = json.loads(p.stdout)
        layouts["compas_nest"] = answer["python"]

        if "mcp" in answer:
            same = not (text := difference(*answer["mcp"]))
            print(
                "ok    MCP server, NFP: as compas_nest with its own defaults"
                if same
                else f"FAIL  MCP server, NFP\n      {text}"
            )
            failed += not same
        else:
            print(f"NOT RUN  MCP server: {answer['mcp_missing']}")

    for i, job in enumerate(all_jobs):
        first = layouts["C++"][i]
        placed = sum(r[0] >= 0 and r[2] >= 0 for r in first)
        faults, note = [], ""

        for name, all_ in layouts.items():
            if name == "compas_nest" and (
                job["set"]["spacing"]
                or job["solver"] == 1
                and any(s["copies"] == 0 for s in job["sheets"])
            ):
                note += ", compas_nest places as many"

                if (n := sum(r[0] >= 0 and r[2] >= 0 for r in all_[i])) != placed:
                    faults.append(f"compas_nest places {n}")
            elif text := difference(first, all_[i]):
                faults.append(f"C++ and {name}: {text}")
            else:
                note += (" = " if note else "") + name

        faults += [] if placed else ["nothing is placed"]

        if job["name"] == "sheets too small" and any(r[0] >= 0 and r[2] in (0, 4) for r in first):
            faults.append("a part lies on a sheet that is too small")

        failed += bool(faults)
        print(
            f"{'FAIL' if faults else 'ok  '}  {NAMES[job['solver']]:<13}{job['name']:<23}{note}: {placed} of {sum(r[0] >= 0 for r in first)} placed",
            *faults,
            sep="\n      " if faults else "",
        )

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
