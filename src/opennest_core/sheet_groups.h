#pragma once
#include <functional>
#include <vector>

#include "tidy_layout.h"

// Which parts share a sheet, as a search of its own, for jobs in which a sheet holds only a few parts.
namespace on_core {

struct GroupSearchSettings {
    double work = 0;         // limit of the geometry work, about the number of edge pairs looked at; 0 = 2e9
    double seconds = 0;      // > 0: also ends after this time
    int seed = 1;
    int beam = 24;           // layouts of a sheet kept side by side while it is filled
    std::function<bool()> stopped;
};

// Fills one sheet with parts of `pool` (group of every copy that waits). Every part lies with an edge against the edge of
// the sheet or of a part placed before, so its angle comes from its neighbour. The copies placed, largest area first found.
std::vector<TidyCopy> fill_by_edges(const std::vector<TidyGroup>& groups, const TidySheet& sheet, const std::vector<int>& pool,
                                    const GroupSearchSettings& settings);

} // namespace on_core
