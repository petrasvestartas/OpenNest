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

/// The size of a hull along (x, y), a unit vector.
inline double extent_along(const std::vector<Point2a>& hull, double x, double y) {
    double low = std::numeric_limits<double>::max();
    double high = -low;

    for (const Point2a& p : hull) {
        low = std::min(low, x * p[0] + y * p[1]);
        high = std::max(high, x * p[0] + y * p[1]);
    }

    return high - low;
}

/// True when the hull fits a rectangle whose first side runs along (x, y), a unit vector.
inline bool fits_along(
    const std::vector<Point2a>& hull,
    double x,
    double y,
    double small,
    double large
) {
    const double wide = extent_along(hull, x, y);
    const double deep = extent_along(hull, -y, x);

    return std::min(wide, deep) <= small && std::max(wide, deep) <= large;
}

/// The area of the rectangle around a hull with a side along p - q, a side of the hull.
inline double rectangle_along(
    const std::vector<Point2a>& hull, const Point2a& p, const Point2a& q
) {
    const double size = std::hypot(q[0] - p[0], q[1] - p[1]);
    double low = 0;
    double high = 0;
    double deep = 0;

    for (const Point2a& r : hull) {
        const double along = ((q[0] - p[0]) * (r[0] - p[0]) + (q[1] - p[1]) * (r[1] - p[1])) / size;
        low = std::min(low, along);
        high = std::max(high, along);
        deep = std::max(deep, turn(p, q, r) / size);
    }

    return (high - low) * deep;
}

/// The area of the smallest rectangle around a hull; one of its sides lies along the hull.
inline double smallest_rectangle(const std::vector<Point2a>& hull) {
    double smallest = std::numeric_limits<double>::max();

    for (size_t k = 0; k < hull.size(); k++)
        smallest = std::min(smallest, rectangle_along(hull, hull[k], hull[(k + 1) % hull.size()]));

    return smallest;
}

/// The direction of a side of the smallest rectangle around a hull.
inline double angle_of_rectangle(const std::vector<Point2a>& hull) {
    double smallest = std::numeric_limits<double>::max();
    double angle = 0;

    for (size_t k = 0; k < hull.size(); k++) {
        const Point2a& p = hull[k];
        const Point2a& q = hull[(k + 1) % hull.size()];
        const double area = rectangle_along(hull, p, q);

        if (area < smallest) {
            smallest = area;
            angle = std::atan2(q[1] - p[1], q[0] - p[0]);
        }
    }

    return angle;
}

/// True when a sheet limits the pieces.
inline bool is_sheet(double width, double height) {
    return width > 0 || height > 0;
}

/// The direction in which a hull fits the sheet along one of its sides; false when it has none. A
/// width or height of 0 is no limit.
inline bool fits_along_side(
    const std::vector<Point2a>& hull,
    double width,
    double height,
    double slack,
    double& angle
) {
    const double NONE = std::numeric_limits<double>::infinity();
    const double w = (width > 0 ? width : NONE) + slack;
    const double h = (height > 0 ? height : NONE) + slack;

    for (size_t k = 0; k < hull.size(); k++) {
        const Point2a& p = hull[k];
        const Point2a& q = hull[(k + 1) % hull.size()];
        const double size = std::hypot(q[0] - p[0], q[1] - p[1]);

        if (fits_along(
                hull, (q[0] - p[0]) / size, (q[1] - p[1]) / size,
                std::min(w, h),
                std::max(w, h)
            )) {
            angle = std::atan2(q[1] - p[1], q[0] - p[0]);
            return true;
        }
    }

    return false;
}

/// True when the hull fits the sheet: tried with every side of the hull along the sheet, then at
/// every degree. A width or height of 0 is no limit.
inline bool fits_sheet(
    const std::vector<Point2a>& hull,
    double width,
    double height,
    double slack
) {
    double angle = 0;

    if (fits_along_side(
            hull,
            width,
            height,
            slack,
            angle
        ))
        return true;

    const double NONE = std::numeric_limits<double>::infinity();
    const double w = (width > 0 ? width : NONE) + slack;
    const double h = (height > 0 ? height : NONE) + slack;

    for (int degree = 0; degree < 90; degree++) {
        angle = degree * std::acos(-1.0) / 180;

        if (fits_along(
                hull,
                std::cos(angle),
                std::sin(angle),
                std::min(w, h),
                std::max(w, h)
            ))
            return true;
    }

    return false;
}

} // namespace on_core::mesh_unrolling
