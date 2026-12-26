#pragma once
#include <functional>
#include <vector>

#include "tidy_layout.h"

// Which parts share a sheet, as a search of its own, for jobs in which a sheet holds only a few parts.
// Own code. Ideas: one bin fewer as the goal with a list of items left out, ruin and recreate: Gardeyn and Wauters 2025,
// https://arxiv.org/abs/2508.19306 (rectangles). Angles from matched edges: Martinez-Sykora et al. 2017,
// https://eprints.whiterose.ac.uk/139290/1/BCP-EJOR.pdf.
namespace on_core {

// Another way to fill an empty sheet from the same pool; the same seed gives the same copies. It adds what it did to `work`.
using SheetFill = std::function<std::vector<TidyCopy>(const std::vector<int>& pool, int seed, double& work)>;

struct GroupSearchSettings {
    double work = 0;         // limit of the geometry work, about the number of edge pairs looked at; 0 = 2e9, or none with `seconds`
    double seconds = 0;      // > 0: also ends after this time
    int seed = 1;
    int beam = 24;           // layouts of a sheet kept side by side while it is filled
    SheetFill other;         // asked beside the filler below; the one that places more area is taken
    std::function<bool()> stopped;
};

// Fills one sheet with parts of `pool` (group of every copy that waits). Every part lies with an edge against the edge of
// the sheet or of a part placed before, so its angle comes from its neighbour. The copies placed, largest area first found.
std::vector<TidyCopy> fill_by_edges(const std::vector<TidyGroup>& groups, const TidySheet& sheet, const std::vector<int>& pool,
                                    const GroupSearchSettings& settings);

// Looks for the same parts on fewer sheets. `sheets` are equal and `copies` is a valid layout on them. One sheet fewer is
// fixed; the parts that find no place wait. One to three sheets, poor ones more often, are emptied and filled again from
// all that waits, and the layout with the least waiting area is followed. When nothing waits, one more sheet goes.
// Copies without a sheet (sheet < 0) wait from the start; then no sheet goes before all of them have a place.
// When no further sheet can be saved, the parts that waited last go on one narrow strip of the last sheet.
// `copies` changes only when fewer are left out, sheets are saved or the rest of the last sheet gets larger. Nothing happens when the area of the parts needs all
// sheets in use, or when copies are mirrored. Meant for sheets of at most a dozen parts.
struct GroupSearchReport { int before = 0, after = 0, left_before = 0, left_after = 0, rounds = 0; double work = 0; bool larger_rest = false; };   // sheets; copies left out
GroupSearchReport sheet_groups(const std::vector<TidyGroup>& groups, const TidySheet& sheet, std::vector<TidyCopy>& copies,
                               const GroupSearchSettings& settings);

} // namespace on_core
