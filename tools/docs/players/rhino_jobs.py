"""Which example files are solved in Rhino for the players, and with which values.

name: (file, model or None, seconds to wait at most, [(object number in the file, input number or None, values), ...])
The object numbers are those of ghx.read(). Every combination of the values is one solution. See README.md.
"""

import itertools

JOBS = {
    "opennest2": ("opennest2/small_opennest2.ghx", None, 60, []),
    "cut_lines": ("cut_lines/small_cut_lines.ghx", None, 60, [(1, 3, [2, 4, 6])]),
    "geometry": (
        "geometry/small_geometry.ghx",
        None,
        60,
        [(4, None, [2, 4, 6]), (1, 4, [0, 10, 20])],
    ),
    "label": ("label/small_label.ghx", None, 60, [(5, 3, [0, 30, 80])]),
    "nest_report": ("nest_report/small_nest_report.ghx", None, 60, [(1, 3, [2, 3, 4])]),
    "long_part": ("geometry/small_long_part.ghx", None, 60, [(2, None, [0, 4, 12])]),
    "geometry_rhino": (
        "geometry_rhino/small_geometry_rhino.ghx",
        "geometry_rhino/rhino_objects.3dm",
        60,
        [],
    ),
    "geometry_surface": (
        "geometry_srf/small_geometry_surface.ghx",
        None,
        200,
        [(4, None, [20, 100])],
    ),
    "rotation_per_part": (
        "geometry_srf/small_rotation_per_part.ghx",
        None,
        200,
        [(0, 5, [1, 2]), (1, 5, [1, 4])],
    ),
    "inscribed_circle": (
        "inscribe_circle/inscribed_circle.ghx",
        None,
        30,
        [(4, None, [40, 70, 100])],
    ),
    "merge": (
        "merge/small_merge.ghx",
        "merge/merge.3dm",
        60,
        [(3, 1, [1, 2, 4]), (4, 1, [1, 2, 4])],
    ),
    "nest_options": ("nest_options/small_nest_options.ghx", None, 100, [(5, None, [1, 2, 4, 8])]),
    "opennest1": (
        "opennest1/small_opennest1.ghx",
        None,
        60,
        [(0, 2, [1, 10, 30]), (0, 5, [1, 2, 4])],
    ),
    "order_of_parts": ("opennest2/order_of_parts.ghx", None, 60, [(4, None, [0, 1, 2])]),
    "opennest3d": (
        "opennest3d/small_opennest3d.ghx",
        None,
        100,
        [(4, None, [0, 2, 5]), (5, 3, [1, 24])],
    ),
    "opennest_collision": (
        "opennest_collision/small_opennestcollision.ghx",
        None,
        200,
        [(2, 3, [200, 1000, 4000])],
    ),
    "opennest_constructive": (
        "opennest_constructive/small_opennestconstructive.ghx",
        None,
        60,
        [(1, 4, [0, 5, 10])],
    ),
    "pack_objects": (
        "pack/small_pack_objects.ghx",
        None,
        30,
        [(1, None, [600, 887]), (2, None, [61, 200])],
    ),
    "principal_component_analysis": (
        "pca/principal_component_analysis.ghx",
        None,
        30,
        [(2, None, [50, 1000])],
    ),
    "project_to_plane": ("project/project_to_plane.ghx", None, 30, []),
    "region_slits": (
        "region_slits/region_slits.ghx",
        None,
        30,
        [(2, None, [3, 6, 10]), (3, None, [0, 5, 10])],
    ),
    "rhino_objects": ("rhino_objects/rhino_objects.ghx", "rhino_objects/rhino_objects.3dm", 30, []),
    "sheets": ("sheets/small_sheets.ghx", None, 60, [(0, 4, [0, 10, 30])]),
    "sheets_surfaces": (
        "sheets_surfaces/small_sheet_surface.ghx",
        None,
        200,
        [(1, None, [1, 100])],
    ),
    "simplify": ("simplify/simplify.ghx", None, 30, [(2, None, [1, 5, 12.26, 30])]),
    "text": ("text/small_text.ghx", None, 30, [(1, None, [0.5, 1])]),
    "transform_object": (
        "transform_guid/transform_object.ghx",
        "transform_guid/transform_object.3dm",
        30,
        [(3, None, [2, 5, 10])],
    ),
    "unroll": ("unroll/curved_unroll.ghx", None, 60, []),
    "bounding_box_edges": ("bbox_edges/bounding_box_edges.ghx", None, 30, []),
    "box_packing": ("bin_packing/box_packing.ghx", None, 60, []),
    "box_packing_2d": ("bin_packing/small_box_packing_2d.ghx", None, 60, []),
}


def combos(name):
    """[(key such as '0-2', {(object, input): value})]"""
    controls = JOBS[name][3]

    for pick in itertools.product(*(range(len(c[2])) for c in controls)):
        yield "-".join(map(str, pick)) or "x", {c[:2]: c[2][i] for c, i in zip(controls, pick)}
