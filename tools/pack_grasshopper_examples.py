#!/usr/bin/env python3
"""Pack the Grasshopper examples for the website and Food4Rhino:  python tools/pack_grasshopper_examples.py

Writes docs/components/files/opennestexamplesgh1.zip (Grasshopper 1) and opennestexamplesgh2.zip (Grasshopper 2)
from the single files beside them. The same files always give the same zips. No packages needed.
"""
import os
import zipfile

FILES = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "docs", "components", "files")
VERSION = "2.109"
DATE = (2026, 12, 23, 0, 0, 0)

# name in the zip, Grasshopper 1 file (.ghx), Grasshopper 2 file (.ghz in examples_gh2), Rhino model, one line for the README.
# None = there is no such file, "=" = same name as in Grasshopper 1.
EXAMPLES = [
    ("01_first_nest/first_nest", "opennest2/small_opennest2", "=", None, "Start here: sheet, parts, OpenNest2."),

    ("02_solvers/opennest1", "opennest1/small_opennest1", "=", None, "OpenNest1, all settings on one component."),
    ("02_solvers/opennest_collision", "opennest_collision/opennestcollision", "opennest_collision/opennest_collsions", None,
     "OpenNestCollision, 48 curved strips on one sheet. Takes some minutes."),
    ("02_solvers/opennest_constructive", "opennest_constructive/small_opennestconstructive", "=", None,
     "OpenNestConstructive, places part by part within a time limit."),
    ("02_solvers/nest_options", "nest_options/small_nest_options", "=", None, "NestOptions, solver settings from the canvas."),

    ("03_sheets_and_parts/sheets", "sheets/small_sheets", "=", None, "Sheets of different shapes, with a margin."),
    ("03_sheets_and_parts/sheets_from_surfaces", "sheets_surfaces/small_sheet_surface", "=", None, "Surfaces as sheets, holes stay free."),
    ("03_sheets_and_parts/parts_from_curves", "geometry/small_geometry", "=", None, "Closed curves as parts, with holes and copies."),
    ("03_sheets_and_parts/parts_with_attributes", "geometry/geometry", None, None, "Points, lines and other geometry that move with their part."),
    ("03_sheets_and_parts/parts_from_surfaces", "geometry_srf/small_geometry_surface", "=", None, "Flat surfaces as parts."),
    ("03_sheets_and_parts/parts_from_solids", "geometry_solids/geometry_solids", "=", None, "Plates of a 3D model as parts, sorted by thickness."),
    ("03_sheets_and_parts/parts_from_rhino_objects", "geometry_rhino/small_geometry_rhino", "=", "geometry_rhino/rhino_objects",
     "Objects of a Rhino model as parts."),
    ("03_sheets_and_parts/merge", "merge/small_merge", "=", "merge/merge", "Two groups of parts in one nest."),

    ("04_rotations/copies_and_rotations_per_part", "opennest2/opennest2", "=", None, "Own number of copies and rotations for every part."),
    ("04_rotations/rotations_per_group", "geometry_srf/rotation_per_part", "geometry_srf/small_rotation_per_part", None,
     "Fixed, quarter turns or free, one limit per group."),
    ("04_rotations/long_part", "geometry/long_part", "=", None, "A part that fits its sheet only at an angle."),

    ("05_order_of_parts/order_opennest2", "fixed_order/fixed_order", "=", None, "Input Order Off, Loose or Strict, in the options of OpenNest2."),
    ("05_order_of_parts/order_opennest1", "opennest2/order_of_parts", "=", None, "Input Order 0, 1 or 2 with a slider, OpenNest1."),

    ("06_offcuts/offcuts", "offcuts/offcuts", "=", None, "The rest of job 1 is used first in job 2."),
    ("07_cut_lines/cut_lines", "cut_lines/small_cut_lines", "=", None, "Edges shared by two parts are cut once."),
    ("08_label/label", "label/small_label", "=", None, "Names on the nested parts."),
    ("09_nest_report/nest_report", "nest_report/small_nest_report", "=", None, "Area used, part list, CSV."),

    ("10_unroll/unroll_curved_surfaces", "unroll/curved_unroll", None, None, "Curved surfaces laid flat."),
    ("10_unroll/unroll_and_pack", "unroll/small_unroll", "=", None, "Many folded plates laid flat, in rows."),
    ("10_unroll/unroll_with_text", "unroll/unroll", "=", None, "Points and text laid flat with their surface."),

    ("11_box_packing/box_packing_3d", "bin_packing/box_packing", "=", None, "Boxes in a container."),
    ("11_box_packing/box_packing_2d", "bin_packing/small_box_packing_2d", "=", None, "Flat parts by their bounding rectangles."),
    ("12_nesting_3d/nesting_3d", "opennest3d/small_opennest3d", None, None, "OpenNest3D, meshes in a box."),

    ("13_helpers/pack_objects", "pack/small_pack_objects", "=", None, "Objects in rows, without nesting."),
    ("13_helpers/project_to_plane", "project/project_to_plane", "=", None, "Panels in space laid flat."),
    ("13_helpers/region_slits", "region_slits/region_slits", "=", None, "Slits where plates cross."),
    ("13_helpers/simplify", "simplify/simplify", "=", None, "Outlines with fewer points."),
    ("13_helpers/text", "text/text", "=", None, "Text as curves, single line or from a font."),
    ("13_helpers/inscribed_circle", "inscribe_circle/inscribed_circle", "=", None, "Largest circle inside a part."),
    ("13_helpers/principal_axes", "pca/principal_component_analysis", "=", None, "Main directions of a set of points."),
    ("13_helpers/bounding_box_edges", "bbox_edges/bounding_box_edges", None, None, "Edges and sizes of a bounding box."),
    ("13_helpers/rhino_objects", "rhino_objects/rhino_objects", "=", "rhino_objects/rhino_objects", "Reads objects of a Rhino model."),
    ("13_helpers/transform_rhino_object", "transform_guid/transform_object", "=", "transform_guid/transform_object", "Moves an object in the Rhino model."),
]

README = """OpenNest examples for Grasshopper {gh} ({rhino})

1. Rhino: _PackageManager, search OpenNest, Install, restart Rhino. The files need OpenNest {version} or newer.
2. Open a file. Where there is a Rhino model (.3dm) of the same name, open that first.
3. Switch Run on.

{lines}

https://petrasvestartas.github.io/OpenNest/
"""


def contents(gh):
    """Name in the zip -> bytes, for Grasshopper 1 or 2."""
    out, lines, folder = {}, [], f"opennestexamplesgh{gh}/"
    width = max(len(e[0]) for e in EXAMPLES) + 6
    for name, gh1, gh2, model, text in EXAMPLES:
        source = f"{gh1}.ghx" if gh == 1 else gh2 and f"examples_gh2/{gh1 if gh2 == '=' else gh2}.ghz"
        if not source:
            continue
        for path in [source] + ([f"{model}.3dm"] if model else []):
            with open(os.path.join(FILES, path), "rb") as f:
                out[folder + name + os.path.splitext(path)[1]] = f.read()
        lines.append((name + os.path.splitext(source)[1]).ljust(width) + text)
    readme = README.format(gh=gh, rhino="Rhino 8 and 9" if gh == 1 else "Rhino 9", version=VERSION, lines="\n".join(lines))
    return {folder + "README.txt": readme.replace("\n", "\r\n").encode(), **out}


def main():
    for gh in (1, 2):
        path = os.path.join(FILES, f"opennestexamplesgh{gh}.zip")
        with zipfile.ZipFile(path, "w") as z:
            for name, data in contents(gh).items():
                info = zipfile.ZipInfo(name, DATE)
                info.create_system, info.compress_type, info.external_attr = 3, zipfile.ZIP_DEFLATED, 0o644 << 16
                z.writestr(info, data, compresslevel=9)
        print(os.path.relpath(path), os.path.getsize(path) // 1024, "KB")


if __name__ == "__main__":
    main()
