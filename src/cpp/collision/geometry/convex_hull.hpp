// Faithful C++ port of nest-rs geometry/convex_hull.rs (Andrew's monotone chain).
#pragma once
#include "primitives.hpp"

namespace nest_physics {

inline f32 ch_cross(const Point& a, const Point& b, const Point& c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

inline void grow_convex_hull(std::vector<Point>& h, const Point& next) {
    while (h.size() >= 2 && ch_cross(h[h.size() - 2], h[h.size() - 1], next) <= 0.0f)
        h.pop_back();

    h.push_back(next);
}

/// Filters a set of points to only those on the convex hull (CCW order).
inline std::vector<Point> convex_hull_from_points(std::vector<Point> points) {
    // sort by x coordinate (stable, matching Rust sort_by_key)
    // jagua-rs 2.0.0 (#138): monotone chain needs a strict order; sorting by x alone can miss hull
    // vertices that share an x, which makes the hull area and the diameter too small.
    const bool strict = g_geom_fixes;
    std::stable_sort(points.begin(), points.end(), [strict](const Point& a, const Point& b) {
        return a.x < b.x || (strict && a.x == b.x && a.y < b.y);
    });

    std::vector<Point> lower_hull;

    for (const Point& p : points)
        grow_convex_hull(lower_hull, p);

    std::vector<Point> upper_hull;

    for (auto it = points.rbegin(); it != points.rend(); ++it)
        grow_convex_hull(upper_hull, *it);

    upper_hull.pop_back();
    lower_hull.pop_back();
    lower_hull.insert(lower_hull.end(), upper_hull.begin(), upper_hull.end());

    return lower_hull;
}

} // namespace nest_physics
