// The choices of a solve that the geometry and the search read far below the call that makes them.
// read_options (solver/job/read_options.hpp) sets them at the start of every solve; the variables of
// the environment are listed in HOW_IT_WORKS.md.
#pragma once
#include <cstddef>

namespace nest_physics {

/// One solve runs at a time, so there is one set.
struct Options {
    /// The largest distance of a simplified outline from the given one, in model units. 0: no
    /// limit, only the tolerance by area.
    float outline_deviation = 0.0f;

    /// Angles that are tried for a part that may be turned freely.
    std::size_t angles = 16;

    /// Circles inside a part, 0 = 48. The cost of an overlap grows with their square.
    unsigned most_circles = 0;

    /// How the overlap of two parts is measured: by area or by depth (NP_PAIR_LOSS).
    bool loss_by_area = true;

    /// The budget is a number of rounds instead of seconds. The result is then the same everywhere.
    bool count_rounds = false;

    /// Attempts of a round, 0 = one per core.
    unsigned workers = 0;

    /// On a sheet that takes all parts left, the search goes on for a larger rest (NP_ALL_PASSES).
    bool all_passes = true;

    /// Slide the parts together after the search, which ends without overlap but not in contact.
    bool compact = false;

    /// ... in all directions instead of to the left and down.
    bool compact_all_ways = false;

    /// Parts go into the holes of others before the search instead of after it.
    bool holes_first = false;

    /// A part that overlaps or lies outside the sheet is taken off it (NP_DROP_INVALID).
    bool drop_invalid = true;

    /// Prints the course of the search (NP_EXPL_VERBOSE).
    bool trace_search = false;
};

inline Options g_options;

} // namespace nest_physics
