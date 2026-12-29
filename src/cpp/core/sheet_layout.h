#pragma once
#include <vector>

// Layout helpers around the sheets.
namespace on_core {

/// Quads and triangles (interleaved x,y) that tile bounding box minus outline. Empty when the
/// outline already fills its bounding box. The outline may or may not repeat its first point.
std::vector<std::vector<double>> frame_keepouts(int n, const double* xy);

/// Lays `count` sheets out in rows by cycling through the given cells (sheet size plus gap).
/// row_counts says how many sheets go into each row, cycling as well. dx is the right edge of the
/// sheet, dy the top of its row, measured downwards. clear: a row with a taller sheet than all
/// before goes so far down that it stays below the row above.
void sheet_grid(
    const std::vector<double>& widths,
    const std::vector<double>& heights,
    double gap_x,
    const std::vector<int>& row_counts,
    int count,
    double* dx,
    double* dy,
    bool clear = false
);

/// How many times to repeat the user's sheets so that the parts are sure to fit: 1.8 times the part
/// area over the sheet area plus 2, between 3 and 40. Areas are those of the bounding boxes.
int sheet_copies(double part_area, double sheet_area);

/// How many sheets to offer a solver so that the parts never run out of them. The sheet_count
/// sheets are repeated in turn; sheets and parts are width, height of their boxes. sheet_fill:
/// share of its box that a sheet covers. strict: no part goes back to an earlier sheet. The answer
/// is at_least while twice the estimate stays below it, above that one round of sheets for every
/// copy, which is always enough. expected: about so many will hold the parts, whole rounds.
int sheet_supply(
    int sheet_count,
    const double* sheet_boxes,
    const double* sheet_fill,
    int part_count,
    const double* part_boxes,
    const int* copies,
    bool strict,
    int at_least,
    int& expected
);

/// Sheets of one Sheets component whose number was left empty.
struct SheetSource {
    int offcuts = 0; // rings of it: offcuts first, then the sheets where the component shows them
    int sheets = 0;
    int count = 0;         // so many sheets are wanted, the given ones and copies in turn
    int likely = 0;        // about so many will hold parts
    bool as_drawn = false; // the sheets do not stand in the rows of sheet_grid
    double gap_x = 0;
    double gap_y = 0;
    std::vector<int> rows;
};

/// Places for the copies of sheets, so that no sheet lies on another one. rings: outlines of the
/// sheets that stay (kept of them), then those of every source. A copy goes to its place in the
/// rows of its source. When something of another source is there, or the sheets are as drawn, it
/// goes to the right of the box of all given sheets, one gap from what is there. With several
/// sources, the likely copies of each come first and stand together. A given sheet or offcut that
/// lies on one of another source goes there too. Two numbers per offcut and wanted sheet, source
/// after source: the move from the given sheet.
std::vector<double> sheet_places(
    const std::vector<std::vector<double>>& rings, int kept, const std::vector<SheetSource>& sources
);

/// The sheets for one nest when the number of some was left empty: the sheets as given, then copies
/// of the open ones in turn, enough for all parts. sheets: outline and holes as x, y; open: per
/// sheet, 1 = as many as needed; margin: still to come off at every edge; part_boxes: width,
/// height. A copy lies right of everything, gaps[sheet] from what is there, below 0 = a tenth of
/// its width.
struct SheetCopy {
    int sheet;
    double dx;
    double dy;
};

/// How many copies of the open sheets the parts need, and where they lie.
std::vector<SheetCopy> sheets_as_needed(
    const std::vector<std::vector<std::vector<double>>>& sheets,
    const std::vector<char>& open,
    const std::vector<double>& gaps,
    double margin,
    int part_count,
    const double* part_boxes,
    const int* copies,
    bool strict
);

/// Whether parts can be nested on a sheet (outline, holes) that keeps `margin` at its edge and its
/// holes, for every interface: 0 yes, 1 nothing is left of the outline, 2 a hole cannot be grown. A
/// sheet with 1 or 2 is not used: at its full size parts would lie nearer to its edge than asked
/// for.
int sheet_problem(const std::vector<std::vector<double>>& rings, double margin);

/// Moves that line unplaced parts up in a row to the right of the sheets, bottoms on the lowest
/// sheet edge. sheets_box is min x,y,z, max x,y,z of all sheets or null; part_boxes and moves hold
/// 4 and 2 numbers a part.
void overflow_row(
    const double* sheets_box,
    int count,
    const double* part_boxes,
    double* moves
);

/// Which side of the common line each of two crossing plates is cut from. The plates cover [p0, p1]
/// and [q0, q1] on that line.
enum class SlitCut {
    None = 0,
    Forward = 1,
    Backward = -1,
    Through = 2
};

/// Which of two overlapping ranges is cut by a slit, and which way; false when they lie apart.
bool slit_cuts(
    double p0,
    double p1,
    double q0,
    double q1,
    SlitCut& cut_p,
    SlitCut& cut_q
);

} // namespace on_core
