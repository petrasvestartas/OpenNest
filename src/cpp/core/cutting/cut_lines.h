#pragma once
#include <algorithm>
#include <vector>

// Cutting lines for parts that touch: every piece of line once, joined to as few polylines as
// possible.
namespace on_core {

/// What a line of the input is.
enum class CutKind {
    Ring = 0,
    Open = 1,
    SheetEdge = 2,
    SheetArea = 3
}; // SheetEdge: what lies on it is not cut. SheetArea: only tells which sheet a line is on
enum class CutOrder {
    Input = 0,
    Travel = 1
};

/// A line to cut, on its sheet.
struct CutLine {
    /// Indices of input points; a closed line ends with the index it starts with.
    std::vector<int> points;
    int sheet = 0;
    int source = -1; // the input polyline this is, when it shares nothing; it may start elsewhere
};

/// Lengths before and after the shared edges were joined.
struct CutReport {
    double length_before = 0;
    double length_after = 0;
    double sheet_edge = 0;
    double travel = 0;
    double tolerance = 0;
    int starts_before = 0;
    std::vector<int> shared; // pieces that two or more edges have in common: pairs of input points
};

/// The tolerance of parts of this size (bounding-box diagonal) with coordinates up to `far`.
inline double tolerance_for(double size, double far) {
    return std::max(std::min(std::max(1e-4 * size, 3e-5), 2e-3 * size), 1e-13 * far);
}

/// kinds and sheets may be null: all closed parts, all on one sheet or on the sheet outline around
/// them. A tolerance of 0 or less picks cut_tolerance.
std::vector<CutLine> cut_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double tolerance,
    CutOrder order,
    CutReport& report
);

} // namespace on_core
