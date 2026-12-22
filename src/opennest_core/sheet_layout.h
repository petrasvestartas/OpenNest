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

// How many times to repeat the user's sheets so that the parts are sure to fit: 1.8 times the part area over
// the sheet area plus 2, between 3 and 40. Areas are those of the bounding boxes.
int sheet_copies(double part_area, double sheet_area);

// Moves that line unplaced parts up in a row to the right of the sheets, bottoms on the lowest sheet edge.
// sheets_box is min x,y,z, max x,y,z of all sheets or null; part_boxes and moves hold 4 and 2 numbers a part.
void overflow_row(const double* sheets_box, int count, const double* part_boxes, double* moves);

// Which side of the common line each of two crossing plates is cut from. The plates cover [p0, p1] and
// [q0, q1] on that line.
enum class SlitCut { None = 0, Forward = 1, Backward = -1, Through = 2 };
bool slit_cuts(double p0, double p1, double q0, double q1, SlitCut& cut_p, SlitCut& cut_q);

} // namespace on_core
