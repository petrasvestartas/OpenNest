#pragma once
// Shape-keeping outline simplification for the search stage of the NFP solver.
//
// The result ENCLOSES the input (it only ever grows), stays within `tol` of it, and keeps every
// concavity deeper than `tol` at its full width, so a notch another part can enter stays open.
// Two moves, always the cheapest first, until none fits the tolerance:
//   fill     a concave vertex whose depth below the chord of its neighbours is <= tol is removed;
//   collapse an edge between two convex vertices is replaced by the meeting point of its two
//            neighbouring edges (a curve sampled with many points becomes a few tangent edges).
// The error is accumulated per vertex, so repeated moves cannot drift further than `tol` from the
// original outline. No hull, no bounding box: the shape that is nested is still the part.

#include <algorithm>
#include <cmath>
#include <vector>

#include "Point.h"

namespace nest {
namespace outersimplify {

inline double cross(const Point& o, const Point& a, const Point& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

inline double distToLine(const Point& p, const Point& a, const Point& b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len = std::sqrt(dx * dx + dy * dy);

    if (len <= 0)
        return std::sqrt((p.x - a.x) * (p.x - a.x) + (p.y - a.y) * (p.y - a.y));

    return std::fabs(cross(a, b, p)) / len;
}

inline bool inTriangle(
    const Point& p,
    const Point& a,
    const Point& b,
    const Point& c,
    double eps
) {
    const double d1 = cross(a, b, p);
    const double d2 = cross(b, c, p);
    const double d3 = cross(c, a, p);

    return d1 > eps && d2 > eps && d3 > eps; // strictly inside a counter-clockwise triangle
}

/// Tolerance for one outline of a job: 0.5 % of its bounding-box diagonal, never more than
/// `jobCap` (> 0: a fraction of the smallest part of the job).
inline double tolerance(const std::vector<Point>& pts, double jobCap) {
    if (pts.empty())
        return 0;

    double x0 = pts[0].x;
    double x1 = x0;
    double y0 = pts[0].y;
    double y1 = y0;

    for (const Point& p : pts) {
        x0 = std::min(x0, p.x);
        x1 = std::max(x1, p.x);
        y0 = std::min(y0, p.y);
        y1 = std::max(y1, p.y);
    }

    double t = 0.005 * std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));

    if (jobCap > 0)
        t = std::min(t, jobCap);

    return t;
}

inline std::vector<Point> simplify(const std::vector<Point>& input, double tol) {
    std::vector<Point> P = input;

    if (P.size() < 5 || !(tol > 0))
        return input;

    double area = 0;

    for (size_t i = 0, j = P.size() - 1; i < P.size(); j = i++)
        area += P[j].x * P[i].y - P[i].x * P[j].y;

    const bool ccw = area > 0;

    if (!ccw)
        std::reverse(P.begin(), P.end());

    std::vector<double> err(P.size(), 0.0);
    const double eps = 1e-12 * std::fabs(area);

    for (;;) {
        const size_t n = P.size();

        if (n <= 4)
            break;

        // cheapest admissible move
        int bestKind = 0;
        size_t bestI = 0;
        double bestErr = tol;
        Point bestX;

        for (size_t i = 0; i < n; i++) {
            const size_t ip = (i + n - 1) % n;
            const size_t in = (i + 1) % n;
            const size_t inn = (i + 2) % n;
            const Point& a = P[ip];
            const Point& b = P[i];
            const Point& c = P[in];
            const Point& d = P[inn];
            const double cb = cross(a, b, c);

            if (cb <= eps) { // concave or straight: fill
                const double e = distToLine(b, a, c) + err[i];

                if (e <= bestErr) {
                    bestKind = 1;
                    bestI = i;
                    bestErr = e;
                }

                continue;
            }

            if (cross(b, c, d) <= eps)
                continue; // collapse needs two convex ends

            // meeting point of line(a, b) and line(d, c), beyond b and beyond c
            const double rx = b.x - a.x;
            const double ry = b.y - a.y;
            const double sx = c.x - d.x;
            const double sy = c.y - d.y;
            const double den = rx * sy - ry * sx;

            if (std::fabs(den) <=
                1e-14 * (std::fabs(rx) + std::fabs(ry)) * (std::fabs(sx) + std::fabs(sy)))
                continue;

            const double t = ((d.x - a.x) * sy - (d.y - a.y) * sx) / den;
            const double u = ((d.x - a.x) * ry - (d.y - a.y) * rx) / den;

            if (t <= 1.0 || u <= 1.0)
                continue;

            const Point X(a.x + t * rx, a.y + t * ry);
            const double e = distToLine(X, b, c) + std::max(err[i], err[in]);

            if (e < bestErr) {
                bestKind = 2;
                bestI = i;
                bestErr = e;
                bestX = X;
            }
        }

        if (!bestKind)
            break;

        const size_t i = bestI;
        const size_t ip = (i + n - 1) % n;
        const size_t in = (i + 1) % n;
        // the area added by the move must not swallow another vertex (keeps the outline simple)
        bool clear = true;

        if (bestKind == 1) {
            for (size_t k = 0; k < n && clear; k++)
                if (k != ip && k != i && k != in &&
                    inTriangle(
                        P[k],
                        P[ip],
                        P[in],
                        P[i],
                        eps
                    ))
                    clear = false;
        } else {
            for (size_t k = 0; k < n && clear; k++)
                if (k != i && k != in &&
                    inTriangle(
                        P[k],
                        P[i],
                        bestX,
                        P[in],
                        eps
                    ))
                    clear = false;
        }

        if (!clear) {
            // rule this move out by charging the vertex; the loop ends when nothing is admissible
            err[i] = tol * 2;
            continue;
        }

        if (bestKind == 1) {
            err[ip] = std::max(err[ip], bestErr);
            err[in] = std::max(err[in], bestErr);
            P.erase(P.begin() + i);
            err.erase(err.begin() + i);
        } else {
            P[i] = bestX;
            err[i] = bestErr;
            P.erase(P.begin() + in);
            err.erase(err.begin() + in);
        }
    }

    if (P.size() < 3)
        return input;

    if (!ccw)
        std::reverse(P.begin(), P.end());

    return P;
}

} // namespace outersimplify
} // namespace nest
