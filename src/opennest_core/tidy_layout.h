#pragma once
#include <functional>
#include <vector>

// Makes a finished layout tidy: loose parts are taken out and put back where they touch other parts and the sheet
// edge along the greatest length, alone or two equal parts as one block (two right triangles as a rectangle).
// No part leaves the box around the parts of its sheet, so sheets and used length stay as they are.
namespace on_core {

struct TidyGroup {
    std::vector<std::vector<double>> rings;   // as drawn: outer ring first, then holes; x,y, first point not repeated
    int rotations = 0;                        // N > 0: a copy may only turn by steps of 360 / N degrees. 0 = any angle
};

// Where a copy lies: x' = R(angle) * (mirrored ? (-x, y) : (x, y)) + (tx, ty), in the coordinates of its sheet.
struct TidyCopy {
    int group = 0, sheet = -1;                // sheet < 0: not placed, left alone
    bool mirrored = false;
    double angle = 0, tx = 0, ty = 0;         // radians
};

struct TidySheet {
    std::vector<std::vector<double>> rings;   // outer ring first, then holes
};

struct TidySettings {
    double gap = 0;          // distance the parts keep from each other; they then count as touching at this distance
    double edge_gap = 0;     // distance to the sheet edge and to sheet holes
    double tolerance = 0;    // edges this close share their length; 0 = a ten-thousandth of the middle part size
    int passes = 0;          // rounds over all parts; 0 = 3
    bool pairs = true;       // also move two equal parts as one block
    double work = 0;         // limit of the geometry work over all sheets, about the number of edge pairs looked at;
                             // 0 = 4e6, some tenths of a second. It decides when the finish ends, so the same input
                             // gives the same output.
    double seconds = 0;      // emergency stop by the clock, should the work count be far off; 0 = 1 s
    std::function<bool()> stopped;   // asked often; true ends the finish at once with the moves made so far
};

struct TidyReport {
    double contact_before = 0, contact_after = 0;   // length the parts share with each other and with the sheet edge
    int moved = 0, paired = 0;                      // copies that were moved; of them, copies moved as blocks of two
};

// Changes angle, tx and ty of the copies it moves. The same input gives the same output.
TidyReport tidy_layout(const std::vector<TidyGroup>& groups, const std::vector<TidySheet>& sheets,
                       std::vector<TidyCopy>& copies, const TidySettings& settings);

} // namespace on_core
