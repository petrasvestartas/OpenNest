#pragma once
#include <functional>
#include <vector>

// Makes a finished layout tidy: loose parts are taken out and put back where they touch other parts and the sheet
// edge along the greatest length, alone or two equal parts as one block (two right triangles as a rectangle).
// No part leaves the box around the parts of its sheet, so sheets and used length stay as they are. With
// TidySettings::fill they may only get less: parts go into free places of other sheets.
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
    int batch = 0;                            // it may only go to sheets of its batch
};

struct TidySheet {
    std::vector<std::vector<double>> rings;   // outer ring first, then holes
    int batch = 0;
};

// Which free places the finish may fill at its end. The sheet that keeps the largest rest gives its parts to the others
// and is closed up behind a straight cut; parts left out are placed where they fit.
enum class TidyFill {
    none,       // sheets and used length stay
    own,        // no part changes its sheet (strict order of parts): the sheet with the rest is closed up only
    earlier,    // parts go to earlier sheets only (loose order)
    any
};

struct TidySettings {
    double gap = 0;          // distance the parts keep from each other; they then count as touching at this distance
    double edge_gap = 0;     // distance to the sheet edge and to sheet holes
    double tolerance = 0;    // edges this close share their length; 0 = a ten-thousandth of the middle part size
    int passes = 0;          // rounds over all parts; 0 = 3
    bool pairs = true;       // also move two equal parts as one block
    bool solid_parts = false;   // parts count as filled: no copy is put into a hole of another part
    TidyFill fill = TidyFill::none;
    bool free_sheets = false;   // NestJob::tidy only: parts left out may also go to sheets nothing lies on
    double work = 0;         // limit of the geometry work over all sheets, about the number of edge pairs looked at;
                             // 0 = 4e6, some tenths of a second. It decides when the finish ends, so the same input
                             // gives the same output.
    double seconds = 0;      // emergency stop by the clock, should the work count be far off; 0 = 60 s, or 1 s when `work`
                             // is set above its default. Reached with the default only if something is wrong.
    std::function<bool()> stopped;   // asked often; true ends the finish at once with the moves made so far
};

struct TidyReport {
    double contact_before = 0, contact_after = 0;   // length the parts share with each other and with the sheet edge
    int moved = 0, paired = 0;                      // copies that were moved; of them, copies moved as blocks of two
};

// Changes angle, tx and ty of the copies it moves, with `fill` also their sheet. The same input gives the same output.
TidyReport tidy_layout(const std::vector<TidyGroup>& groups, const std::vector<TidySheet>& sheets,
                       std::vector<TidyCopy>& copies, const TidySettings& settings);

// Two copies of a part as one block, for a search that places the block as one part.
// In the block's own coordinates the first copy is R(angle) * x and the second one R(angle + turn) * x + (dx, dy).
// A block placed at angle a and (tx, ty) puts the first copy at angle a + angle and (tx, ty), the second one at angle
// a + angle + turn and (tx, ty) + R(a) * (dx, dy). The copies keep `gap` from each other.
struct PairBlock {
    bool ok = false;
    double angle = 0, turn = 0, dx = 0, dy = 0;   // radians
    double fill = 0, single_fill = 0;             // share of the upright box that the block and one part alone fill
    bool rectangle = false;                       // the block fills its box: the outline is that box
    std::vector<double> outline;                  // x,y of the block's outer ring
};

// The block of two copies of `group` that fills its upright box best, with the copies touching along an edge.
// Only turns the group's rotations allow. ok = false: the part has no such block (a rectangle, a round part).
PairBlock pair_block(const TidyGroup& group, double gap);

} // namespace on_core
