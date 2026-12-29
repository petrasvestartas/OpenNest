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
#include <utility>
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

/// The moves on one counter-clockwise outline.
class Simplifier {
public:
    Simplifier(std::vector<Point> outline, double tol, double eps)
        : P_(std::move(outline)), err_(P_.size(), 0.0), tol_(tol), eps_(eps) {
    }

    /// Removes points while a move within the tolerance is left.
    std::vector<Point> run() {
        while (P_.size() > 4) {
            const Move move = cheapest();

            if (move.kind == Move::none)
                break;

            // the area added by the move must not swallow another vertex (keeps the outline simple)
            if (isClear(move))
                apply(move);
            else // ruled out by charging the vertex; ends when nothing is admissible
                err_[move.i] = tol_ * 2;
        }

        return std::move(P_);
    }

private:
    /// A way to drop a point.
    struct Move {
        /// Drop a point of a notch, or an edge whose neighbours meet outside.
        enum Kind {
            none,
            fill,
            collapse,
        };

        Kind kind = none;
        size_t i = 0;
        double err = 0;
        Point corner; // collapse: the new corner
    };

    size_t next(size_t i) const {
        return (i + 1) % P_.size();
    }

    size_t previous(size_t i) const {
        return (i + P_.size() - 1) % P_.size();
    }

    /// The move that adds the least.
    Move cheapest() const {
        Move best;
        best.err = tol_;

        for (size_t i = 0; i < P_.size(); i++) {
            const Point& a = P_[previous(i)];
            const Point& b = P_[i];
            const Point& c = P_[next(i)];

            if (cross(a, b, c) <= eps_) { // concave or straight: fill
                const double e = distToLine(b, a, c) + err_[i];

                if (e <= best.err) {
                    best.kind = Move::fill;
                    best.i = i;
                    best.err = e;
                }

                continue;
            }

            Point X;

            if (!meeting(i, X))
                continue;

            const double e = distToLine(X, b, c) + std::max(err_[i], err_[next(i)]);

            if (e < best.err)
                best = {Move::collapse,
                    i,
                    e,
                    X};
        }

        return best;
    }

    /// Where the neighbours of the edge from vertex i to the next meet, beyond both its ends.
    /// Vertex i is convex.
    bool meeting(size_t i, Point& X) const {
        const Point& a = P_[previous(i)];
        const Point& b = P_[i];
        const Point& c = P_[next(i)];
        const Point& d = P_[next(next(i))];

        if (cross(b, c, d) <= eps_)
            return false;

        const double rx = b.x - a.x;
        const double ry = b.y - a.y;
        const double sx = c.x - d.x;
        const double sy = c.y - d.y;
        const double den = rx * sy - ry * sx;

        if (std::fabs(den) <=
            1e-14 * (std::fabs(rx) + std::fabs(ry)) * (std::fabs(sx) + std::fabs(sy)))
            return false;

        const double t = ((d.x - a.x) * sy - (d.y - a.y) * sx) / den;
        const double u = ((d.x - a.x) * ry - (d.y - a.y) * rx) / den;

        if (t <= 1.0 || u <= 1.0)
            return false;

        X = Point(a.x + t * rx, a.y + t * ry);

        return true;
    }

    /// No vertex inside the triangle that the move adds?
    bool isClear(const Move& move) const {
        const size_t in = next(move.i);
        size_t from = move.i;
        Point tip = move.corner;
        Point last = P_[in];

        if (move.kind == Move::fill) {
            from = previous(move.i);
            tip = P_[in];
            last = P_[move.i];
        }

        for (size_t k = 0; k < P_.size(); k++)
            if (k != from && k != move.i && k != in &&
                inTriangle(
                    P_[k],
                    P_[from],
                    tip,
                    last,
                    eps_
                ))
                return false;

        return true;
    }

    /// Carries out a move.
    void apply(const Move& move) {
        const size_t in = next(move.i);
        size_t gone = in;

        if (move.kind == Move::fill) {
            const size_t ip = previous(move.i);
            err_[ip] = std::max(err_[ip], move.err);
            err_[in] = std::max(err_[in], move.err);
            gone = move.i;
        } else {
            P_[move.i] = move.corner;
            err_[move.i] = move.err;
        }

        P_.erase(P_.begin() + gone);
        err_.erase(err_.begin() + gone);
    }

    std::vector<Point> P_;
    std::vector<double> err_; // how far each vertex may already lie from the given outline
    const double tol_;
    const double eps_; // cross products up to here count as straight
};

/// The outline with fewer points; it never gets smaller.
inline std::vector<Point> simplify(const std::vector<Point>& input, double tol) {
    if (input.size() < 5 || !(tol > 0))
        return input;

    std::vector<Point> P = input;
    double area = 0;

    for (size_t i = 0, j = P.size() - 1; i < P.size(); j = i++)
        area += P[j].x * P[i].y - P[i].x * P[j].y;

    const bool ccw = area > 0;

    if (!ccw)
        std::reverse(P.begin(), P.end());

    P = Simplifier(std::move(P), tol, 1e-12 * std::fabs(area)).run();

    if (!ccw)
        std::reverse(P.begin(), P.end());

    return P;
}

} // namespace outersimplify
} // namespace nest
