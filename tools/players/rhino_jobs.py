"""Which example files are solved in Rhino for the players, and with which values.

name: (file, model or None, seconds to wait at most, [(object number in the file, input number or None, values), ...])
The object numbers are those of ghx.read(). Every combination of the values is one solution. See docs/developing.md.
"""
import itertools

JOBS = {
    "geometry": ("geometry/geometry.ghx", None, 60, [(33, None, [0, 10, 20]), (32, None, [1, 2, 4])]),
    "long_part": ("geometry/long_part.ghx", None, 60, [(7, None, [1, 4, 12])]),
    "geometry_rhino": ("geometry_rhino/rhino_objects.ghx", "geometry_rhino/rhino_objects.3dm", 30, []),
    "geometry_surface": ("geometry_srf/geometry_surface.ghx", None, 200, [(11, None, [20, 100])]),
    "rotation_per_part": ("geometry_srf/rotation_per_part.ghx", None, 200, [(5, None, [1, 2]), (10, None, [1, 4]), (0, None, [0, 8])]),
    "inscribed_circle": ("inscribe_circle/inscribed_circle.ghx", None, 30, [(6, None, [40, 70, 100])]),
    "merge": ("merge/merge.ghx", "merge/merge.3dm", 60, [(1, None, [1, 2, 4]), (6, None, [1, 2, 4])]),
    "nest_options": ("nest_options/nest_options.ghx", None, 100, []),
    "opennest1": ("opennest1/opennest1.ghx", None, 100, [(9, 5, [1, 2, 4]), (9, 7, [1, 2, 3])]),
    "order_of_parts": ("opennest2/order_of_parts.ghx", None, 100, []),
    "opennest3d": ("opennest3d/opennest3d.ghx", None, 100, [(6, None, [0, 2, 5]), (3, None, [1, 24])]),
    "opennest_collision": ("opennest_collision/opennestcollision.ghx", None, 300, [(6, None, [200, 2000, 10000])]),
    "opennest_constructive": ("opennest_constructive/opennestconstructive.ghx", None, 60, [(6, None, [0, 5, 10]), (8, None, [2, 10])]),
    "pack_objects": ("pack/pack_objects.ghx", None, 30, [(18, None, [600, 887]), (19, None, [61, 200])]),
    "principal_component_analysis": ("pca/principal_component_analysis.ghx", None, 30, [(4, None, [50, 1000])]),
    "project_to_plane": ("project/project_to_plane.ghx", None, 30, []),
    "region_slits": ("region_slits/region_slits.ghx", None, 30, [(4, None, [3, 6, 10]), (5, None, [0, 5, 10])]),
    "rhino_objects": ("rhino_objects/rhino_objects.ghx", "rhino_objects/rhino_objects.3dm", 30, []),
    "sheets": ("sheets/sheets.ghx", None, 100, [(18, None, [0, 3, 10]), (11, None, [10, 40])]),
    "sheets_surfaces": ("sheets_surfaces/sheet_surface.ghx", None, 200, [(16, None, [1, 100])]),
    "simplify": ("simplify/simplify.ghx", None, 30, [(4, None, [1, 5, 12.26, 30])]),
    "text": ("text/text.ghx", None, 30, [(10, None, [0.5, 1, 2])]),
    "transform_object": ("transform_guid/transform_object.ghx", "transform_guid/transform_object.3dm", 30, [(5, None, [2, 5, 10])]),
    "unroll": ("unroll/unroll.ghx", None, 60, []),
    "bounding_box_edges": ("bbox_edges/bounding_box_edges.ghx", None, 30, []),
    "box_packing": ("bin_packing/box_packing.ghx", None, 60, []),
    "box_packing_2d": ("bin_packing/box_packing_2d.ghx", None, 60, [(13, None, [25, 50, 100]), (7, None, [4, 6, 10])]),
}


def combos(name):
    """[(key such as '0-2', {(object, input): value})]"""
    controls = JOBS[name][3]
    for pick in itertools.product(*(range(len(c[2])) for c in controls)):
        yield "-".join(map(str, pick)) or "x", {c[:2]: c[2][i] for c, i in zip(controls, pick)}
