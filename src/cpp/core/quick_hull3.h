#pragma once
#include <array>
#include <vector>

namespace on_core {

struct Hull3 {
    std::vector<int> points;               // indices of the hull points, highest first
    std::vector<std::array<int, 3>> faces; // triangles, counter-clockwise seen from outside
};

/// Convex hull of n points (interleaved x,y,z). Returns false when the points span no volume.
///
/// The order of the faces decides which box oriented_box picks for symmetric solids, so this
/// follows
/// MIConvexHull step by step instead of using a simpler hull.
bool quick_hull3(
    int n,
    const double* xyz,
    double tolerance,
    Hull3& out
);

} // namespace on_core
