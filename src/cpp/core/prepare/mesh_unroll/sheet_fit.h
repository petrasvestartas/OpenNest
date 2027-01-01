// Whether a piece fits a sheet when it is turned.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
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

/// True when the hull fits a rectangle whose first side runs along (x, y), a unit vector.
inline bool fits_along(
    const std::vector<Point2a>& hull,
    double x,
    double y,
    double small,
    double large
) {
    double low_x = std::numeric_limits<double>::max();
    double high_x = -low_x;
    double low_y = low_x;
    double high_y = -low_x;

    for (const Point2a& p : hull) {
        const double along = x * p[0] + y * p[1];
        const double across = x * p[1] - y * p[0];
        low_x = std::min(low_x, along);
        high_x = std::max(high_x, along);
        low_y = std::min(low_y, across);
        high_y = std::max(high_y, across);
    }

    const double wide = high_x - low_x;
    const double deep = high_y - low_y;

    return std::min(wide, deep) <= small && std::max(wide, deep) <= large;
}

/// True when a sheet limits the pieces.
inline bool is_sheet(double width, double height) {
    return width > 0 || height > 0;
}

/// True when the hull fits the sheet: tried with every side of the hull along the sheet, then at
/// every degree. A width or height of 0 is no limit.
inline bool fits_sheet(
    const std::vector<Point2a>& hull,
    double width,
    double height,
    double slack
) {
    const double NONE = std::numeric_limits<double>::infinity();
    const double w = (width > 0 ? width : NONE) + slack;
    const double h = (height > 0 ? height : NONE) + slack;
    const double small = std::min(w, h);
    const double large = std::max(w, h);

    for (size_t k = 0; k < hull.size(); k++) {
        const Point2a& p = hull[k];
        const Point2a& q = hull[(k + 1) % hull.size()];
        const double size = std::hypot(q[0] - p[0], q[1] - p[1]);

        if (fits_along(
                hull, (q[0] - p[0]) / size, (q[1] - p[1]) / size,
                small,
                large
            ))
            return true;
    }

    for (int degree = 0; degree < 90; degree++) {
        const double angle = degree * std::acos(-1.0) / 180;

        if (fits_along(
                hull,
                std::cos(angle),
                std::sin(angle),
                small,
                large
            ))
            return true;
    }

    return false;
}

} // namespace on_core::mesh_unrolling
