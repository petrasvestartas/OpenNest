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

/// Places every copy on `sheets` equal sheets and gives true, or leaves `copies` as they are and
/// gives false. Ends at once when the parts do not have exactly the area of the sheets. Rounded
/// corners, as the spacing makes them, count as sharp. Adds what it did to `work`.
///
/// Without a gap some part lies in every corner of the free room, with an edge along the edge
/// there.
/// The corner with the fewest such parts is next, and a corner that no part fits proves that the
/// layout so far is wrong. That leaves so few ways that 30 parts take about a second. A try that
/// takes long has begun badly: the search begins again with the parts tried in another order.
bool full_sheets(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    int sheets,
    std::vector<TidyCopy>& copies,
    const FullSheetsSettings& settings,
    double& work
);

} // namespace on_core
