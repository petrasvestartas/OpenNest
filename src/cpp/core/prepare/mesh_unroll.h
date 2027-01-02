#pragma once
#include <array>
#include <vector>

// Lays a mesh of polygons flat. The faces are the nodes of a graph, the edges between them its
// links; Kruskal's algorithm decides which links fold and which are cut, so that every piece is
// flat without overlaps. Smooth pieces can be flattened as a whole instead (boundary first
// flattening), which keeps the angles and the length of the border but not the area.
namespace on_core {

using Point3a = std::array<double, 3>;
using Point2a = std::array<double, 2>;

/// Faces as numbers of points. Faces may have any number of corners and need not be convex.
struct PolygonMesh {
    std::vector<Point3a> points;
    std::vector<std::vector<int>> faces;
};

/// How a piece is laid flat.
enum MeshUnrollMethod {
    MESH_UNFOLD = 0,  // every face keeps its shape, the edges fold
    MESH_FLATTEN = 1, // boundary first flattening: faces change their size
};

/// Which edges stay together first.
enum MeshUnrollWeight {
    MESH_WEIGHT_BEST = 0,   // all others below, the result with the fewest pieces
    MESH_WEIGHT_LENGTH = 1, // long edges stay together
    MESH_WEIGHT_ANGLE = 2,  // flat edges stay together, sharp ones are cut
    MESH_WEIGHT_MIXED = 3,  // half and half
    MESH_WEIGHT_MIDDLE = 4, // from the middle of the mesh outwards
    MESH_WEIGHT_SIZE = 5,   // large faces stay together: cuts run where the mesh is narrow
};

/// The shape of the pieces.
enum MeshUnrollShape {
    MESH_SHAPE_FREE = 0,     // whatever gives few pieces
    MESH_SHAPE_STRAIGHT = 1, // strips along a line, one face wide
    MESH_SHAPE_CURVED = 2,   // strips along a line or an arc, one face wide
    MESH_SHAPE_BLOCKS = 3,   // groups that fill a rectangle
    MESH_SHAPE_BEST = 4,     // all others are tried on the sheet, see straightness
    MESH_SHAPE_STRIPES = 5,  // even stripes cut through the mesh, not along its edges
};

/// For MESH_SHAPE_STRIPES: the way the stripes run.
enum MeshStripeDirection {
    MESH_STRIPES_BEST = 0,     // all below, the one with the straightest stripes
    MESH_STRIPES_ALONG = 1,    // where the mesh bends the least: along a tube
    MESH_STRIPES_ACROSS = 2,   // where it bends the most: round a tube
    MESH_STRIPES_DIAGONAL = 3, // at 45 degrees between both
};

/// The wish for one edge, given by its two points.
struct MeshEdgeWish {
    int a;
    int b;
    double weight; // below 0 = always cut; else it replaces the weight, the smallest folds first
};

/// Settings of mesh_unroll.
struct MeshUnrollSettings {
    int method = MESH_UNFOLD;
    int weight = MESH_WEIGHT_BEST;
    int max_faces = 0; // per piece, 0 = no limit

    /// Pieces with fewer faces join a neighbour, whatever their shape. 0 = those with 1 or 2 faces, or with
    /// less than a fifth of the area of a usual piece; 1 = none.
    int min_faces = 0;
    double max_angle = 0; // radians: an edge that folds more is cut. 0 = no limit

    int shape = MESH_SHAPE_FREE;

    /// How regular the pieces are, 0 to 1, for all shapes but the free one: strips against a line or
    /// an arc, and blocks by the share of their smallest rectangle that they fill. What stays over
    /// beside strips joins like blocks. 0 = 0.9; not for MESH_SHAPE_BEST.
    double regular = 0;

    /// For MESH_SHAPE_BEST: 0 = only the number of sheets counts, 1 = only how well the pieces fill
    /// their rectangles.
    double straightness = 0;

    /// For MESH_FLATTEN: no side of a face changes by a larger share of its length, 0.02 = 2 %.
    /// 0 = no limit.
    double max_stretch = 0;

    /// Every piece fits a sheet of this size, turned if needed. 0 = no limit.
    double sheet_width = 0;
    double sheet_height = 0;

    /// For MESH_SHAPE_STRIPES: the way they run, see MeshStripeDirection; not used with guide lines.
    int stripe_direction = MESH_STRIPES_BEST;
    double stripe_width = 0;  // 0 = a twelfth of the side of a square with the area of the mesh
    double stripe_length = 0; // longest piece. 0 = the sheet, or 15 widths without one

    /// Flaps along the cuts: 0 = none, 1 = on one side of every cut, 2 = on both, 3 = also on the
    /// border of the mesh.
    int flaps = 0;
    double flap_width = 0; // 0 = a quarter of the stripe, or of a usual edge of the mesh, and
                           // at least 4 times rivet_size
    double flap_angle = 0; // radians between a side and the end of its flap. 0 = 60 degrees

    /// Holes for rivets in the flaps and in the pieces they lie on. 0 = none
    double rivet_size = 0;    // diameter
    double rivet_spacing = 0; // about from hole to hole on a flap. 0 = 10 times the diameter

    /// Points this close are one, also in the flat pieces; faces may be this far from flat.
    /// 0 = a hundred-thousandth of the size of the mesh.
    double tolerance = 0;
    double gap = -1; // between the pieces in their row. Below 0 = a twentieth of the largest
};

/// What became of an edge.
enum MeshEdgeState {
    MESH_EDGE_BORDER = 0, // only one face
    MESH_EDGE_FOLD = 1,   // both faces in one piece, side by side
    MESH_EDGE_CUT = 2,
};

/// An edge with its faces. Sides count as the corners of the face: side k runs to corner k + 1.
struct MeshUnrollEdge {
    int face_a = -1;
    int side_a = -1;
    int face_b = -1; // -1 = none
    int side_b = -1;
    int state = MESH_EDGE_BORDER;
    double angle = 0; // radians between the two faces, 0 = flat, above 0 = mountain fold
};

/// What a line of a piece is.
enum MeshLineKind {
    MESH_OUTLINE = 0,  // closed, counter-clockwise
    MESH_HOLE = 1,     // closed, clockwise
    MESH_MOUNTAIN = 2, // two points
    MESH_VALLEY = 3,   // two points
    MESH_FLAT = 4,     // two points: an edge that folds less than 0.001 radians
    MESH_SLIT = 5,     // closed, without width: a cut inside the piece
    MESH_CARRIED = 6,  // open: a line drawn on the mesh, or one point
    MESH_FLAP = 7,     // two points: where a flap bends, which the outline goes round
    MESH_RIVET = 8,    // one point: the middle of a hole for a rivet
};

struct MeshLine {
    int kind;
    std::vector<Point2a> points;
    int carried =
        -1; // for MESH_CARRIED its place in the list. For MESH_RIVET the number of the rivet,
            // which its two holes have in common
};

/// A flat piece, seen from the front of its faces.
struct MeshPiece {
    std::vector<int> faces;
    std::vector<MeshLine> lines; // outline first, then holes, then folds, then what is carried
    bool fits = true;            // on the sheet; false only for a single face that is larger
    double length_error = 0;     // flat against space, relative, worst side of a face
    double area_error = 0;       // flat against space, relative, worst triangle
};

/// One way to cut the mesh that MESH_SHAPE_BEST has tried.
struct MeshTry {
    int shape;
    double regular;
    int pieces;
    double sheets; // estimated, the last one by the share in use
    double fill;   // area of the pieces over that of their smallest rectangles
    bool taken;
};

/// The flat mesh, its pieces, and what became of every edge.
struct MeshUnrolled {
    std::vector<MeshPiece> pieces;
    std::vector<int> face_piece; // per face, -1 = without area
    std::vector<Point2a> points; // of the flat mesh
    /// Per face as its corners. Empty = without area, or torn: a face that is not flat and would
    /// overlap itself.
    std::vector<std::vector<int>> face_points;
    std::vector<MeshUnrollEdge> edges;
    std::vector<MeshTry> tries; // only for MESH_SHAPE_BEST

    /// For MESH_SHAPE_STRIPES the triangles the stripes are made of: all numbers of faces above are
    /// theirs, and so are the edges. Empty for other shapes.
    PolygonMesh stripes;
};

/// Lays a mesh flat. Guides: lines on the mesh that stripes follow. Carried: lines or single points drawn on the mesh, which are laid flat with
/// it and part at the cuts. Throws std::invalid_argument for numbers that are not finite or point
/// nowhere.
MeshUnrolled mesh_unroll(
    const PolygonMesh& mesh,
    const std::vector<MeshEdgeWish>& wishes,
    const std::vector<std::vector<Point3a>>& carried,
    const std::vector<std::vector<Point3a>>& guides,
    const MeshUnrollSettings& settings
);

} // namespace on_core
