// Fewer points for an outline, always to the safe side.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "grid_outlines.hpp"

namespace constructive {

/// The Minkowski difference of two convex polygons.
inline Path64 convex_difference(const Path64& a, const Path64& original_b) {
    Path64 b = original_b;

    for (Clipper2Lib::Point64& p : b) {
        p.x = -p.x;
        p.y = -p.y;
    }

    auto lowest = [](const Path64& p) {
        return static_cast<size_t>(
            std::min_element(
                p.begin(), p.end(),
                [](Clipper2Lib::Point64 x, Clipper2Lib::Point64 y) {
                    return std::tie(x.y, x.x) < std::tie(y.y, y.x);
                }
            ) -
            p.begin()
        );
    };
    size_t ai = lowest(a);
    size_t bi = lowest(b);
    size_t i = 0;
    size_t j = 0;
    Path64 out;
    out.reserve(a.size() + b.size());
    Point64 current(a[ai].x + b[bi].x, a[ai].y + b[bi].y);

    while (i < a.size() || j < b.size()) {
        out.push_back(current);
        Point64 ea = a[(ai + i + 1) % a.size()] - a[(ai + i) % a.size()];
        Point64 eb = b[(bi + j + 1) % b.size()] - b[(bi + j) % b.size()];
        int sign = orient({0, 0}, ea, eb);
        bool advance_a = i < a.size() && (j == b.size() || sign >= 0);
        bool advance_b = j < b.size() && (i == a.size() || sign <= 0);

        if (advance_a) {
            current.x += ea.x;
            current.y += ea.y;
            ++i;
        }

        if (advance_b) {
            current.x += eb.x;
            current.y += eb.y;
            ++j;
        }
    }

    return out;
}

/// The chain of a ring from one kept vertex to the next: a run of equal turns.
struct Chain {
    const Path64& ring;
    size_t first;
    size_t edges;

    const Point64& point(size_t j) const {
        return ring[(first + j) % ring.size()];
    }
};

/// The corner where two edges of a convex chain meet when the edges between them are cut off, at
/// least one.
class CutCorner {
public:
    CutCorner(const Chain& chain, size_t from, size_t to)
        : chain_(chain),
          from_(from),
          to_(to),
          a0_(chain.point(from)),
          a1_(chain.point(from + 1)),
          b0_(chain.point(to)),
          b1_(chain.point(to + 1)),
          d1x_(static_cast<L>(a1_.x - a0_.x)),
          d1y_(static_cast<L>(a1_.y - a0_.y)),
          d2x_(static_cast<L>(b1_.x - b0_.x)),
          d2y_(static_cast<L>(b1_.y - b0_.y)),
          l1_(std::sqrt(d1x_ * d1x_ + d1y_ * d1y_)),
          l2_(std::sqrt(d2x_ * d2x_ + d2y_ * d2y_)) {
    }

    /// Nothing when they do not meet, or further than `tolerance` from what is cut off.
    std::optional<Point64> find(double tolerance) {
        if (!meet())
            return std::nullopt;

        const std::optional<L> distance2 = distance2_to_ring();

        if (!distance2 || *distance2 > static_cast<L>(tolerance) * tolerance)
            return std::nullopt;

        return rounded();
    }

private:
    using L = long double;

    /// Where the lines of both edges meet, if it is after the first and before the second.
    bool meet() {
        const L cross = d1x_ * d2y_ - d1y_ * d2x_;
        const L dot = d1x_ * d2x_ + d1y_ * d2y_;

        if (!(cross > 0) || !(l1_ > 0) || !(l2_ > 0))
            return false;

        if (dot < 0 && cross < 0.5L * l1_ * l2_)
            return false; // the two edges turn by more than 150 degrees

        const L wx = static_cast<L>(b0_.x - a1_.x);
        const L wy = static_cast<L>(b0_.y - a1_.y);
        const L lambda = (wx * d2y_ - wy * d2x_) / cross;
        const L mu = (d1x_ * wy - d1y_ * wx) / cross;

        if (lambda < 0 || mu < 0)
            return false;

        qx_ = a1_.x + lambda * d1x_;
        qy_ = a1_.y + lambda * d1y_;

        return true;
    }

    /// The new corner is the point of the result that lies farthest from the ring. Nothing when an
    /// edge that is cut off does not point between the two kept edges.
    std::optional<L> distance2_to_ring() const {
        L nearest = std::numeric_limits<L>::infinity();

        for (size_t j = from_ + 1; j < to_; ++j) {
            const Point64 u = chain_.point(j);
            const Point64 v = chain_.point(j + 1);
            const L ex = static_cast<L>(v.x - u.x);
            const L ey = static_cast<L>(v.y - u.y);

            if (!(d1x_ * ey - d1y_ * ex > 0) || !(ex * d2y_ - ey * d2x_ > 0))
                return std::nullopt;

            const L length2 = ex * ex + ey * ey;
            L t = 0;

            if (length2 > 0)
                t = ((qx_ - u.x) * ex + (qy_ - u.y) * ey) / length2;

            t = std::min<L>(1, std::max<L>(0, t));
            const L dx = qx_ - (u.x + t * ex);
            const L dy = qy_ - (u.y + t * ey);
            nearest = std::min(nearest, dx * dx + dy * dy);
        }

        return nearest;
    }

    /// Rounding must not move the corner into the material. The nearest grid point that is not
    /// inside either kept edge keeps a straight edge exactly where it is.
    Point64 rounded() const {
        const I rx = static_cast<I>(std::llround(qx_));
        const I ry = static_cast<I>(std::llround(qy_));
        L closest = std::numeric_limits<L>::infinity();
        Point64 result;

        for (I dy = -1; dy <= 1; ++dy)
            for (I dx = -1; dx <= 1; ++dx) {
                const Point64 grid(rx + dx, ry + dy);

                if (orient(a0_, a1_, grid) > 0 || orient(b0_, b1_, grid) > 0)
                    continue;

                const L ex = grid.x - qx_;
                const L ey = grid.y - qy_;
                const L d = ex * ex + ey * ey;

                if (d < closest) {
                    closest = d;
                    result = grid;
                }
            }

        if (closest < std::numeric_limits<L>::infinity())
            return result;

        // Otherwise one and a half grid units outward from both kept edges.
        const L bx = d1y_ / l1_ + d2y_ / l2_;
        const L by = -d1x_ / l1_ - d2x_ / l2_;
        const L b2 = bx * bx + by * by;

        return Point64(
            static_cast<I>(std::llround(qx_ + 3 * bx / b2)),
            static_cast<I>(std::llround(qy_ + 3 * by / b2))
        );
    }

    const Chain& chain_;
    const size_t from_;
    const size_t to_;
    const Point64 a0_; // the first kept edge
    const Point64 a1_;
    const Point64 b0_; // the second
    const Point64 b1_;
    const L d1x_;
    const L d1y_;
    const L d2x_;
    const L d2y_;
    const L l1_;
    const L l2_;
    L qx_ = 0;
    L qy_ = 0;
};

/// Every chord between two vertices of a concave run lies outside the material.
inline void add_concave_run(const Chain& chain, double tolerance, Path64& out) {
    Path64 points;

    for (size_t j = 0; j <= chain.edges; ++j)
        points.push_back(chain.point(j));

    const Path64 simple = RamerDouglasPeucker(points, tolerance);

    for (size_t j = 1; j + 1 < simple.size(); ++j)
        out.push_back(simple[j]);
}

/// Galloping search for the farthest edge that can be joined to edge `from`. Returns its number.
inline size_t farthest_edge(
    const Chain& chain,
    size_t from,
    double tolerance,
    Point64& joint
) {
    size_t best = from + 1;
    joint = chain.point(best);

    for (size_t step = 1;; step *= 2) {
        const size_t m = std::min(chain.edges - 1, from + 1 + step);

        if (m > best) {
            const std::optional<Point64> corner = CutCorner(chain, from, m).find(tolerance);

            if (corner) {
                best = m;
                joint = *corner;

                if (m == chain.edges - 1)
                    return best;

                continue;
            }
        }

        size_t high = m; // `best` can be joined, `high` cannot (or equals `best`)

        while (high > best + 1) {
            const size_t middle = (best + high) / 2;
            const std::optional<Point64> corner = CutCorner(chain, from, middle).find(tolerance);

            if (corner) {
                best = middle;
                joint = *corner;
            } else
                high = middle;
        }

        return best;
    }
}

/// An edge is kept and joined to the farthest later edge whose line meets it within the tolerance
/// of the vertices that are cut off.
inline void add_convex_run(const Chain& chain, double tolerance, Path64& out) {
    size_t edge = 0;

    while (edge + 1 < chain.edges) {
        Point64 joint;
        edge = farthest_edge(
            chain,
            edge,
            tolerance,
            joint
        );
        out.push_back(joint);
    }
}

/// The first and the last vertex of every run of equal turns, at least two. `turns`: +1 convex, -1
/// concave.
inline std::vector<size_t> ends_of_runs(const std::vector<int>& turns) {
    const size_t n = turns.size();
    std::vector<size_t> out;

    for (size_t i = 0; i < n; ++i)
        if (turns[i] == 0 || turns[i] != turns[(i + n - 1) % n] || turns[i] != turns[(i + 1) % n])
            out.push_back(i);

    if (out.empty())
        out.push_back(0);

    if (out.size() == 1)
        out.push_back((out.front() + n / 2) % n);

    std::sort(out.begin(), out.end());

    return out;
}

/// The ring with fewer points: it contains the given one and leaves it by at most `tolerance`.
/// Nothing is grown, so notches stay open and straight contacts exact. Empty when there is little
/// to gain; the caller checks that it contains the ring.
inline Path64 simplify_outward(const Path64& ring, double tolerance) {
    const size_t n = ring.size();

    if (n < 8 || !(tolerance > 0))
        return {};

    std::vector<int> turns(n);

    for (size_t i = 0; i < n; ++i)
        turns[i] = orient(ring[(i + n - 1) % n], ring[i], ring[(i + 1) % n]);

    const std::vector<size_t> kept = ends_of_runs(turns);
    Path64 out;

    for (size_t k = 0; k < kept.size(); ++k) {
        const size_t next = kept[(k + 1) % kept.size()];
        const Chain chain{ring, kept[k], (next + n - kept[k]) % n};
        out.push_back(chain.point(0));

        if (chain.edges < 2)
            continue;

        if (turns[(chain.first + 1) % n] < 0)
            add_concave_run(chain, tolerance, out);
        else
            add_convex_run(chain, tolerance, out);
    }

    out.erase(std::unique(out.begin(), out.end()), out.end());

    while (out.size() > 1 && out.front() == out.back())
        out.pop_back();

    return out;
}

/// A ring of the free area of a sheet (free ground on its left) with fewer points and never more
/// ground: first chords past points that lie on the far side of them, within `tolerance`, then the
/// stretches that bulge into the sheet as simplify_outward does it. The first step also takes out
/// the points that lie a grid unit off an edge where keep-out pieces meet.
inline Path64 simplify_inward(const Path64& ring, double tolerance) {
    const size_t n = ring.size();
    const size_t start = static_cast<size_t>(
        std::min_element(
            ring.begin(), ring.end(),
            [](Clipper2Lib::Point64 a, Clipper2Lib::Point64 b) {
                return std::tie(a.x, a.y) < std::tie(b.x, b.y);
            }
        ) -
        ring.begin()
    );
    const auto point = [&](size_t i) {
        return ring[(start + i) % n];
    };
    Path64 out;

    for (size_t a = 0, next; a < n; a = next) {
        out.push_back(point(a));
        next = a + 1;

        for (size_t b = a + 2; b <= n; ++b) {
            const Point64 p = point(a);
            const Point64 q = point(b);
            const double length =
                std::hypot(static_cast<double>(q.x - p.x), static_cast<double>(q.y - p.y));
            bool flat = true;
            bool behind = true;

            for (size_t i = a + 1; i < b && flat; ++i) {
                const double side = CrossProduct(p, q, point(i));
                flat = std::abs(side) <= tolerance * length;
                behind = behind && orient(p, q, point(i)) <= 0;
            }

            if (!flat)
                break;

            if (behind)
                next = b;
        }
    }

    std::reverse(out.begin(), out.end());
    Path64 smooth = simplify_outward(out, tolerance);

    if (smooth.size() >= 3 && smooth.size() < out.size())
        out = std::move(smooth);

    std::reverse(out.begin(), out.end());

    return out;
}

/// The points where a curve just goes on: it turns by less than a fifth of a radian and is not at
/// its lowest, highest, leftmost or rightmost point.
inline void smooth_points(const Path64& ring, std::vector<std::pair<I, I>>& out) {
    for (size_t i = 0, n = ring.size(); i < n; ++i) {
        const Point64 b = ring[i];
        const Point64 u = b - ring[(i + n - 1) % n];
        const Point64 v = ring[(i + 1) % n] - b;
        const bool onward =
            u.x && u.y && v.x && v.y && (u.x > 0) == (v.x > 0) && (u.y > 0) == (v.y > 0);

        if (onward && std::abs(CrossProduct(u, v)) < 0.2 * DotProduct(u, v))
            out.emplace_back(b.x, b.y);
    }
}

/// An outline with fewer points around `ring`: its simplified form, grown until the ring is inside.
/// Empty when it gains nothing.
inline Paths64 inflated_outline(const Path64& ring, double tolerance) {
    const std::size_t split = ring.size() / 2;
    Path64 simple(ring.begin(), ring.begin() + split + 1);
    Path64 rest(ring.begin() + split, ring.end());
    rest.push_back(ring.front());
    simple = RamerDouglasPeucker(simple, tolerance);
    rest = RamerDouglasPeucker(rest, tolerance);
    simple.pop_back();
    rest.pop_back();
    simple.insert(simple.end(), rest.begin(), rest.end());

    // Inflation has no speed benefit for already simple outlines and would unnecessarily discard
    // exact rectangle/triangle contacts.
    if (simple.size() < 3 || simple.size() + 2 >= ring.size())
        return {};

    Paths64 expanded = InflatePaths(
        Paths64{simple},
        tolerance + 2,
        JoinType::Miter,
        EndType::Polygon
    );

    if (has_area(Difference(Paths64{ring}, expanded, FillRule::NonZero)))
        return {};

    return expanded;
}

/// The one-sided outline, see simplify_outward. Empty when it gains nothing.
inline Paths64 outward_outline(const Path64& ring, double tolerance, size_t most_points) {
    const Path64 outer = simplify_outward(ring, tolerance);

    if (outer.size() < 3 || outer.size() + 2 >= ring.size() || outer.size() > most_points)
        return {};

    Paths64 cleaned = Union(Paths64{outer}, FillRule::NonZero);

    if (cleaned.size() != 1 || !(twice_area(cleaned.front()) > 0) ||
        has_area(Difference(Paths64{ring}, cleaned, FillRule::NonZero)))
        return {};

    return cleaned;
}

/// What the search takes in place of an outline: around it, with fewer points.
inline Paths64 bulk_outline(const Path64& ring, double tolerance, bool outward) {
    Paths64 out{ring};

    if (!(tolerance > 0))
        return out;

    Paths64 inflated = inflated_outline(ring, tolerance);

    if (!inflated.empty())
        out = std::move(inflated);

    if (outward) {
        // Preferred unless it keeps far more vertices than the inflated one (an outline whose turns
        // alternate gains nothing from it).
        size_t points = 0;

        for (const Path64& path : out)
            points += path.size();

        Paths64 outer = outward_outline(ring, tolerance, 2 * points + 8);

        if (!outer.empty())
            out = std::move(outer);
    }

    return out;
}

} // namespace constructive
