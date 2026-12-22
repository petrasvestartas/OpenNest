#pragma once
#include <vector>

// Layout helpers around the sheets.
namespace on_core {

// Quads and triangles (interleaved x,y) that tile bounding box minus outline. Empty when the outline
// already fills its bounding box. The outline may or may not repeat its first point.
std::vector<std::vector<double>> frame_keepouts(int n, const double* xy);

// Lays `count` sheets out in rows by cycling through the given cells (sheet size plus gap). row_counts
// says how many sheets go into each row, cycling as well. dx is the right edge of the sheet, dy the top
// of its row, measured downwards.
void sheet_grid(const std::vector<double>& widths, const std::vector<double>& heights, double gap_x,
                const std::vector<int>& row_counts, int count, double* dx, double* dy);

} // namespace on_core
