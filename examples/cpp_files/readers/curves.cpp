#include "curves.hpp"

#include <algorithm>

namespace {

// Enough for any drawing. The limit only ends the work when a file or a tolerance makes no sense.
int point_count(double wanted, int fewest) {
    return (int)std::clamp(std::ceil(wanted), (double)fewest, 100000.0);
}

} // namespace

Ring ellipse_points(
    Point centre,
    Point u,
    Point v,
    double start,
    double sweep,
    double tolerance
) {
    // The chord of a circle with radius r over the angle t is r * (1 - cos(t / 2)) away from it.
    const double radius = std::hypot(std::hypot(u.x, u.y), std::hypot(v.x, v.y));
    const double step = 2 * std::acos(std::max(0.0, 1 - tolerance / std::max(radius, tolerance)));
    const int count = point_count(std::abs(sweep) / step, 4);

    Ring points;

    for (int i = 0; i <= count; ++i) {
        const double t = start + sweep * i / count;
        points.push_back(
            {centre.x + std::cos(t) * u.x + std::sin(t) * v.x,
                centre.y + std::cos(t) * u.y + std::sin(t) * v.y}
        );
    }

    return points;
}

Ring bezier_points(
    Point a,
    Point b,
    Point c,
    Point d,
    double tolerance
) {
    // A chord over the parameter step h is at most h^2 / 8 times the largest second derivative
    // away.
    const double bend = 6 * std::max(
                                std::hypot(a.x - 2 * b.x + c.x, a.y - 2 * b.y + c.y),
                                std::hypot(b.x - 2 * c.x + d.x, b.y - 2 * c.y + d.y)
                            );
    const int count = point_count(std::sqrt(bend / (8 * tolerance)), 2);

    Ring points;

    for (int i = 0; i <= count; ++i) {
        const double t = (double)i / count;
        const double s = 1 - t;
        const double wa = s * s * s;
        const double wb = 3 * s * s * t;
        const double wc = 3 * s * t * t;
        const double wd = t * t * t;
        points.push_back(
            {wa * a.x + wb * b.x + wc * c.x + wd * d.x, wa * a.y + wb * b.y + wc * c.y + wd * d.y}
        );
    }

    return points;
}
