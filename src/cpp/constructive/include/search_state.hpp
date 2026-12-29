// A partial or whole layout of the constructions, and which of two is better.
#pragma once
#include "constructive.hpp"
#include <algorithm>
#include <tuple>
#include <vector>

namespace constructive::detail {

/// Value of a layout, compared from the first number to the last.
struct Score {
    bool complete = false;
    int count = 0;
    int sheets = 0;
    double area = 0;
    double difficulty = 0;
    double last_extent = 0;
    double aggregate_extent = 0;
    double envelope_area = 0;
    double envelope_perimeter = 0;
};

/// Deliberate reconstruction choices, not recovered commercial numeric weights: completeness/count
/// first, then covered area, stock count and reusable remnant.
inline bool better(const Score& a, const Score& b, bool area_first = false) {
    if (a.complete != b.complete)
        return a.complete;

    if (area_first && a.area != b.area)
        return a.area > b.area;

    if (a.count != b.count)
        return a.count > b.count;

    if (a.area != b.area)
        return a.area > b.area;

    if (a.sheets != b.sheets)
        return a.sheets < b.sheets;

    if (a.last_extent != b.last_extent)
        return a.last_extent < b.last_extent;

    if (a.aggregate_extent != b.aggregate_extent)
        return a.aggregate_extent < b.aggregate_extent;

    if (a.envelope_area != b.envelope_area)
        return a.envelope_area < b.envelope_area;

    return a.envelope_perimeter < b.envelope_perimeter;
}

/// A partial layout.
struct State {
    std::vector<Placement> placed;
    std::vector<int> used; // copies placed, per part
    /// Per part: no position found on the sheet being filled (monotone as it fills).
    std::vector<char> blocked;
    double completion = -1; // area on the sheet after a greedy completion of this state
};

inline int sheets_of(const std::vector<Placement>& placed) {
    int sheets = 0;

    for (const Placement& p : placed)
        sheets = std::max(sheets, p.sheet + 1);

    return sheets;
}

/// The same places, whatever the copy numbers and the order in which the parts were placed.
inline bool same_layout(const State& a, const State& b) {
    if (a.placed.size() != b.placed.size())
        return false;

    const auto places = [](const State& state) {
        std::vector<std::tuple<int, int, int, double, double>> out;
        out.reserve(state.placed.size());

        for (const Placement& p : state.placed)
            out.emplace_back(
                p.part,
                p.sheet,
                p.variant,
                p.x,
                p.y
            );

        std::sort(out.begin(), out.end());

        return out;
    };

    return places(a) == places(b);
}

}
