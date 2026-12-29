#pragma once
#include <functional>
#include <vector>

#include "tidy_layout.h"

// Which parts share a sheet, as a search of its own, for jobs in which a sheet holds only a few
// parts.
// Own code. Ideas: one bin fewer as the goal with a list of items left out, ruin and recreate:
// Gardeyn and Wauters 2025, https://arxiv.org/abs/2508.19306 (rectangles). Angles from matched
// edges: Martinez-Sykora et al. 2017, https://eprints.whiterose.ac.uk/139290/1/BCP-EJOR.pdf.
namespace on_core {

// Another way to fill an empty sheet from the same pool; the same seed gives the same copies.
// seconds > 0: it ends after that time. It adds what it did to `work`.
using SheetFill = std::function<std::vector<TidyCopy>(
    const std::vector<int>& pool,
    int seed,
    double seconds,
    double& work
)>;

constexpr double GROUP_WORK =
    6e9; // up to WORK_PARTS parts; with more it grows with them, at most to twice as much
constexpr double WORK_PARTS = 60;
// of the area of the fewest sheets: parts that fill more of it leave no gaps, only rounded corners
constexpr double NO_WASTE = 0.98;
constexpr double SOLVER_SHARE = 0.25; // of a time limit, for the solve before the search
// Below this time limit, in seconds, the solve gets all of it: a quarter is then too short for a
// good start, and the search does not make up for it. Measured on 5 jobs with 1, 2, 4, 6 and 10
// seconds.
constexpr double WHOLE_SOLVE = 5;

inline double solver_seconds(double limit) {
    if (limit < WHOLE_SOLVE)
        return limit;

    return SOLVER_SHARE * limit;
}

/// Settings of the search over the groups of parts per sheet.
struct GroupSearchSettings {
    /// The end of the search: geometry work, about the number of edge pairs looked at; 0 = by
    /// GROUP_WORK.
    double work = 0;

    /// > 0: the end by the clock, when that comes first; only then the computer decides about the
    /// layout.
    double seconds = 0;
    /// No search at the fewest sheets by area, where only the rest could get larger.
    bool only_fewer = false;

    /// So many there are, when copies wait and some are empty; 0 = only those that hold something.
    int sheets = 0;
    int seed = 1;
    SheetFill other; // asked beside the filler below; the one that places more area is taken
    std::function<bool()> stopped;
};

/// What the search over the groups has reached.
struct GroupSearchReport {
    int before = 0; // sheets; copies left out
    int after = 0;
    int left_before = 0;
    int left_after = 0;
    int rounds = 0;
    double work = 0;
    bool larger_rest = false;
    bool clock_ended = false; // `seconds` ended the search before its work did; not after a stop
};

/// Looks for a layout on fewer sheets by choosing which parts share a sheet.
GroupSearchReport sheet_groups(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    std::vector<TidyCopy>& copies,
    const GroupSearchSettings& settings
);

} // namespace on_core
