#pragma once
#include <vector>

// Cutting lines for parts that touch: every piece of line once, joined to as few polylines as possible.
namespace on_core {

enum class CutKind { Ring = 0, Open = 1, SheetEdge = 2, SheetArea = 3 };   // SheetEdge: what lies on it is not cut. SheetArea: only tells which sheet a line is on
enum class CutOrder { Input = 0, Travel = 1 };

struct CutLine {
    std::vector<int> points;   // indices of input points; a closed line ends with the index it starts with
    int sheet = 0;
    int source = -1;           // the input polyline this is, when it shares nothing; it may start elsewhere
};

struct CutReport {
    double length_before = 0, length_after = 0, sheet_edge = 0, travel = 0, tolerance = 0;
    int starts_before = 0;
    std::vector<int> shared;   // pieces that two or more edges have in common: pairs of input points
};

// kinds and sheets may be null: all closed parts, all on one sheet or on the sheet outline around them.
// A tolerance of 0 or less picks cut_tolerance.
std::vector<CutLine> cut_lines(int count, const int* sizes, const double* xy, const int* kinds, const int* sheets,
                               double tolerance, CutOrder order, CutReport& report);

} // namespace on_core
