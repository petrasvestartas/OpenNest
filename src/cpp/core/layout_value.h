#pragma once
#include <algorithm>
#include <cmath>

// How two layouts are compared, in the core and in the engine.
namespace on_core {

/// What a layout is worth: copies without a sheet, area of the sheets in use, and the largest rest
/// that one straight cut across a used sheet leaves.
struct LayoutValue {
    int left = 0;
    double area = 0;
    double rest = 0;
};

/// The one comparison of two layouts of a batch: more parts placed, then less sheet area, then the
/// larger rest. False when they are equal, so that the earlier layout stays.
inline bool better(const LayoutValue& a, const LayoutValue& b) {
    const double same = 1e-6 * std::max(a.area, b.area); // below the grid of the engines

    if (a.left != b.left)
        return a.left < b.left;

    if (std::fabs(a.area - b.area) > same)
        return a.area < b.area;

    return a.rest > b.rest + same;
}

} // namespace on_core
