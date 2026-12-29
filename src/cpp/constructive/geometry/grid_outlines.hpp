// Outlines on a whole-number grid: exact tests, hulls, convex pieces joined.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "ClipperFast.h"
#include "constructive.hpp"

namespace constructive {

// Limits of the scan rows of a position query. The grid alone never has more than MAX_GRID_ROWS
// rows, whatever the scale; with the rows of all vertices the query stops at MAX_SCAN_ROWS, lowest
// rows first.
constexpr long long MAX_GRID_ROWS = 2048;
constexpr std::size_t MAX_SCAN_ROWS = 8192;
// A position query locates its first candidates ring by ring; sorting the edges into rows pays
// after this many.
constexpr long long LOCATE_BY_ROWS_AFTER = 32;
// Alignments of vertex pairs tried per query for parts in holes that the free region cannot show
// (no play).
constexpr std::size_t CAVITY_SAMPLES = 32768;
using namespace Clipper2Lib;
using I = int64_t;
constexpr double coordinate_limit = 1e12; // sums/translations remain far below Clipper's 2^61 bound

inline I quantize(double value, double scale) {
    const double v = value * scale;

    if (!std::isfinite(v) || std::abs(v) > coordinate_limit)
        throw std::invalid_argument("constructive coordinate exceeds integer geometry range");

    return static_cast<I>(std::llround(v));
}

/// Which way a, b, c turn: 1 left, -1 right, 0 straight. Exact at every size a coordinate can have
/// here.
inline int orient(Point64 a, Point64 b, Point64 c) {
    return CrossProductSign(a, b, c);
}

inline bool on_segment(Point64 a, Point64 b, Point64 p) {
    return orient(a, b, p) == 0 && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
           p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}

/// True when two segments touch.
inline bool segments_meet(
    Point64 a,
    Point64 b,
    Point64 c,
    Point64 d
) {
    if (std::max(a.x, b.x) < std::min(c.x, d.x) || std::max(c.x, d.x) < std::min(a.x, b.x) ||
        std::max(a.y, b.y) < std::min(c.y, d.y) || std::max(c.y, d.y) < std::min(a.y, b.y))
        return false;

    int x = orient(a, b, c);
    int y = orient(a, b, d);
    int u = orient(c, d, a);
    int v = orient(c, d, b);

    return (x * y < 0 && u * v < 0) || (!x && on_segment(a, b, c)) || (!y && on_segment(a, b, d)) ||
           (!u && on_segment(c, d, a)) || (!v && on_segment(c, d, b));
}

/// Refuses a ring that crosses itself.
inline void check_simple(const Path64& ring) {
    // Sort by edge left extent to avoid quadratic comparisons for ordinary outlines.
    std::vector<size_t> edges(ring.size());

    for (size_t i = 0; i < edges.size(); ++i)
        edges[i] = i;

    auto left = [&](size_t i) {
        return std::min(ring[i].x, ring[(i + 1) % ring.size()].x);
    };
    std::sort(edges.begin(), edges.end(), [&](size_t a, size_t b) {
        return left(a) < left(b);
    });

    for (size_t k = 0; k < edges.size(); ++k) {
        size_t i = edges[k];
        size_t ni = (i + 1) % ring.size();
        Clipper2Lib::Point64 a = ring[i];
        Clipper2Lib::Point64 b = ring[ni];
        Clipper2Lib::Point64 c = ring[(ni + 1) % ring.size()];

        if (on_segment(a, b, c) || on_segment(b, c, a))
            throw std::invalid_argument("polygon ring backtracks");

        for (size_t j = k + 1; j < edges.size() && left(edges[j]) <= std::max(a.x, b.x); ++j) {
            size_t e = edges[j];
            size_t ne = (e + 1) % ring.size();

            if (e == ni || ne == i)
                continue;

            if (segments_meet(
                    a,
                    b,
                    ring[e],
                    ring[ne]
                ))
                throw std::invalid_argument("self-intersecting polygon ring");
        }
    }
}

/// Twice the area of a ring, positive when it runs counter-clockwise.
inline long double twice_area(const Path64& p) {
    long double a = 0;

    if (p.empty())
        return 0;

    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        a += static_cast<long double>(p[j].x - p[0].x) * (p[i].y - p[0].y) -
             static_cast<long double>(p[i].x - p[0].x) * (p[j].y - p[0].y);

    return a;
}

inline bool has_area(const Paths64& paths) {
    // Boolean output consists of simple rings: any non-collinear triple has material area.
    for (const Clipper2Lib::Path64& p : paths)
        if (p.size() >= 3)
            for (size_t i = 2; i < p.size(); ++i)
                if (orient(p[0], p[i - 1], p[i]) != 0)
                    return true;

    return false;
}

/// A ring on the grid, without equal neighbours.
inline Path64 path(const Ring& ring, double scale, bool hole = false) {
    Path64 p;

    for (const Point& q : ring) {
        Point64 v(quantize(q.x, scale), quantize(q.y, scale));

        if (p.empty() || p.back() != v)
            p.push_back(v);
    }

    if (p.size() > 1 && p.front() == p.back())
        p.pop_back();

    if (p.size() < 3 || twice_area(p) == 0) {
        // Filling a sub-grid hole adds material conservatively; dropping an outer does not.
        if (hole)
            return {};

        throw std::invalid_argument("degenerate integer polygon outer ring");
    }

    check_simple(p);

    if (twice_area(p) < 0)
        std::reverse(p.begin(), p.end());

    return p;
}

/// The material of a shape on the grid: its outline without its holes.
inline Paths64 material(const Shape& shape, double scale) {
    Paths64 outer = Union(Paths64{path(shape.outer, scale)}, FillRule::NonZero);
    Paths64 holes;

    for (size_t index = 0; index < shape.holes.size(); ++index) {
        Path64 h;

        try {
            h = path(shape.holes[index], scale, true);
        } catch (const std::exception& e) {
            throw std::invalid_argument("hole " + std::to_string(index) + ": " + e.what());
        }

        if (h.empty())
            continue;

        if (has_area(Difference(Paths64{h}, outer, FillRule::NonZero)))
            throw std::invalid_argument(
                "hole " + std::to_string(index) + " is outside polygon outer ring"
            );

        if (has_area(Intersect(Paths64{h}, holes, FillRule::NonZero)))
            throw std::invalid_argument(
                "hole " + std::to_string(index) + " overlaps or contains another hole"
            );

        holes.push_back(std::move(h));
    }

    Paths64 result;

    if (holes.empty())
        result = outer;
    else
        result = Difference(outer, Union(holes, FillRule::NonZero), FillRule::NonZero);

    if (!has_area(result))
        throw std::invalid_argument("polygon has no material after holes");

    return result;
}

/// The rings moved by x and y.
inline Paths64 translate(const Paths64& paths, I x, I y) {
    Paths64 out = paths;

    for (Clipper2Lib::Path64& p : out)
        for (Clipper2Lib::Point64& v : p) {
            v.x += x;
            v.y += y;
        }

    return out;
}

/// Convex hull of the points.
inline Path64 hull(Path64 p) {
    std::sort(p.begin(), p.end(), [](Point64 a, Point64 b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    });
    p.erase(std::unique(p.begin(), p.end()), p.end());

    if (p.size() < 3)
        return {};

    Path64 h(2 * p.size());
    size_t k = 0;

    for (Clipper2Lib::Point64 v : p) {
        while (k >= 2 && orient(h[k - 2], h[k - 1], v) <= 0)
            --k;

        h[k++] = v;
    }

    size_t t = k + 1;

    for (size_t i = p.size() - 1; i > 0; --i) {
        Clipper2Lib::Point64 v = p[i - 1];

        while (k >= t && orient(h[k - 2], h[k - 1], v) <= 0)
            --k;

        h[k++] = v;
    }

    h.resize(k - 1);

    return h;
}

/// The union of two pieces, when it is convex and adds no material.
inline bool convex_union(const Path64& a, const Path64& b, Path64& joined) {
    Path64 vertices = a;
    vertices.insert(vertices.end(), b.begin(), b.end());
    joined = hull(std::move(vertices));
    const long double expected = twice_area(a) + twice_area(b);

    // Floating area is only a cheap rejection. Integer Boolean difference proves no material was
    // added before accepting a convex merge.
    if (std::abs(twice_area(joined) - expected) >
        std::max<long double>(1, std::abs(expected) * 1e-14L))
        return false;

    return !has_area(Difference(Paths64{joined}, Paths64{a, b}, FillRule::NonZero));
}

/// Joins every piece with at most one neighbour. False when none was joined.
inline bool merge_neighbours(Paths64& pieces) {
    std::map<std::pair<I, I>, std::vector<size_t>> vertex_owners;

    for (size_t i = 0; i < pieces.size(); ++i)
        for (const Point64& p : pieces[i])
            vertex_owners[{p.x, p.y}].push_back(i);

    std::vector<bool> used(pieces.size(), false);
    Paths64 next;

    for (size_t i = 0; i < pieces.size(); ++i) {
        if (used[i])
            continue;

        used[i] = true;
        std::set<size_t> neighbours;

        for (const Point64& p : pieces[i])
            for (size_t j : vertex_owners[{p.x, p.y}])
                if (!used[j])
                    neighbours.insert(j);

        Path64 joined;
        const auto partner = std::find_if(neighbours.begin(), neighbours.end(), [&](size_t j) {
            return convex_union(pieces[i], pieces[j], joined);
        });

        if (partner == neighbours.end()) {
            next.push_back(std::move(pieces[i]));
        } else {
            used[*partner] = true;
            next.push_back(std::move(joined));
        }
    }

    const bool merged = next.size() < pieces.size();
    pieces = std::move(next);

    return merged;
}

inline Paths64 merge_convex(Paths64 pieces) {
    for (int round = 0; round < 32 && merge_neighbours(pieces); ++round) {
    }

    return pieces;
}

} // namespace constructive
