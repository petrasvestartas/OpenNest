#!/usr/bin/env python3
"""Pack the Grasshopper examples for the website and Food4Rhino:  python tools/docs/pack_grasshopper_examples.py

Writes docs/components/files/opennestexamplesgh1.zip (Grasshopper 1) and opennestexamplesgh2.zip (Grasshopper 2)
from the single files beside them, after giving all .ghx the same Grasshopper version (ghx_version.py). The same files always give the same zips. No packages needed.
"""

import os
import zipfile

import ghx_version

FILES = os.path.join(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
    "docs",
    "components",
    "files",
)
VERSION = "2.112"
DATE = (2026, 12, 26, 0, 0, 0)

# name in the zip, Grasshopper 1 file (.ghx), Grasshopper 2 file (.ghz in examples_gh2), Rhino
# model, one line for the README. None = there is no such file, "=" = same name as in Grasshopper 1.
# Only the key examples: at most 20 files in a zip.
EXAMPLES = [
    (
        "01_first_nest",
        "opennest2/small_opennest2",
        "=",
        None,
        "Start here: sheet, parts, OpenNest2.",
    ),
    (
        "02_opennest_collision",
        "opennest_collision/opennestcollision",
        "opennest_collision/opennest_collision",
        None,
        "48 curved strips on one sheet. Takes a few minutes, ESC stops.",
    ),
    (
        "03_opennest_constructive",
        "opennest_constructive/small_opennestconstructive",
        "=",
        None,
        "Part by part, within a time limit.",
    ),
    (
        "04_nest_options",
        "nest_options/small_nest_options",
        "=",
        None,
        "Solver settings from the canvas.",
    ),
    (
        "05_sheets_from_surfaces",
        "sheets_surfaces/small_sheet_surface",
        "=",
        None,
        "Surfaces as sheets, holes stay free.",
    ),
    (
        "06_parts_from_surfaces",
        "geometry_srf/small_geometry_surface",
        "=",
        None,
        "Flat surfaces as parts.",
    ),
    (
        "07_prepare",
        "prepare/prepare",
        "=",
        None,
        "Solids and a drawing with small faults become parts.",
    ),
    (
        "08_parts_from_rhino_objects",
        "geometry_rhino/small_geometry_rhino",
        "=",
        "geometry_rhino/rhino_objects",
        "Open the Rhino model of the same name first.",
    ),
    (
        "09_rotations_per_group",
        "geometry_srf/rotation_per_part",
        "geometry_srf/small_rotation_per_part",
        None,
        "Fixed, quarter turns or free.",
    ),
    (
        "10_order_of_parts",
        "fixed_order/fixed_order",
        "=",
        None,
        "Input Order Off, Loose or Strict, in the options of OpenNest2.",
    ),
    ("11_offcuts", "offcuts/offcuts", "=", None, "The rest of job 1 is used first in job 2."),
    (
        "12_cut_lines",
        "cut_lines/small_cut_lines",
        "=",
        None,
        "Edges shared by two parts are cut once.",
    ),
    ("13_label", "label/small_label", "=", None, "Names on the nested parts."),
    ("14_nest_report", "nest_report/small_nest_report", "=", None, "Area used, part list, CSV."),
    ("15_unroll", "unroll/curved_unroll", "=", None, "Curved surfaces laid flat."),
    (
        "16_box_packing_2d",
        "bin_packing/small_box_packing_2d",
        "=",
        None,
        "Flat parts by their bounding rectangles.",
    ),
    ("17_nesting_3d", "opennest3d/small_opennest3d", None, None, "Meshes in a box."),
    ("18_project_to_plane", "project/project_to_plane", "=", None, "Panels in space laid flat."),
    ("19_unroll_mesh", "mesh_unroll/mesh_unroll_nest", "=", None, "A mesh laid flat and nested."),
]

README = """OpenNest examples for Grasshopper {gh} ({rhino})

Needs OpenNest {version} or newer: _PackageManager in Rhino, search OpenNest, Install, restart Rhino.
Open a file and switch Run on.

{lines}

More examples: https://petrasvestartas.github.io/OpenNest/
"""


def contents(gh):
    """Name in the zip -> bytes, for Grasshopper 1 or 2."""
    out, lines = {}, []
    width = max(len(e[0]) for e in EXAMPLES) + 6

    for name, gh1, gh2, model, text in EXAMPLES:
        source = (
            f"{gh1}.ghx" if gh == 1 else gh2 and f"examples_gh2/{gh1 if gh2 == '=' else gh2}.ghz"
        )

        if not source:
            continue

        for path in [source] + ([f"{model}.3dm"] if model else []):
            with open(os.path.join(FILES, path), "rb") as f:
                out[name + os.path.splitext(path)[1]] = f.read()

        if gh == 2 and name == "11_offcuts":
            text += " Switch Run of job 2 on when job 1 is done."

        lines.append((name + os.path.splitext(source)[1]).ljust(width) + text)

    readme = README.format(
        gh=gh,
        rhino="Rhino 8 and 9" if gh == 1 else "Rhino 9",
        version=VERSION,
        lines="\n".join(lines),
    )
    out = {"README.txt": readme.replace("\n", "\r\n").encode(), **out}
    assert len(out) <= 20, "at most 20 files in a zip"

    return out


def main():
    ghx_version.main()

    for gh in (1, 2):
        path = os.path.join(FILES, f"opennestexamplesgh{gh}.zip")

        with zipfile.ZipFile(path, "w") as z:
            for name, data in contents(gh).items():
                info = zipfile.ZipInfo(name, DATE)
                info.create_system, info.compress_type, info.external_attr = (
                    3,
                    zipfile.ZIP_DEFLATED,
                    0o644 << 16,
                )
                z.writestr(info, data, compresslevel=9)

        print(os.path.relpath(path), os.path.getsize(path) // 1024, "KB")


if __name__ == "__main__":
    main()
