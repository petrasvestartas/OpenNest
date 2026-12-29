#pragma once
#include "constructive.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>
#include <vector>

namespace constructive::detail {
/// Squeaky-wheel feedback (Joslin & Clements 1999): a part that earlier constructions left unplaced
/// moves forward in the order, in proportion to how often that happened.
inline void boost_rank(
    std::vector<double>& rank, const std::vector<double>& blame, double strength
) {
    if (rank.empty() || blame.size() != rank.size() || !(strength > 0))
        return;

    const double top = *std::max_element(rank.begin(), rank.end());

    for (std::size_t p = 0; p < rank.size(); ++p)
        rank[p] += strength * blame[p] * top;
}

/// Ruin and recreate on identical stock: new labels 0..keep-1 for the densest sheets in order of
/// decreasing fill, -1 for the `destroy` emptiest ones. Ties keep the earlier sheet.
inline std::vector<int> keep_densest(const std::vector<double>& fill, int destroy) {
    std::vector<int> order(fill.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return fill[a] > fill[b];
    });
    const int keep = static_cast<int>(fill.size()) -
                     std::max(0, std::min(destroy, static_cast<int>(fill.size())));
    std::vector<int> label(fill.size(), -1);

    for (int i = 0; i < keep; ++i)
        label[order[i]] = i;

    return label;
}
}
