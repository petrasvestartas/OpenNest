// Whether a piece fits a sheet when it is turned.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "face_graph.h"

namespace on_core::mesh_unrolling {

/// Convex hull, counter-clockwise, without points on its sides.
inline std::vector<Point2a> hull_of(std::vector<Point2a> points) {
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());

    if (points.size() < 3)
        return points;

    std::vector<Point2a> hull;

    for (int pass = 0; pass < 2; pass++) {
        const size_t start = hull.size();

        for (const Point2a& p : points) {
            while (hull.size() >= start + 2 && turn(hull[hull.size() - 2], hull.back(), p) <= 0)
                hull.pop_back();

            hull.push_back(p);
        }

        hull.pop_back();
        std::reverse(points.begin(), points.end());
    }

    return hull;
}

/// True when the hull fits a rectangle with one of its sides along the rectangle.
inline bool fits_sheet(
    const std::vector<Point2a>& hull,
    double width,
    double height,
    double slack
) {
    const double small = std::min(width, height) + slack;
    const double large = std::max(width, height) + slack;

    for (size_t k = 0; k < hull.size(); k++) {
        const Point2a& p = hull[k];
        const Point2a& q = hull[(k + 1) % hull.size()];
        const double size = std::hypot(q[0] - p[0], q[1] - p[1]);
        const double x = (q[0] - p[0]) / size;
        const double y = (q[1] - p[1]) / size;
        double low = 0;
        double high = 0;
        double deep = 0;

        for (const Point2a& r : hull) {
            const double along = x * (r[0] - p[0]) + y * (r[1] - p[1]);
            low = std::min(low, along);
            high = std::max(high, along);
            deep = std::max(deep, x * (r[1] - p[1]) - y * (r[0] - p[0]));
        }

        if (std::min(high - low, deep) <= small && std::max(high - low, deep) <= large)
            return true;
    }

    return false;
}

} // namespace on_core::mesh_unrolling
