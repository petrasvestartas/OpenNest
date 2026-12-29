#pragma once
#include <functional>
#include <vector>

#include "tidy_layout.h"

// Parts that fill their sheets without a gap, such as the pieces of a sheet that was cut up.
namespace on_core {

/// Settings of the search for full sheets.
struct FullSheetsSettings {
    int seed = 1;
    double work = 2e9;  // the end of the search, about the number of edge pairs looked at
    double seconds = 0; // > 0: the end by the clock, when that comes first
    std::function<bool()> stopped;
};

/// Places every copy on `sheets` equal sheets, or leaves `copies` as they are and gives false. Only
/// for parts with exactly the area of the sheets; adds what it did to `work`.
///
/// The corner of the free room that the fewest parts fit is filled next; a corner that none fits
/// proves the layout so far wrong.
bool full_sheets(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    int sheets,
    std::vector<TidyCopy>& copies,
    const FullSheetsSettings& settings,
    double& work
);

} // namespace on_core
