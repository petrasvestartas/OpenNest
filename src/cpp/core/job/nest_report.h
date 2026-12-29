#pragma once
#include <string>
#include <vector>

// Numbers about a finished nesting: how full the sheets are, what lies where, what is left to cut.
namespace on_core {

using PartRings =
    std::vector<std::vector<double>>; // outlines and holes, x,y after each other, closed implicitly

/// What lies on one sheet.
struct SheetReport {
    double width = 0; // bounding box of the sheet
    double height = 0;
    double area = 0; // material only: holes do not count
    double part_area = 0;
    double free_x = 0; // largest empty rectangle parallel to the axes
    double free_y = 0;
    double free_width = 0;
    double free_height = 0;
    double cut_length = 0;
    int parts = 0;
    int starts = 0;
};

/// Area inside an odd number of rings.
double material_area(const PartRings& rings);

/// The sheet every ring belongs to: outlines that lie in no other ring make a sheet, the rings in
/// them are its holes.
std::vector<int> sheets_of_rings(const PartRings& rings);

/// The largest rectangle parallel to the axes inside the sheet and outside the parts; holes of
/// parts are free. It never reaches into a part, and it is close to the largest: exact when all
/// edges are parallel to the axes and there are few, otherwise found on a grid of 1/256 of the
/// sheet and then moved out to the edges around it.
void free_rectangle(
    const PartRings& sheet, const std::vector<const PartRings*>& parts, SheetReport& out
);

/// What is left of a sheet to be kept: one straight cut across it from edge to edge, parallel to an
/// axis, `gap` behind the last part, on the side that leaves the largest piece. Holes of the sheet
/// count as parts, so the rest is one outline without holes. Empty when no part lies on the sheet,
/// or when the rest is narrower than `smallest`: 0 = a tenth of the short side of the sheet. x,y
/// after each other, closed implicitly, counter-clockwise.
std::vector<double> sheet_rest(
    const PartRings& sheet,
    const std::vector<const PartRings*>& parts,
    double smallest,
    double gap
);

/// The sheet around the middle of the box around some lines, or -1.
int sheet_around(const std::vector<PartRings>& sheets, const PartRings& lines);

/// What the tables need to know about the parts: every copy has a group, every group a name.
struct ReportText {
    std::vector<SheetReport> sheets;
    std::vector<int> groups; // per copy; sheet -1 = left out
    std::vector<int> on_sheet;
    std::vector<std::string> names; // per group
    int first_sheet = 0;            // number of the first sheet
};

/// Sums up the sheets that hold parts.
SheetReport report_total(const std::vector<SheetReport>& sheets);

/// The report to read, one fact per line.
std::string report_lines(const ReportText& report, bool parts);

/// The report as a table of sheets, an empty line and a table of parts.
std::string report_csv(const ReportText& report);

} // namespace on_core
