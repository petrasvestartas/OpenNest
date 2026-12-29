// A turned part on the grid, and the angles a part may be laid at.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

#include "convex_pieces.hpp"
#include "simplify_outline.hpp"

namespace constructive {

/// A turned part on the grid, with what the search needs to know about it.
struct IntegerShape {
    Paths64 material;
    Paths64 bulk;
    I min_x = 0;
    I min_y = 0;
    I max_x = 0;
    I max_y = 0;

    /// Per material ring: +1 counter-clockwise (outline), -1 clockwise (hole), 0 without area.
    std::vector<signed char> ring_sign;
    mutable std::once_flag decompose_once;
    mutable Paths64 convex;

    /// Holes that another part of the job fits into (set by Geometry): indices into `material` and
    /// their boxes.
    std::vector<size_t> open_holes;
    std::vector<std::array<I, 4>> open_boxes;

    /// Open holes are cut out as stand-ins that lie inside them by at most this, grid units; 0:
    /// exactly.
    double hole_tolerance = 0;
    mutable std::once_flag hollow_once;
    mutable Paths64 hollow;

    explicit IntegerShape(Paths64 p, double proxy_tolerance = 0, bool outward = false)
        : IntegerShape(std::move(p), Paths64{}, 0) {
        for (size_t i = 0; i < material.size(); ++i)
            if (ring_sign[i] > 0) {
                const Paths64 outline = bulk_outline(material[i], proxy_tolerance, outward);
                bulk.insert(bulk.end(), outline.begin(), outline.end());
            }
    }

    /// A shape that is an exact quarter-turn copy of another keeps that shape's bulk outline.
    IntegerShape(Paths64 p, Paths64 turned_bulk, int)
        : material(std::move(p)), bulk(std::move(turned_bulk)) {
        for (const Path64& r : material) {
            const long double area = twice_area(r);
            ring_sign.push_back(static_cast<signed char>((area > 0) - (area < 0)));
        }

        min_x = min_y = std::numeric_limits<I>::max();
        max_x = max_y = std::numeric_limits<I>::min();

        for (const Path64& r : material)
            for (const Point64& q : r) {
                min_x = std::min(min_x, q.x);
                max_x = std::max(max_x, q.x);
                min_y = std::min(min_y, q.y);
                max_y = std::max(max_y, q.y);
            }
    }

    /// Convex pieces of the bulk outline without these holes (clockwise rings).
    Paths64 cut(Paths64 rings) const {
        // Separate outlines overlap where each was simplified outward on its own.
        Paths64 outline;

        if (bulk.size() > 1)
            outline = Union(bulk, FillRule::NonZero);
        else
            outline = bulk;

        rings.insert(rings.end(), outline.begin(), outline.end());

        return merge_convex(trapezoids(rings));
    }

    static bool is_convex(const Path64& r) {
        for (size_t i = 0; i < r.size(); ++i)
            if (orient(r[i], r[(i + 1) % r.size()], r[(i + 2) % r.size()]) < 0)
                return false;

        return true;
    }

    /// The material as convex pieces.
    Paths64 cut_bulk() const {
        if (bulk.size() == 1) {
            if (is_convex(bulk.front()))
                return {hull(bulk.front())};

            Paths64 triangles = triangulate_simple(bulk.front());

            if (!triangles.empty())
                return merge_convex(std::move(triangles));
        }

        return cut({});
    }

    const Paths64& pieces() const {
        std::call_once(decompose_once, [this] {
            convex = cut_bulk();
        });

        return convex;
    }

    /// An open hole as a clockwise ring. One with many points is cut out as a simpler ring inside
    /// it that keeps its notches and curves, like the outlines: the no-fit polygon costs by the
    /// number of convex pieces.
    Path64 open_hole(const Path64& hole) const {
        Path64 out = hole;

        if (hole_tolerance > 0) {
            const Path64 inner = simplify_outward(hole, hole_tolerance);

            if (inner.size() >= 3 && inner.size() + 2 < hole.size()) {
                const Path64 forward(inner.rbegin(), inner.rend());
                const Path64 exact(hole.rbegin(), hole.rend());
                Paths64 cleaned = Union(Paths64{forward}, FillRule::NonZero);

                if (cleaned.size() == 1 && twice_area(cleaned.front()) > 0 &&
                    !has_area(Difference(cleaned, Paths64{exact}, FillRule::NonZero)))
                    out = std::move(cleaned.front());
            }
        }

        if (twice_area(out) > 0)
            std::reverse(out.begin(), out.end());

        return out;
    }

    /// Convex pieces of the bulk outline without the open holes. The no-fit polygon made from them
    /// leaves the places inside these holes free, so they are found like any other free place:
    /// against the hole's edge and against the parts that already lie in the hole.
    const Paths64& hollow_pieces() const {
        std::call_once(hollow_once, [this] {
            Paths64 holes;

            for (size_t index : open_holes)
                holes.push_back(open_hole(material[index]));

            hollow = cut(std::move(holes));
        });

        return hollow;
    }

    /// Whether a shape of this width and height can lie in one of the open holes, by the boxes.
    bool holds(I w, I h) const {
        for (const auto& box : open_boxes)
            if (w <= box[2] - box[0] && h <= box[3] - box[1])
                return true;

        return false;
    }
};

/// The shape turned, and turned over when asked.
inline Shape transformed(const Shape& input, double angle, bool mirror) {
    Shape result = input;
    double c = std::cos(angle);
    double s = std::sin(angle);
    auto apply = [&](Ring& ring) {
        for (Point& p : ring) {
            double x;

            if (mirror)
                x = -p.x;
            else
                x = p.x;

            double y = p.y;
            p = {c * x - s * y, s * x + c * y};
        }
    };
    apply(result.outer);

    for (std::vector<Point>& hole : result.holes)
        apply(hole);

    return result;
}

inline bool stopped(const Stop& stop) {
    return stop && stop();
}

/// For loops whose rounds are short: asks `stop` (a clock) only every 32nd time. A stop is noticed
/// at most 31 rounds late.
struct PacedStop {
    const Stop& stop;
    unsigned calls = 0;

    bool operator()() {
        return (++calls & 31u) == 0 && stopped(stop);
    }
};

/// The rings turned by quarter turns, without rounding.
inline Paths64 quarter_turns(const Paths64& paths, int turns) {
    Paths64 out = paths;

    for (Clipper2Lib::Path64& ring : out)
        for (Clipper2Lib::Point64& p : ring)
            for (int k = 0; k < turns; ++k) {
                const I x = p.x;
                p.x = -p.y;
                p.y = x;
            }

    return out;
}

/// Rings with the lexicographically smallest vertex first, in sorted order: equal sets compare
/// equal.
inline std::vector<std::vector<std::pair<I, I>>> ring_set(const Paths64& paths) {
    std::vector<std::vector<std::pair<I, I>>> rings;

    for (const Clipper2Lib::Path64& ring : paths) {
        std::vector<std::pair<I, I>> points;

        for (Clipper2Lib::Point64 p : ring)
            points.emplace_back(p.x, p.y);

        if (!points.empty())
            std::rotate(
                points.begin(), std::min_element(points.begin(), points.end()), points.end()
            );

        rings.push_back(std::move(points));
    }

    std::sort(rings.begin(), rings.end());

    return rings;
}

/// Size of the box around an outline with one side along the direction (dx, dy).
struct BoxAlong {
    long double along = 0;
    long double across = 0;

    BoxAlong(
        const Path64& outline,
        Point64 a,
        long double dx,
        long double dy
    ) {
        const long double length = std::sqrt(dx * dx + dy * dy);
        long double lo_u = std::numeric_limits<long double>::infinity();
        long double hi_u = -lo_u;
        long double lo_v = lo_u;
        long double hi_v = hi_u;

        for (const Point64& p : outline) {
            const long double x = static_cast<long double>(p.x - a.x);
            const long double y = static_cast<long double>(p.y - a.y);
            const long double u = (x * dx + y * dy) / length;
            const long double v = (y * dx - x * dy) / length;
            lo_u = std::min(lo_u, u);
            hi_u = std::max(hi_u, u);
            lo_v = std::min(lo_v, v);
            hi_v = std::max(hi_v, v);
        }

        along = hi_u - lo_u;
        across = hi_v - lo_v;
    }
};

/// Rotation that makes the minimum-area bounding rectangle of a convex hull axis-parallel. Such a
/// rectangle has a side on a hull edge, so every edge direction is tried. Among equal rectangles
/// the smallest turn wins. With one or two rotations the longer side is laid along the longer sheet
/// side.
inline double aligned_angle(const Path64& outline, int rotations, bool sheet_long_x) {
    constexpr double tau = 6.2831853071795864769;

    if (outline.size() < 3)
        return 0;

    long double best_area = std::numeric_limits<long double>::infinity();
    double best = 0;
    bool best_wide = true;

    for (size_t i = 0; i < outline.size(); ++i) {
        const Point64 a = outline[i];
        const Point64 b = outline[(i + 1) % outline.size()];

        if (a == b)
            continue;

        const BoxAlong box(
            outline,
            a,
            static_cast<long double>(b.x - a.x),
            static_cast<long double>(b.y - a.y)
        );
        const long double area = box.along * box.across;
        // The turn that lays this edge along x, reduced to a quarter turn around zero.
        const double full =
            -std::atan2(static_cast<double>(b.y - a.y), static_cast<double>(b.x - a.x));
        const double turn = std::remainder(full, tau / 4);
        const bool upright = std::abs(std::remainder(full - turn, tau / 2)) > 1e-9;

        if (area < best_area * (1 - 1e-12L) ||
            (area <= best_area * (1 + 1e-12L) && std::abs(turn) < std::abs(best) - 1e-12)) {
            best_area = std::min(best_area, area);
            best = turn;

            if (upright)
                best_wide = box.across >= box.along;
            else
                best_wide = box.along >= box.across;
        }
    }

    if (std::abs(best) < 1e-9)
        best = 0;

    if ((rotations == 1 || rotations == 2) && best_wide != sheet_long_x)
        best += tau / 4;

    return best;
}

} // namespace constructive
