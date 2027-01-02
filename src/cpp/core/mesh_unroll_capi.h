#pragma once
// C functions that lay a mesh flat through the graph of its faces (since version 30 of the core).
// The same rules as in on_core_capi.h. APPEND-ONLY.
#include "on_core_capi.h"

typedef struct on_mesh_unroll on_mesh_unroll;

/// Settings of on_mesh_unroll_create.
typedef struct on_mesh_unroll_settings {
    int struct_size; // sizeof(on_mesh_unroll_settings), required. Fields not covered are 0

    /// 0 = every face keeps its shape and the edges fold. 1 = boundary first flattening: a piece
    /// is stretched flat as a whole, its border keeps its length.
    int method;

    /// What stays together first: 1 long edges, 2 flat edges, 3 both alike, 4 what is near the
    /// middle of the mesh, 5 large faces. 0 = all of them are tried, and the result with the fewest pieces is
    /// taken, then the one with the shortest cuts.
    int weight;
    int max_faces; // per piece, 0 = no limit

    /// The shape of the pieces: 0 free, 1 straight strips, 2 strips along a line or an arc, 3 blocks
    /// that fill a rectangle, 4 = all of these are tried on the sheet, which must be given, and the
    /// best one is taken. 5 = even stripes that are cut through the mesh and not along its edges: a
    /// new mesh, see on_mesh_unroll_stripes. Wishes are not used then.
    int shape;

    /// Pieces with fewer faces join a neighbour, whatever their shape. 0 = those with 1 or 2 faces, or
    /// with less than a fifth of the area of a usual piece; 1 = none.
    int min_faces;

    /// Shape 5: the way the stripes run. 1 = where the mesh bends the least, along a tube; 2 = where
    /// it bends the most, round a tube; 3 = at 45 degrees between both; 0 = the one of these with
    /// the fewest and straightest pieces. Guide lines go before it.
    int stripe_direction;

    /// Flaps along the cuts: 0 none, 1 on one side of every cut, 2 on both, 3 also on the border of
    /// the mesh. Where there is no room a flap is lower or left out.
    int flaps;

    /// How regular these pieces are, 0 to 1: strips against a line or an arc, blocks by the share of
    /// their smallest rectangle that they fill. 0 = 0.9. Not for shape 0 and 4. For stripes the width
    /// over the width and the bend together, 0 = 0.5.
    double regular;

    /// For shape 4: 0 = only the number of sheets counts, 1 = only how well the pieces fill their
    /// rectangles.
    double straightness;
    double max_angle;    // radians: an edge that folds more is cut. 0 = no limit
    double max_stretch;  // method 1: no side of a face changes by a larger share of its length,
                         // 0.02 = 2 %. 0 = no limit
    double sheet_width;  // every piece fits a sheet of this size, turned if needed, except a single
    double sheet_height; // face that is larger. 0 = no limit

    /// A length: points this close are one, also in the flat pieces, and a face further from flat
    /// is split into triangles.
    /// 0 = a hundred-thousandth of the size of the mesh.
    double tolerance;
    double gap; // between the pieces in their row. Below 0 = a twentieth of the largest piece

    double stripe_width;  // 0 = a twelfth of the side of a square with the area of the mesh
    double stripe_length; // longest piece. 0 = the sheet, or 15 widths without one
    double flap_width; // 0 = a quarter of the stripe, or of a usual edge of the mesh, and at least
                       // 4 times rivet_size
    double flap_angle; // radians between a side and the end of its flap. 0 = 60 degrees

    /// Diameter of the holes for rivets, in the flaps and, where these will lie, in the next piece.
    /// Only where 1.5 diameters from the middle of the hole to an edge or a fold are free. 0 = none.
    double rivet_size;
    double rivet_spacing; // about from hole to hole on a flap. 0 = 10 times rivet_size
} on_mesh_unroll_settings;

/// One flat piece.
typedef struct on_mesh_piece {
    int faces;
    int lines;
    int fits;            // bool: on the sheet; 1 without a sheet
    int reserved;        // 0
    double length_error; // flat against space, relative, worst side of a face
    double area_error;   // flat against space, relative, worst triangle
} on_mesh_piece;

/// An edge with its faces. Side k of a face runs from its corner k to the next one.
typedef struct on_mesh_edge {
    int face_a;
    int side_a;
    int face_b; // -1 = none
    int side_b;
    int state;    // 0 border of the mesh, 1 fold, 2 cut
    double angle; // radians between the two faces, 0 = flat, above 0 = mountain fold
} on_mesh_edge;

/// One way to cut the mesh that shape 4 has tried.
typedef struct on_mesh_try {
    int shape;
    int pieces;
    int taken; // bool
    int reserved;
    double regular;
    double sheets; // estimated, the last one by the share in use
    double fill;   // area of the pieces over that of their smallest rectangles
} on_mesh_try;

/// Lays a mesh flat in pieces without overlaps. Method 1 cuts a piece in two when it would overlap,
/// stretch too much or miss the sheet.
///   face_sizes, corners   corners per face, then all corners as numbers of points. Any number of
///                         corners; a face need not be convex. Faces may be turned either way.
///   wishes                wish_count edges, 2 numbers of points each, with a weight: below 0 =
///                         always cut; else it replaces the weight of the edge. Weights are 0 to 1,
///                         the smallest fold first. A later wish for an edge replaces an earlier one
///   carried               carried_count lines or single points drawn on the mesh, with their number of
///                         points, then all points: laid flat with the mesh where it is nearest to
///                         them. They part at the cuts
///   guides                guide_count lines on the mesh, in the same way: stripes follow them
/// Edges with more than two faces are cut; the third face of one has a record of its own.
/// Null when the input is wrong. Free the result with on_mesh_unroll_destroy.
ON_API on_mesh_unroll* on_mesh_unroll_create(
    int point_count,
    const double* xyz,
    int face_count,
    const int* face_sizes,
    const int* corners,
    int wish_count,
    const int* wish_points,
    const double* wish_weights,
    int carried_count,
    const int* carried_sizes,
    const double* carried_xyz,
    int guide_count,
    const int* guide_sizes,
    const double* guide_xyz,
    const on_mesh_unroll_settings* settings
);

/// Frees a flat mesh.
ON_API void on_mesh_unroll_destroy(on_mesh_unroll* unrolled);

/// Counts: pieces, lines of all pieces, points of all lines, edges, points of the flat mesh, and
/// face numbers in all pieces (a face that was torn is in several); then the points and the triangles
/// of the stripes, 0 for other shapes.
ON_API int on_mesh_unroll_counts(const on_mesh_unroll* unrolled, int* out8);

/// One record per piece, the largest piece first. out_faces: the faces of all pieces. Null = not
/// wanted.
ON_API int on_mesh_unroll_pieces(
    const on_mesh_unroll* unrolled, on_mesh_piece* out, int* out_faces
);

/// Per line of all pieces its kind and number of points; all points x, y after each other. Kinds:
/// 0 outline (closed, counter-clockwise), 1 hole (closed, clockwise), 2 mountain fold, 3 valley
/// fold, 4 edge that folds less than 0.001 radians (2 points each), 5 slit: a cut inside the piece
/// without width (closed), 6 carried line (open, or 1 point), 7 where a flap bends (2 points): outlines
/// and holes go round the flaps; 8 the middle of a hole for a rivet (1 point). out_carried: the number
/// of the carried line; for kind 8 the number of the rivet, the same for its two holes; else -1.
/// The pieces lie in a row along x, each turned so that the longer side of its smallest rectangle
/// runs along x, with the low corner of its box on y = 0. Null = not wanted.
ON_API int on_mesh_unroll_lines(
    const on_mesh_unroll* unrolled,
    int* out_kinds,
    int* out_carried,
    int* out_sizes,
    double* out_xy
);

/// One record per edge of the mesh.
ON_API int on_mesh_unroll_edges(const on_mesh_unroll* unrolled, on_mesh_edge* out);

/// The flat mesh: its points x, y, and for every corner of the faces, in the order they were given,
/// the number of its flat point. -1 = a face without area, or one that is not flat and was torn
/// because it would overlap itself. Null = not wanted.
ON_API int on_mesh_unroll_mesh(const on_mesh_unroll* unrolled, double* out_xy, int* out_corners);

/// The mesh of the stripes, shape 5: its points x, y, z and three numbers of points per triangle. All
/// numbers of faces, and the corners of on_mesh_unroll_mesh, are those of this mesh. Null = not
/// wanted.
ON_API int on_mesh_unroll_stripes(
    const on_mesh_unroll* unrolled, double* out_xyz, int* out_triangles
);

/// The ways to cut that shape 4 has tried. Returns their number, 0 for other shapes. Null = only the
/// number.
ON_API int on_mesh_unroll_tries(const on_mesh_unroll* unrolled, on_mesh_try* out);
