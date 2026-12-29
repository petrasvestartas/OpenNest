#pragma once
#include <limits>
#include <string>
#include <vector>

#include "../job/nest_report.h"
#include "../on_core_capi.h"
#include "tool_path.h"

// A nest before it is cut: what would go wrong, one finding for each place, in plain words.
// Geometry only; nothing about speed, clamps, tabs or the limits of a machine.
namespace on_core {

struct CheckSheet {
    PartRings rings;
    double grain = 0;
};

/// A part to be checked, with its slanted faces and marks.
struct CheckPart {
    std::string name; // in the sentences; empty = its number
    PartRings rings;  // as drawn, outline first, then the holes
    /// With slanted edges both faces, as in ToolPathInput; they count in place of `rings`
    std::vector<std::vector<Point2a>> below;
    std::vector<std::vector<Point2a>> above;
    double thickness = 0;
    /// Engravings as drawn; a closed one ends with its first point.
    std::vector<std::vector<double>> marks;
    double grain = std::numeric_limits<double>::quiet_NaN(); // degrees, NaN = none
    bool one_way = false;
    int copies = 0; // that are wanted; 0 = as many as `placed` has
};

/// Where one copy of a part lies.
struct CheckCopy {
    int part = 0;
    int sheet = 0;
    on_placement at{};
}; // or ON_CHECK_NO_SHEET, ON_CHECK_FIND

/// Everything that is checked: sheets, parts, places, cut lines and settings.
struct CheckInput {
    std::vector<CheckSheet> sheets;
    std::vector<CheckPart> parts;
    std::vector<CheckCopy> placed;
    /// That will be cut, where they lie; a closed one ends with its first point.
    std::vector<std::vector<double>> lines;
    double kerf = 0; // full width of the cut: of the laser, the saw or the tool
    /// How far the points may be from the true curves; smaller faults are not told.
    double tolerance = 0;
    int first_number = 0; // of parts, copies, sheets and edges in the sentences: 0 or 1
};

/// One thing to change or to look at, with its place in the drawing.
struct Finding {
    int kind = 0; // ON_CHECK_..., 1 = has to be changed, 2 = to be looked at
    int level = 1;
    int part = -1; // copy: number within the part; -1 = none, or every copy
    int copy = -1;
    int other_part = -1;
    int other_copy = -1;
    int sheet = -1;
    int ring = -1; // of `part`
    int edge = -1;
    int count = 1; // ON_CHECK_CORNER: so many places of the part, the largest one is given

    /// x, y lie on the sheet, for every copy on that of the first one; false: in the drawing.
    bool placed = true;
    double x = 0;
    double y = 0;
    double amount = 0;
    std::string text;
};

struct CheckResult {
    std::vector<Finding> findings; // level by level, kind by kind
    std::string summary; // what was looked at, where nothing was found, and what was not looked at
};

/// Checks a finished layout before it is cut.
CheckResult check_cuts(const CheckInput& input);

} // namespace on_core
