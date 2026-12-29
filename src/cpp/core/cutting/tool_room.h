#pragma once
#include <string>
#include <vector>

#include "tool_path.h"

// The outline to nest so that the tool of a plate never reaches another plate or the edge of the
// sheet.
namespace on_core {

/// Room for a part and its tool.
struct ToolRoom {
    std::string error; // empty = fine

    /// The outline, then the openings another part may lie in. The outline is the plate seen from
    /// above, larger only where the tool goes further than its diameter away from it. Nest it with
    /// a spacing and a margin of one tool diameter. A ring that needs no room is the ring as given,
    /// bit for bit, and so is every point of a larger one that needs none. An opening is left out,
    /// that is filled, when an edge in it is slanted.
    std::vector<std::vector<Point2a>> rings;
    std::vector<int> ring; // of the plate, for each of them
    /// So far at most the tool goes beyond its diameter from the plate; 0 = no room needed.
    double most = 0;
};

/// path: tool_path(input). An edge that the tool cannot follow (ToolPath::holds) has no way and
/// gets no room. The tool stays within one diameter and one tolerance of the outline.
ToolRoom tool_room(const ToolPathInput& input, const ToolPath& path);

} // namespace on_core
