#pragma once
#include <array>
#include <string>
#include <vector>

// The way of a round tool around a flat plate with upright or slanted edges, made once for
// everything that depends on it: the room on the sheet, the check, the paths. Geometry only: no
// feeds, entries, tabs or limits of a machine.
namespace on_core {

using Point2a = std::array<double, 2>;

/// A part with slanted edges and the tool.
struct ToolPathInput {
    /// The two faces, seen from above, lower face on z = 0: outline first, then the openings,
    /// without a repeated last point. Both faces have the same rings with the same points: point i
    /// below and point i above are the ends of one corner line.
    std::vector<std::vector<Point2a>> below;
    std::vector<std::vector<Point2a>> above;
    double thickness = 0;
    double diameter = 0;
    double through = 0; // so far below the sheet the highest point of the flat end is
    /// 0 = a thousandth of the diameter. The tool enters the part by about this, on twisted edges
    /// by more: up to 2.8 thousandths of the diameter in the tests.
    double tolerance = 0;
    bool area = true; // false: ToolPath::area stays empty, which saves most of the time
};

struct ToolPose {
    std::array<double, 3> end;  // middle of the flat end
    std::array<double, 3> axis; // unit vector towards the holder
};

/// Kind of a move.
enum ToolMoveKind {
    TOOL_EDGE = 0,   // along an edge, the axis turning from one corner line to the next
    TOOL_CORNER = 1, // round the line of an outer corner

    /// From one edge to another one in an inner corner, over edges that are too short for the tool.
    TOOL_LINK = 2,
};

/// One move of the tool.
struct ToolMove {
    int kind = TOOL_EDGE;

    /// Edge i goes from point i to i + 1. Corner: the edge before it, in the direction of the tool.
    int ring = 0;
    int edge = 0;
    double from = 0; // TOOL_EDGE: shares of the edge as given
    double to = 0;
    bool joined = false; // starts where the move before it ends
    std::vector<ToolPose> poses;
};

/// What the tool cannot cut.
enum ToolGapKind {
    TOOL_GAP_ROUND =
        0, // an inner corner stays round. size: how far the material reaches out of the tool
    TOOL_GAP_EDGE = 1, // a stretch of an edge is not reached. size: its length
    TOOL_GAP_CORNER =
        2, // the tool cannot go round an outer corner. size: the angle that is missing, in degrees
    TOOL_GAP_TWIST =
        3, // a twisted edge: the tool touches it along a line, elsewhere up to `size` stays
};

/// A place the tool cannot cut as drawn.
struct ToolGap {
    int kind = 0;
    int ring = 0; // as in ToolMove
    int edge = 0;
    int edges = 1; // TOOL_GAP_ROUND: so many edges are cut in part or not at all
    Point2a at{};  // at half the thickness
    double size = 0;
};

/// Why the tool cannot go on where it leaves an edge.
enum ToolHoldReason {
    TOOL_HOLD_NARROW = 1, // a slot, a notch or an opening is narrower than the tool
    TOOL_HOLD_POINT = 2,  // the edge runs to a point on one face, the tool enters the next edge
    TOOL_HOLD_LEAN = 3,   // round an outer corner the tool would enter an edge that leans otherwise
    TOOL_HOLD_ROUND = 4,  // the edges are cut, but the tool cannot get round the corner between
};

/// Here the way of the tool is open: the part stays joined to the sheet, or the waste in an opening
/// to the part.
struct ToolHold {
    int ring = 0; // as in ToolMove. Ring 0: the part itself stays joined
    int edge = 0;
    double from = 0; // the shares of the edge that are not cut
    double to = 0;
    int reason = 0;
    int by_ring = -1; // the edge that stands in the way, -1 = none
    int by_edge = -1;
    Point2a at{};    // middle of that stretch, at half the thickness
    double size = 0; // its length. TOOL_HOLD_ROUND: 0
    /// Largest diameter that gets to `at`, below that of the tool; TOOL_HOLD_ROUND: 0.
    double fits = 0;
};

/// The path of the tool, with what it cannot cut.
struct ToolPath {
    std::string error;           // empty = fine
    std::vector<ToolMove> moves; // openings first, the part on the left of the tool

    /// All that the tool covers between z = 0 and the thickness, seen from above; holes are
    /// clockwise. Never less than it covers, at most three tolerances more.
    std::vector<std::vector<Point2a>> area;
    std::vector<ToolGap> gaps;   // what the round tool leaves
    std::vector<ToolHold> holds; // empty = the way goes all round, on every height
};

/// Finds the path of the tool around a part.
ToolPath tool_path(const ToolPathInput& input);

/// What a tool of this radius covers between the faces on these moves, seen from above; rings as in
/// ToolPath::area. Round things become polygons around them, at most `tolerance` larger.
std::vector<std::vector<Point2a>> tool_sweep(
    const std::vector<ToolMove>& moves,
    double thickness,
    double radius,
    double tolerance
);

} // namespace on_core
