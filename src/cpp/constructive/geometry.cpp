#include "constructive.hpp"
#include "clipper2/clipper.h"
#include "ClipperFast.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>

namespace constructive {
namespace {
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

I quantize(double value, double scale) {
    const double v = value * scale;

    if (!std::isfinite(v) || std::abs(v) > coordinate_limit)
        throw std::invalid_argument("constructive coordinate exceeds integer geometry range");

    return static_cast<I>(std::llround(v));
}

/// Which way a, b, c turn: 1 left, -1 right, 0 straight. Exact at every size a coordinate can have
/// here.
int orient(Point64 a, Point64 b, Point64 c) {
    return CrossProductSign(a, b, c);
}

bool on_segment(Point64 a, Point64 b, Point64 p) {
    return orient(a, b, p) == 0 && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
           p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}

/// True when two segments touch.
bool segments_meet(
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
void check_simple(const Path64& ring) {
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
long double twice_area(const Path64& p) {
    long double a = 0;

    if (p.empty())
        return 0;

    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        a += static_cast<long double>(p[j].x - p[0].x) * (p[i].y - p[0].y) -
             static_cast<long double>(p[i].x - p[0].x) * (p[j].y - p[0].y);

    return a;
}

bool has_area(const Paths64& paths) {
    // Boolean output consists of simple rings: any non-collinear triple has material area.
    for (const Clipper2Lib::Path64& p : paths)
        if (p.size() >= 3)
            for (size_t i = 2; i < p.size(); ++i)
                if (orient(p[0], p[i - 1], p[i]) != 0)
                    return true;

    return false;
}

/// A ring on the grid, without equal neighbours.
Path64 path(const Ring& ring, double scale, bool hole = false) {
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
Paths64 material(const Shape& shape, double scale) {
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
Paths64 translate(const Paths64& paths, I x, I y) {
    Paths64 out = paths;

    for (Clipper2Lib::Path64& p : out)
        for (Clipper2Lib::Point64& v : p) {
            v.x += x;
            v.y += y;
        }

    return out;
}

/// Convex hull of the points.
Path64 hull(Path64 p) {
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
bool convex_union(const Path64& a, const Path64& b, Path64& joined) {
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
bool merge_neighbours(Paths64& pieces) {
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

Paths64 merge_convex(Paths64 pieces) {
    for (int round = 0; round < 32 && merge_neighbours(pieces); ++round) {
    }

    return pieces;
}

/// Turn at vertex i of a ring: positive to the left, 0 straight.
int turn_at(const Path64& ring, size_t i) {
    const size_t n = ring.size();

    return orient(ring[(i + n - 1) % n], ring[i], ring[(i + 1) % n]);
}

/// Can the triangle at vertex i be cut off: is it convex, with no other vertex in it?
bool is_ear(const Path64& ring, size_t i) {
    if (turn_at(ring, i) <= 0)
        return false;

    const size_t before = (i + ring.size() - 1) % ring.size();
    const size_t after = (i + 1) % ring.size();
    const Point64 a = ring[before];
    const Point64 b = ring[i];
    const Point64 c = ring[after];
    const Rect64 box = GetBounds(Path64{a, b, c});

    for (size_t j = 0; j < ring.size(); ++j) {
        if (j == before || j == i || j == after)
            continue;

        const Point64 q = ring[j];

        if (q.x < box.left || q.x > box.right || q.y < box.top || q.y > box.bottom)
            continue;

        if (orient(a, b, q) >= 0 && orient(b, c, q) >= 0 && orient(c, a, q) >= 0)
            return false;
    }

    return true;
}

/// Triangles between the vertices of a ring: rounding, as at the seams of trapezoids, never moves
/// one. Empty when the ring cannot be cut up.
Paths64 triangulate_simple(Path64 ring) {
    for (size_t i = 0; i < ring.size() && ring.size() > 3;) {
        if (turn_at(ring, i) == 0) {
            ring.erase(ring.begin() + i);
            i = 0; // the corners beside it have changed
        } else {
            ++i;
        }
    }

    Paths64 triangles;

    while (ring.size() > 3) {
        size_t i = 0;

        while (i < ring.size() && !is_ear(ring, i))
            ++i;

        if (i == ring.size())
            return {};

        const size_t n = ring.size();
        triangles.push_back({ring[(i + n - 1) % n], ring[i], ring[(i + 1) % n]});
        ring.erase(ring.begin() + i);
    }

    if (ring.size() == 3)
        triangles.push_back(ring);

    return triangles;
}

/// An edge of a ring from its left end `a` to its right end `b`; sign +1 when the ring runs from
/// `a` to `b`.
struct SweepEdge {
    Point64 a;
    Point64 b;
    int sign;
};

/// Height of an edge at a whole x, rounded down (side -1) or up (side +1). Exact: the division only
/// gives the first guess.
I edge_height(const SweepEdge& e, I x, int side) {
    if (x == e.a.x)
        return e.a.y;

    if (x == e.b.x)
        return e.b.y;

    I y = e.a.y + static_cast<I>(std::llround(
                      static_cast<long double>(x - e.a.x) * (e.b.y - e.a.y) / (e.b.x - e.a.x)
                  ));

    while (orient(e.a, e.b, {x, y}) * side < 0)
        y += side;

    while (orient(e.a, e.b, {x, y - side}) * side >= 0)
        y -= side;

    return y;
}

/// The sweep of `trapezoids` over the edges of rings, from cut to cut.
class Sweep {
public:
    explicit Sweep(const Paths64& rings) {
        for (const Path64& ring : rings)
            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
                add_edge(ring[j], ring[i]);

        std::sort(cuts_.begin(), cuts_.end());
        cuts_.erase(std::unique(cuts_.begin(), cuts_.end()), cuts_.end());
        std::stable_sort(edges_.begin(), edges_.end(), [](const SweepEdge& e, const SweepEdge& f) {
            return e.a.x < f.a.x;
        });
    }

    /// Goes from left to right and returns the convex pieces.
    Paths64 run() {
        for (size_t k = 0; k + 1 < cuts_.size(); ++k) {
            order_edges(cuts_[k], cuts_[k + 1]);
            find_strips(cuts_[k], cuts_[k + 1]);
            join_strips(cuts_[k]);
        }

        for (const Strip& s : open_)
            finish(s, cuts_.back());

        return std::move(out_);
    }

private:
    /// The material between two edges, from x on.
    struct Strip {
        size_t low;
        size_t high;
        I x;
    };

    void add_edge(const Point64& a, const Point64& b) {
        cuts_.push_back(a.x);

        if (a.x < b.x)
            edges_.push_back({a, b, 1});
        else if (a.x > b.x)
            edges_.push_back({b, a, -1});
    }

    void add_piece(Path64 corners) {
        corners = hull(std::move(corners));

        if (corners.size() >= 3)
            out_.push_back(std::move(corners));
    }

    void finish(const Strip& s, I x) {
        Path64 corners;

        for (I at : {s.x, x}) {
            corners.emplace_back(at, edge_height(edges_[s.low], at, -1));
            corners.emplace_back(at, edge_height(edges_[s.high], at, 1));
        }

        add_piece(std::move(corners));
    }

    /// The edges between two cuts, from below to above.
    void order_edges(I x0, I x1) {
        active_.erase(
            std::remove_if(
                active_.begin(), active_.end(),
                [&](size_t e) {
                    return edges_[e].b.x <= x0;
                }
            ),
            active_.end()
        );

        for (; entering_ < edges_.size() && edges_[entering_].a.x <= x0; ++entering_)
            active_.push_back(entering_);

        order_.clear();

        for (size_t e : active_) {
            const Point64& a = edges_[e].a;
            const Point64& b = edges_[e].b;
            order_.emplace_back(a.y + (x0 - a.x + (x1 - x0) * 0.5L) * (b.y - a.y) / (b.x - a.x), e);
        }

        std::sort(order_.begin(), order_.end());
    }

    const SweepEdge& ordered_edge(size_t i) const {
        return edges_[order_[i].second];
    }

    /// A strip of material ends where as many edges of either sense lie below: nothing lies between
    /// two strips.
    void find_strips(I x0, I x1) {
        next_.clear();
        int winding = 0;
        size_t first = 0;

        for (size_t i = 0; i < order_.size(); ++i) {
            winding += ordered_edge(i).sign;

            if (winding)
                continue;

            if (edges_cross(
                    first,
                    i,
                    x0,
                    x1
                ))
                cover(
                    first,
                    i,
                    x0,
                    x1
                );
            else
                next_.push_back({order_[first].second, order_[i].second, x0});

            first = i + 1;
        }
    }

    bool edges_cross(
        size_t first,
        size_t last,
        I x0,
        I x1
    ) const {
        for (size_t j = first; j < last; ++j)
            for (I x : {x0, x1})
                if (edge_height(ordered_edge(j), x, 1) > edge_height(ordered_edge(j + 1), x, -1))
                    return true;

        return false;
    }

    /// One piece over all these edges.
    void cover(
        size_t first,
        size_t last,
        I x0,
        I x1
    ) {
        Path64 corners;

        for (size_t j = first; j <= last; ++j)
            for (I x : {x0, x1})
                for (int side : {-1, 1})
                    corners.emplace_back(x, edge_height(ordered_edge(j), x, side));

        add_piece(std::move(corners));
    }

    /// A strip between the same two edges as before the cut goes on, the others end here.
    void join_strips(I x) {
        for (const Strip& s : open_) {
            const std::vector<Strip>::iterator same =
                std::find_if(next_.begin(), next_.end(), [&](const Strip& n) {
                    return n.low == s.low && n.high == s.high;
                });

            if (same != next_.end())
                same->x = s.x;
            else
                finish(s, x);
        }

        open_.swap(next_);
    }

    std::vector<SweepEdge> edges_; // by their left end
    std::vector<I> cuts_;
    size_t entering_ = 0;                               // the next edge to come
    std::vector<size_t> active_;                        // edges that reach over the cut
    std::vector<std::pair<long double, size_t>> order_; // the same with their height
    std::vector<Strip> open_;
    std::vector<Strip> next_;
    Paths64 out_;
};
}

/// Cuts the area inside rings (holes run the other way round) into convex pieces with a vertical
/// cut at every vertex. A cut that meets an edge between two grid points is rounded away from the
/// material: the pieces cover all of it and at most one grid unit more. Rings may touch. Where they
/// cross, the strip between two cuts is covered by one larger piece.
Paths64 trapezoids(const Paths64& rings) {
    return Sweep(rings).run();
}

namespace {
/// The Minkowski difference of two convex polygons.
Path64 convex_difference(const Path64& a, const Path64& original_b) {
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
void add_concave_run(const Chain& chain, double tolerance, Path64& out) {
    Path64 points;

    for (size_t j = 0; j <= chain.edges; ++j)
        points.push_back(chain.point(j));

    const Path64 simple = RamerDouglasPeucker(points, tolerance);

    for (size_t j = 1; j + 1 < simple.size(); ++j)
        out.push_back(simple[j]);
}

/// Galloping search for the farthest edge that can be joined to edge `from`. Returns its number.
size_t farthest_edge(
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
void add_convex_run(const Chain& chain, double tolerance, Path64& out) {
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
std::vector<size_t> ends_of_runs(const std::vector<int>& turns) {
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

/// Outer simplification of a counter-clockwise ring: the result contains the ring and leaves it by
/// at most `tolerance`. Straight edges and every corner between a convex and a concave stretch are
/// kept exactly. A concave run of vertices is shortened with chords, which lie outside the
/// material; a convex run with the intersection points of edges that are kept, which lie outside
/// too. Nothing is inflated, so a notch stays open at any width and straight contacts stay exact.
/// The caller checks containment. Empty when the ring is too small to gain anything.
Path64 simplify_outward(const Path64& ring, double tolerance) {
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
Path64 simplify_inward(const Path64& ring, double tolerance) {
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
void smooth_points(const Path64& ring, std::vector<std::pair<I, I>>& out) {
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
Paths64 inflated_outline(const Path64& ring, double tolerance) {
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
Paths64 outward_outline(const Path64& ring, double tolerance, size_t most_points) {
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
Paths64 bulk_outline(const Path64& ring, double tolerance, bool outward) {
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
Shape transformed(const Shape& input, double angle, bool mirror) {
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

bool stopped(const Stop& stop) {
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
Paths64 quarter_turns(const Paths64& paths, int turns) {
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
std::vector<std::vector<std::pair<I, I>>> ring_set(const Paths64& paths) {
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
}

namespace {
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
}

/// Rotation that makes the minimum-area bounding rectangle of a convex hull axis-parallel. Such a
/// rectangle has a side on a hull edge, so every edge direction is tried. Among equal rectangles
/// the smallest turn wins. With one or two rotations the longer side is laid along the longer sheet
/// side.
double aligned_angle(const Path64& outline, int rotations, bool sheet_long_x) {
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

struct Geometry::Impl {
    struct PositionSearch;
    struct SpreadOrders;

    Config config;
    I width;
    I height;
    double source_width;
    double source_height;
    std::vector<Variant> variants;
    std::vector<std::vector<int>> by_part;
    std::vector<std::shared_ptr<IntegerShape>> shapes; // variants followed by stock defects

    /// Quarter-turn families: variant = `turns` quarter turns of variant `canon`; turned[canon][k]
    /// is that variant or -1.
    std::vector<int> canon;
    std::vector<int> turns;
    std::vector<std::array<int, 4>> turned;
    mutable std::mutex mutex;
    std::map<std::pair<int, int>, std::shared_ptr<const Paths64>> cache;
    std::atomic<uint64_t> hits{0};
    std::atomic<uint64_t> misses{0};

    /// The free area of a sheet whose outline has many points, slightly smaller (simplify_inward);
    /// empty: the keep-outs are taken one by one. `islands`: the keep-outs inside it, which are
    /// holes of the sheet.
    Paths64 ground;
    std::vector<size_t> islands;

    /// Where a shape meets the first `covered` keep-outs of the sheet. `smooth`, sorted: its
    /// smooth_points; a scan row through each would only repeat its neighbours.
    struct StockRegion {
        Paths64 region;
        size_t covered = 0;
        std::vector<std::pair<I, I>> smooth;
    };

    std::map<int, std::shared_ptr<const StockRegion>> stock_regions; // guarded by mutex
    std::vector<std::array<I, 4>> stock_boxes;

    Impl(const Problem& p, const Config& c)
        : config(c),
          width(quantize(p.width, c.scale)),
          height(quantize(p.height, c.scale)),
          source_width(p.width),
          source_height(p.height) {
        if (!std::isfinite(c.scale) || c.scale <= 0 || width <= 0 || height <= 0 || c.rotations < 1)
            throw std::invalid_argument("invalid geometry scale, stock, or rotations");

        // A grid finer than one degree would multiply the orientations of every large part by
        // hundreds.
        if (!std::isfinite(c.large_share) || c.large_share < 0 || !std::isfinite(c.large_grid) ||
            c.large_grid < 0 || (c.large_grid > 0 && c.large_grid < 0.0174))
            throw std::invalid_argument("invalid large-part share or grid");

        by_part.resize(p.parts.size());
        // Distance (integer units) by which a proxy outline may leave the exact one.
        double proxy_tolerance;

        if (!(c.conservative_proxies || c.tight_proxies))
            proxy_tolerance = 0;
        else
            proxy_tolerance =
                (c.proxy_tolerance > 0 ? c.proxy_tolerance : std::min(p.width, p.height) * 5e-4) *
                c.scale;

        if (!(c.proxy_tolerance >= 0))
            throw std::invalid_argument("invalid proxy tolerance");

        for (size_t part = 0; part < p.parts.size(); ++part) {
            std::vector<double> angles;

            if (part < p.angles.size())
                angles = p.angles[part];
            else
                angles = std::vector<double>{};

            double base = 0;
            size_t aligned_first = 0;
            // angles[aligned_first..+aligned_count) come from the aligned base
            size_t aligned_count = 0;
            // angles[extra_first..) are the extra orientations of a large part;
            // [hull_first..+hull_count) of them lay a hull edge along an axis
            size_t extra_first = std::numeric_limits<size_t>::max();
            size_t hull_first = 0;
            size_t hull_count = 0;

            if (angles.empty()) {
                constexpr double tau = 6.2831853071795864769;

                // Uniform rotations start from the drawing orientation. With align_rotations a part
                // that is drawn tilted gets a second set, which starts from the orientation in
                // which its minimum-area bounding rectangle is axis-parallel.
                for (int i = 0; i < c.rotations; ++i)
                    angles.push_back(tau * i / c.rotations);

                if (c.align_rotations) {
                    base = aligned_angle(
                        hull(path(p.parts[part].outer, c.scale)), c.rotations, p.width >= p.height
                    );
                    aligned_first = angles.size();

                    for (int i = 0; i < c.rotations; ++i) {
                        const double angle = std::remainder(base + tau * i / c.rotations, tau);

                        // A quarter of a degree: below that the drawing orientation is the aligned
                        // one.
                        if (!std::any_of(
                                angles.begin(),
                                angles.begin() + static_cast<std::ptrdiff_t>(aligned_first),
                                [&](double b) {
                                    return std::abs(std::remainder(angle - b, tau)) < 0.004363;
                                }
                            ))
                            angles.push_back(angle);
                    }

                    aligned_count = angles.size() - aligned_first;
                }

                if (c.smart_orientations) {
                    Path64 outer = hull(path(p.parts[part].outer, c.scale));
                    std::vector<std::pair<long double, double>> edges;

                    for (size_t i = 0; i < outer.size(); ++i) {
                        auto d = outer[(i + 1) % outer.size()] - outer[i];
                        edges.push_back(
                            {static_cast<long double>(d.x) * d.x +
                                    static_cast<long double>(d.y) * d.y,
                                -std::atan2(static_cast<double>(d.y), static_cast<double>(d.x))}
                        );
                    }

                    std::sort(edges.begin(), edges.end(), [](auto a, auto b) {
                        return a.first > b.first;
                    });
                    std::vector<double> directions;

                    for (std::pair<long double, double> edge : edges) {
                        double a = std::remainder(edge.second, tau / 4);

                        if (std::any_of(directions.begin(), directions.end(), [&](double b) {
                                return std::abs(std::remainder(a - b, tau / 4)) < 1e-6;
                            }))
                            continue;

                        directions.push_back(a);

                        for (int turn = 0; turn < 4; ++turn) {
                            double angle = std::fmod(a + turn * tau / 4 + tau, tau);

                            if (!std::any_of(angles.begin(), angles.end(), [&](double b) {
                                    return std::abs(std::remainder(angle - b, tau)) < 1e-6;
                                }))
                                angles.push_back(angle);
                        }

                        if (directions.size() >= 4)
                            break;
                    }
                }

                if (c.large_share > 0) {
                    // Large parts first: a part whose outline covers at least large_share of the
                    // sheet gets more orientations, marked as extra. The directions of its four
                    // longest hull edges: laid along an axis they are the orientations in which the
                    // part rests on a straight line with two points. And a coarse grid, for the
                    // part that only fits diagonally between others.
                    long double twice = 0;
                    const Ring& ring = p.parts[part].outer;

                    for (size_t i = 0; i < ring.size(); ++i) {
                        const constructive::Point& a = ring[i];
                        const constructive::Point& b = ring[(i + 1) % ring.size()];
                        twice += static_cast<long double>(a.x) * b.y -
                                 static_cast<long double>(b.x) * a.y;
                    }

                    const bool is_large =
                        c.large_share > 0 && std::abs(static_cast<double>(twice)) / 2 >=
                                                 c.large_share * p.width * p.height;

                    if (is_large) {
                        const double grid = c.large_grid;
                        extra_first = hull_first = angles.size();
                        Path64 outer = hull(path(ring, c.scale));
                        std::vector<std::pair<long double, double>> edges;

                        for (size_t i = 0; i < outer.size(); ++i) {
                            auto d = outer[(i + 1) % outer.size()] - outer[i];
                            edges.push_back(
                                {static_cast<long double>(d.x) * d.x +
                                        static_cast<long double>(d.y) * d.y,
                                    -std::atan2(static_cast<double>(d.y), static_cast<double>(d.x))}
                            );
                        }

                        std::stable_sort(
                            edges.begin(), edges.end(), [](const auto& a, const auto& b) {
                                return a.first > b.first;
                            }
                        );
                        std::vector<double> directions;

                        for (const std::pair<long double, double>& edge : edges) {
                            const double a = std::remainder(edge.second, tau / 4);

                            if (std::any_of(directions.begin(), directions.end(), [&](double b) {
                                    return std::abs(std::remainder(a - b, tau / 4)) < 1e-6;
                                }))
                                continue;

                            directions.push_back(a);

                            for (int turn = 0; turn < 4; ++turn) {
                                const double angle = std::fmod(a + turn * tau / 4 + tau, tau);

                                if (!std::any_of(angles.begin(), angles.end(), [&](double b) {
                                        return std::abs(std::remainder(angle - b, tau)) < 1e-6;
                                    }))
                                    angles.push_back(angle);
                            }

                            if (directions.size() >= 4)
                                break;
                        }

                        hull_count = angles.size() - hull_first;

                        if (grid > 0)
                            for (int k = 0; k * grid < tau - 1e-9; ++k) {
                                const double angle = k * grid;

                                // A quarter of a degree, as for the aligned rotations: nearer than
                                // that an orientation is there already.
                                if (!std::any_of(angles.begin(), angles.end(), [&](double b) {
                                        return std::abs(std::remainder(angle - b, tau)) < 0.004363;
                                    }))
                                    angles.push_back(angle);
                            }
                    }
                }
            }

            for (int mirrored = 0; mirrored < ((part < p.mirror.size() && p.mirror[part]) ? 2 : 1);
                ++mirrored)
                for (size_t angle_index = 0; angle_index < angles.size(); ++angle_index) {
                    // The mirror image of a part is aligned by the opposite turn, and so are its
                    // hull edges.
                    double a;

                    if (mirrored && angle_index >= aligned_first &&
                        angle_index < aligned_first + aligned_count)
                        a = std::remainder(angles[angle_index] - 2 * base, 6.2831853071795864769);
                    else if (mirrored && angle_index >= hull_first &&
                             angle_index < hull_first + hull_count)
                        a = std::remainder(-angles[angle_index], 6.2831853071795864769);
                    else
                        a = angles[angle_index];

                    if (!std::isfinite(a))
                        throw std::invalid_argument("nonfinite rotation");

                    Variant v;
                    v.part = static_cast<int>(part);
                    v.angle = a;
                    v.mirrored = mirrored != 0;

                    if (angle_index >= extra_first)
                        v.extra = 1;
                    else
                        v.extra = 0;

                    v.shape = transformed(p.parts[part], a, v.mirrored);
                    std::shared_ptr<IntegerShape> shape;

                    try {
                        shape = std::make_shared<IntegerShape>(
                            material(v.shape, c.scale), proxy_tolerance, c.tight_proxies
                        );
                    } catch (const std::exception& e) {
                        throw std::invalid_argument(
                            "part " + std::to_string(part) + " angle " + std::to_string(a) +
                            " mirror " + std::to_string(mirrored) + ": " + e.what()
                        );
                    }

                    const int self = static_cast<int>(variants.size());
                    int family = self;
                    int quarter = 0;

                    if (c.share_rotated_nfp) {
                        constexpr double tau = 6.2831853071795864769;

                        for (int u : by_part[part]) {
                            if (canon[u] != u || variants[u].mirrored != v.mirrored)
                                continue;

                            for (int k = 1; k < 4 && family == self; ++k) {
                                if (std::abs(
                                        std::remainder(a - variants[u].angle - k * tau / 4, tau)
                                    ) > 1e-9)
                                    continue;

                                Paths64 turned_material = quarter_turns(shapes[u]->material, k);

                                if (ring_set(turned_material) != ring_set(shape->material))
                                    continue;

                                shape = std::make_shared<IntegerShape>(
                                    std::move(turned_material), quarter_turns(shapes[u]->bulk, k), 0
                                );
                                family = u;
                                quarter = k;
                            }

                            if (family != self)
                                break;
                        }
                    }

                    canon.push_back(family);
                    turns.push_back(quarter);
                    turned.push_back(
                        {self,
                            -1,
                            -1,
                            -1}
                    );

                    if (family != self)
                        turned[family][quarter] = self;

                    v.bounds = {v.shape.outer.front().x,
                        v.shape.outer.front().y,
                        v.shape.outer.front().x,
                        v.shape.outer.front().y};

                    for (Point q : v.shape.outer) {
                        v.bounds.min_x = std::min(v.bounds.min_x, q.x);
                        v.bounds.max_x = std::max(v.bounds.max_x, q.x);
                        v.bounds.min_y = std::min(v.bounds.min_y, q.y);
                        v.bounds.max_y = std::max(v.bounds.max_y, q.y);
                    }

                    long double area = 0;

                    for (const Clipper2Lib::Path64& r : shape->material)
                        area += twice_area(r);

                    v.area = static_cast<double>(area / (2 * c.scale * c.scale));
                    by_part[part].push_back(static_cast<int>(variants.size()));
                    variants.push_back(std::move(v));
                    shapes.push_back(std::move(shape));
                }
        }

        // A hole is open when a variant of another part fits its box. Only these are cut out of the
        // no-fit polygons.
        for (size_t i = 0; c.hole_places && i < variants.size(); ++i) {
            auto& holder = *shapes[i];

            for (size_t ri = 0; ri < holder.material.size(); ++ri)
                if (holder.ring_sign[ri] < 0) {
                    const Clipper2Lib::Path64& ring = holder.material[ri];
                    std::array<I, 4> box{ring.front().x,
                        ring.front().y,
                        ring.front().x,
                        ring.front().y};

                    for (Clipper2Lib::Point64 q : ring) {
                        box[0] = std::min(box[0], q.x);
                        box[1] = std::min(box[1], q.y);
                        box[2] = std::max(box[2], q.x);
                        box[3] = std::max(box[3], q.y);
                    }

                    bool open = false;

                    for (size_t j = 0; j < variants.size() && !open; ++j)
                        open = variants[j].part != variants[i].part &&
                               shapes[j]->max_x - shapes[j]->min_x <= box[2] - box[0] &&
                               shapes[j]->max_y - shapes[j]->min_y <= box[3] - box[1];

                    if (open) {
                        holder.open_holes.push_back(ri);
                        holder.open_boxes.push_back(box);
                    }
                }

            holder.hole_tolerance = proxy_tolerance;
        }

        for (const Shape& d : p.defects)
            shapes.push_back(
                std::make_shared<IntegerShape>(
                    material(d, c.scale), proxy_tolerance, c.tight_proxies
                )
            );

        for (size_t d = variants.size(); d < shapes.size(); ++d)
            stock_boxes.push_back(
                {shapes[d]->min_x,
                    shapes[d]->min_y,
                    shapes[d]->max_x,
                    shapes[d]->max_y}
            );

        merge_stock(std::max(2.0, proxy_tolerance / 4));

        if (std::getenv("NC_TRACE")) {
            size_t exact = 0;
            size_t proxy = 0;
            size_t same = 0;
            size_t joined = 0;

            for (const Clipper2Lib::Path64& ring : ground)
                joined += ring.size();

            for (size_t i = 0; i < variants.size(); ++i) {
                size_t e = 0;
                size_t b = 0;

                for (const Clipper2Lib::Path64& r : shapes[i]->material)
                    if (twice_area(r) > 0)
                        e += r.size();

                for (const Clipper2Lib::Path64& r : shapes[i]->bulk)
                    b += r.size();

                exact += e;
                proxy += b;

                if (e == b)
                    ++same;
            }

            std::cerr << "[nc-geo] variants=" << variants.size() << " outline_vertices=" << exact
                      << " proxy_vertices=" << proxy << " unsimplified=" << same
                      << " proxy_tolerance=" << std::fixed << std::setprecision(6)
                      << proxy_tolerance / c.scale << " tight=" << (c.tight_proxies ? 1 : 0)
                      << " keep_outs=" << stock_count() << " joined_points=" << joined << "\n";
        }
    }

    size_t stock_count() const {
        return shapes.size() - variants.size();
    }

    // A round sheet arrives as one keep-out per point of its outline. When FINE_OUTLINE points lie
    // on curves they are joined again. An outline of few edges, or a ragged one, stays as it is.
    static constexpr size_t FINE_OUTLINE = 40;
    static constexpr size_t GROUP = 8;

    /// Joins the keep-outs of a finely drawn sheet to fewer pieces.
    void merge_stock(double tolerance) {
        if (stock_count() < FINE_OUTLINE)
            return;

        Paths64 pieces;

        for (size_t d = variants.size(); d < shapes.size(); ++d)
            pieces.insert(pieces.end(), shapes[d]->material.begin(), shapes[d]->material.end());

        const Paths64 sheet{Rect64(
            0,
            0,
            width,
            height
        )
                .AsPath()};
        const Paths64 exact = Difference(sheet, pieces, FillRule::NonZero);
        std::vector<std::pair<I, I>> curved;

        for (const Path64& ring : exact)
            smooth_points(RamerDouglasPeucker(ring, 2.0), curved);

        if (curved.size() < FINE_OUTLINE)
            return;

        for (; tolerance >= 2 && ground.empty(); tolerance /= 2)
            ground = simpler_ground(exact, tolerance);

        find_islands(exact);
    }

    /// The outline of the sheet with fewer points. Empty when that costs more than a ten thousandth
    /// of the sheet or reaches beyond it.
    static Paths64 simpler_ground(const Paths64& exact, double tolerance) {
        Paths64 simple;

        for (const Path64& ring : exact) {
            simple.push_back(simplify_inward(ring, tolerance));
            Path64 checked = simple.back();
            bool convex;

            if (!nest::clipfast::simpleOutline(checked, convex))
                return {};
        }

        if (Area(simple) < Area(exact) * (1 - 1e-4) ||
            has_area(Difference(simple, exact, FillRule::NonZero)))
            return {};

        return simple;
    }

    /// The keep-outs that lie apart from the rim of the sheet.
    void find_islands(const Paths64& exact) {
        // the outside of the outline ends this near to the box, or on it
        const I rim = std::max(width, height) / 100000;

        for (const Path64& ring : exact) {
            const Rect64 box = GetBounds(ring);

            if (Area(ring) > 0 || box.left < rim || box.top < rim || box.right > width - rim ||
                box.bottom > height - rim)
                continue;

            for (size_t d = variants.size(); d < shapes.size(); ++d)
                if (PointInPolygon(shapes[d]->material.front().front(), ring) !=
                    PointInPolygonResult::IsOutside)
                    islands.push_back(d);
        }
    }

    /// The same for every query and every sheet.
    std::shared_ptr<const StockRegion> stock_region(int moving, const Stop& stop) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto i = stock_regions.find(moving);

            if (i != stock_regions.end())
                return i->second;
        }
        const Paths64& bulk = shapes[moving]->bulk;
        StockRegion result;

        if (!ground.empty() && bulk.size() == 1) {
            result.covered = stock_count();
            result.region = outside_ground(bulk.front());

            for (const Path64& ring : result.region)
                smooth_points(ring, result.smooth);

            std::sort(result.smooth.begin(), result.smooth.end());
        } else {
            result.covered = 0;

            if (stock_count() >= 2 * GROUP)
                result.covered = stock_count() / GROUP * GROUP;

            if (!unite_stock(
                    moving,
                    result.covered,
                    stop,
                    result.region
                ))
                return {};
        }

        if (stopped(stop))
            return {};

        std::lock_guard<std::mutex> lock(mutex);

        return stock_regions.emplace(moving, std::make_shared<const StockRegion>(std::move(result)))
            .first->second;
    }

    /// Positions at which a shape without holes leaves the joined outline of the sheet. The
    /// convolution of the outline, walked backwards, with the turned shape winds -1 times round the
    /// positions where the shape lies inside the outline, and round a hole of the sheet once or
    /// more where it meets the hole.
    Paths64 outside_ground(Path64 reflected) const {
        for (Point64& p : reflected) {
            p.x = -p.x;
            p.y = -p.y;
        }

        Paths64 inside;
        Paths64 holes;

        for (Path64 ring : ground) {
            const bool outer = Area(ring) > 0;
            std::reverse(ring.begin(), ring.end());
            const Paths64 loops = nest::clipfast::Convolution(ring, reflected).loops();
            const Paths64 part = Union(loops, outer ? FillRule::Negative : FillRule::NonZero);
            Paths64& target = outer ? inside : holes;
            target.insert(target.end(), part.begin(), part.end());
        }

        const Paths64 around{Rect64(
            -2 * width,
            -2 * height,
            3 * width,
            3 * height
        )
                .AsPath()};
        Paths64 region = Difference(around, inside, FillRule::NonZero);
        region.insert(region.end(), holes.begin(), holes.end());

        return Union(region, FillRule::NonZero);
    }

    /// Positions at which the shape meets one of the first `count` keep-outs, a whole number of
    /// groups. False when stopped.
    bool unite_stock(
        int moving,
        size_t count,
        const Stop& stop,
        Paths64& region
    ) {
        for (size_t i = 0; i < count;) {
            for (const size_t end = i + GROUP; i < end; ++i) {
                const std::shared_ptr<const Paths64> pair =
                    nfp(static_cast<int>(variants.size() + i), moving, stop);

                if (!pair)
                    return false;

                region.insert(region.end(), pair->begin(), pair->end());
            }

            region = Union(region, FillRule::NonZero);
        }

        return true;
    }

    /// Whether the moving shape fits a hole of the fixed one.
    bool fits_hole(int fixed, int moving) const {
        const IntegerShape& moved = *shapes.at(moving);

        return shapes.at(fixed)->holds(moved.max_x - moved.min_x, moved.max_y - moved.min_y);
    }

    /// A pair made from another one counts as a hit.
    std::shared_ptr<const Paths64> keep_nfp(int fixed, int moving, Paths64 polygon) {
        std::shared_ptr<const Paths64> result = std::make_shared<const Paths64>(std::move(polygon));
        std::lock_guard<std::mutex> lock(mutex);
        ++hits;

        return cache.emplace(std::make_pair(fixed, moving), std::move(result)).first->second;
    }

    /// The mirror image of the pair the other way round. Null when stopped.
    std::shared_ptr<const Paths64> reflected_nfp(int fixed, int moving, const Stop& stop) {
        const std::shared_ptr<const Paths64> base = nfp(moving, fixed, stop);

        if (!base)
            return {};

        Paths64 reflected = *base;

        for (Path64& ring : reflected)
            for (Point64& p : ring) {
                p.x = -p.x;
                p.y = -p.y;
            }

        return keep_nfp(fixed, moving, std::move(reflected));
    }

    /// NFP(R^k F, m) = R^k NFP(F, R^-k m): the variant that is R^-k m, below 0 when there is none.
    int turned_back(int fixed, int moving) const {
        if (static_cast<size_t>(fixed) >= variants.size() || turns[fixed] == 0)
            return -1;

        return turned[canon[moving]][(turns[moving] - turns[fixed] + 4) % 4];
    }

    /// The union of the differences of all convex pieces. The bulk outline (holes filled) is
    /// conservative for holed shapes; only the holes the moving shape fits into are cut out. Every
    /// position still passes the unchanged full material validator. Null when stopped.
    std::shared_ptr<const Paths64> new_nfp(
        const Paths64& fixed, const Paths64& moving, const Stop& stop
    ) const {
        Paths64 sums;
        PacedStop paced{stop};

        for (const Path64& x : fixed) {
            Paths64 row;

            for (const Path64& y : moving) {
                if (paced())
                    return {};

                Path64 sum = convex_difference(x, y);

                if (sum.size() >= 3)
                    row.push_back(std::move(sum));
            }

            row = Union(row, FillRule::NonZero);
            sums.insert(
                sums.end(), std::make_move_iterator(row.begin()), std::make_move_iterator(row.end())
            );
        }

        return std::make_shared<const Paths64>(Union(sums, FillRule::NonZero));
    }

    /// Where the moving shape meets the fixed one. Null when stopped.
    std::shared_ptr<const Paths64> nfp(int fixed, int moving, const Stop& stop) {
        // The hole is cut out, so the reflected pair, which knows nothing of it, cannot stand in.
        const bool hollow = fits_hole(fixed, moving);
        const bool reverse_hollow = fits_hole(moving, fixed);
        const std::pair<int, int> key(fixed, moving);
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto known = cache.find(key);

            if (known != cache.end()) {
                ++hits;
                return known->second;
            }
        }

        if (stopped(stop))
            return {};

        // The fixed shape fits a hole of the moving one: the mirror image of the pair with the hole
        // cut out. Without holes: of the pair with the lower number first. The same polygon
        // whichever is asked for first.
        if (!hollow &&
            (reverse_hollow || (moving < fixed && static_cast<size_t>(fixed) < variants.size())))
            return reflected_nfp(fixed, moving, stop);

        const int counterpart = turned_back(fixed, moving);

        if (counterpart >= 0) {
            const std::shared_ptr<const Paths64> base = nfp(canon[fixed], counterpart, stop);

            if (!base)
                return {};

            return keep_nfp(fixed, moving, quarter_turns(*base, turns[fixed]));
        }

        const IntegerShape& shape = *shapes.at(fixed);
        const Paths64& pieces = hollow ? shape.hollow_pieces() : shape.pieces();

        if (stopped(stop))
            return {};

        std::shared_ptr<const Paths64> result = new_nfp(pieces, shapes.at(moving)->pieces(), stop);

        if (!result || stopped(stop))
            return {};

        std::lock_guard<std::mutex> lock(mutex);
        const auto inserted = cache.emplace(key, result);

        if (inserted.second)
            ++misses;
        else
            ++hits;

        return inserted.first->second;
    }

    // Where the moving shape meets one of the obstacles, added to `region`. Queries that follow
    // each other share most of their obstacles, so the region of every full group of the first ones
    // is kept. The groups are cut by number alone:
    // the result depends on the obstacles and their order, not on the queries before.
    static constexpr size_t KEPT_POINTS = 1000000;

    /// Whether two shapes at their places overlap. The searches ask the same again and again
    /// (alignments in holes above all), so the last answers are kept, each in the slot its key
    /// falls into.
    struct Overlaps {
        /// A known answer about two parts.
        struct Entry {
            std::array<I, 4> at{};
            int moving = -1;
            int other = -1;
            bool overlap = false;
        };

        std::vector<Entry> entries;

        /// The place in the table for a pair of parts.
        Entry& slot(int moving, int other, const std::array<I, 4>& at) {
            if (entries.empty())
                entries.resize(size_t{1} << 16);

            std::uint64_t key =
                static_cast<std::uint64_t>(moving) << 32 | static_cast<std::uint32_t>(other);

            for (I v : at) {
                key = (key ^ static_cast<std::uint64_t>(v)) * 0x9e3779b97f4a7c15ULL;
                key ^= key >> 32;
            }

            return entries[key & (entries.size() - 1)];
        }
    };

    /// The regions one thread has computed so far.
    struct Regions {
        std::unordered_map<std::uint64_t, Paths64> kept;
        size_t points = 0;
        Overlaps overlaps;

        /// Keeps a region; forgets all when there are too many points.
        void keep(std::uint64_t key, const Paths64& region) {
            for (const Path64& ring : region)
                points += ring.size();

            if (points > KEPT_POINTS) {
                kept.clear();
                points = 0;
            }

            kept.emplace(key, region);
        }
    };

    /// Guarded by mutex; the entry of a thread is used by that thread only.
    mutable std::map<std::thread::id, Regions> regions;

    Regions& own_regions() const {
        std::lock_guard<std::mutex> lock(mutex);

        return regions[std::this_thread::get_id()];
    }

    /// The keys of the first GROUP, 2 GROUP, ... obstacles.
    static std::vector<std::uint64_t> group_keys(
        int moving, const std::vector<std::pair<int, Point64>>& obstacles
    ) {
        std::vector<std::uint64_t> keys;
        std::uint64_t key = static_cast<std::uint64_t>(moving) + 1;
        const auto mix = [&](std::uint64_t v) {
            key = (key ^ v) * 0x9e3779b97f4a7c15ULL;
            key ^= key >> 32;
        };

        for (size_t i = 0; i < obstacles.size(); ++i) {
            mix(static_cast<std::uint64_t>(obstacles[i].first));
            mix(static_cast<std::uint64_t>(obstacles[i].second.x));
            mix(static_cast<std::uint64_t>(obstacles[i].second.y));

            if ((i + 1) % GROUP == 0)
                keys.push_back(key);
        }

        return keys;
    }

    /// The region in which the part would overlap an obstacle; false when stopped.
    bool forbidden(
        int moving,
        const std::vector<std::pair<int, Point64>>& obstacles,
        Paths64& region,
        const Stop& stop
    ) {
        Regions& mine = own_regions();
        std::vector<std::uint64_t> keys;

        if (!region.empty() || obstacles.size() >= 2 * GROUP) // a few are united at once
            keys = group_keys(moving, obstacles);

        size_t done = keys.size();

        while (done > 0 && !mine.kept.count(keys[done - 1]))
            --done;

        if (done > 0)
            region = mine.kept.find(keys[done - 1])->second;

        for (size_t i = done * GROUP; i < obstacles.size();) {
            const bool whole = i / GROUP < keys.size();
            const size_t end = whole ? i + GROUP : obstacles.size();

            for (; i < end; ++i) {
                const auto& [fixed, at] = obstacles[i];
                const std::shared_ptr<const Paths64> pair = nfp(fixed, moving, stop);

                if (!pair)
                    return false;

                const Paths64 shifted = translate(*pair, at.x, at.y);
                region.insert(region.end(), shifted.begin(), shifted.end());
            }

            if (stopped(stop))
                return false;

            // One region instead of overlapping ones: a point is then located quickly, and no inner
            // vertex is proposed.
            region = Union(region, FillRule::NonZero);

            if (whole)
                mine.keep(keys[i / GROUP - 1], region);
        }

        return true;
    }

    /// A shape at a position to test.
    struct Candidate {
        int variant;
        const IntegerShape& shape;
        I x;
        I y;
        Paths64 moved; // its material there, made when first asked for

        const Paths64& material() {
            if (moved.empty())
                moved = translate(shape.material, x, y);

            return moved;
        }

        bool meets(const Paths64& other) {
            return has_area(Intersect(material(), other, FillRule::NonZero));
        }

        bool beside(
            I min_x,
            I min_y,
            I max_x,
            I max_y
        ) const {
            return shape.max_x + x <= min_x || shape.min_x + x >= max_x ||
                   shape.max_y + y <= min_y || shape.min_y + y >= max_y;
        }
    };

    /// True when the part lies inside the sheet.
    bool on_sheet(const Candidate& c) const {
        const Bounds& bounds = variants[c.variant].bounds;
        const double dx = c.x / config.scale;
        const double dy = c.y / config.scale;

        if (bounds.min_x + dx < -1e-10 || bounds.min_y + dy < -1e-10 ||
            bounds.max_x + dx > source_width + 1e-10 || bounds.max_y + dy > source_height + 1e-10)
            return false;

        return c.shape.min_x + c.x >= 0 && c.shape.min_y + c.y >= 0 &&
               c.shape.max_x + c.x <= width && c.shape.max_y + c.y <= height;
    }

    /// True when the part overlaps another one.
    bool collides(
        Candidate& c,
        int other,
        I ox,
        I oy,
        Overlaps& known
    ) const {
        const IntegerShape& obstacle = *shapes.at(other);

        if (c.beside(
                obstacle.min_x + ox,
                obstacle.min_y + oy,
                obstacle.max_x + ox,
                obstacle.max_y + oy
            ))
            return false;

        const std::array<I, 4> at{c.x,
            c.y,
            ox,
            oy};
        auto& entry = known.slot(c.variant, other, at);

        if (entry.moving != c.variant || entry.other != other || entry.at != at)
            entry = {at,
                c.variant,
                other,
                c.meets(translate(obstacle.material, ox, oy))};

        return entry.overlap;
    }

    /// True when the part overlaps a keep-out of the sheet.
    bool meets_stock(Candidate& c) const {
        Paths64 touched; // of a fine outline many pieces are near: all at once

        for (size_t d = 0; d < stock_boxes.size(); ++d) {
            const auto& box = stock_boxes[d];

            if (c.beside(
                    box[0],
                    box[1],
                    box[2],
                    box[3]
                ))
                continue;

            const Paths64& piece = shapes[variants.size() + d]->material;

            if (!ground.empty())
                touched.insert(touched.end(), piece.begin(), piece.end());
            else if (c.meets(piece))
                return true;
        }

        return !touched.empty() && c.meets(touched);
    }

    /// True when the part can lie at a place.
    bool valid(
        int moving,
        I x,
        I y,
        const std::vector<Placement>& placed,
        int sheet
    ) const {
        if (moving < 0 || static_cast<size_t>(moving) >= variants.size())
            return false;

        Candidate c{moving,
            *shapes[moving],
            x,
            y, {}};

        if (!on_sheet(c))
            return false;

        Overlaps& known = own_regions().overlaps;

        for (const Placement& p : placed)
            if (p.sheet == sheet && collides(
                                        c,
                                        p.variant,
                                        quantize(p.x, config.scale),
                                        quantize(p.y, config.scale),
                                        known
                                    ))
                return false;

        return !meets_stock(c);
    }
};

namespace {
/// Positions a query proposes inside the box the shape's origin may lie in: unsorted, with
/// duplicates. They are sorted and made unique once, and each one that is chosen passes the exact
/// test.
struct Proposals {
    I left;
    I right;
    I bottom;
    I top;
    std::vector<std::pair<I, I>> points;

    void add(I x, I y) {
        if (x >= left && x <= right && y >= bottom && y <= top)
            points.emplace_back(x, y);
    }
};

/// Corners of the free region: the vertices of the forbidden region and the points where its
/// boundary crosses the box. Enough for the first position in a packing direction (the query of the
/// layout search).
void propose_corners(const Paths64& forbidden, Proposals& out) {
    for (const Clipper2Lib::Path64& ring : forbidden)
        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const Clipper2Lib::Point64 a = ring[j];
            const Clipper2Lib::Point64 b = ring[i];
            out.add(b.x, b.y);

            if (a.y != b.y)
                for (I y : {out.bottom, out.top})
                    if (y >= std::min(a.y, b.y) && y <= std::max(a.y, b.y)) {
                        const long double x =
                            a.x + static_cast<long double>(y - a.y) * (b.x - a.x) / (b.y - a.y);
                        out.add(static_cast<I>(std::floor(x)), y);
                        out.add(static_cast<I>(std::ceil(x)), y);
                    }

            if (a.x != b.x)
                for (I x : {out.left, out.right})
                    if (x >= std::min(a.x, b.x) && x <= std::max(a.x, b.x)) {
                        const long double y =
                            a.y + static_cast<long double>(x - a.x) * (b.y - a.y) / (b.x - a.x);
                        out.add(x, static_cast<I>(std::floor(y)));
                        out.add(x, static_cast<I>(std::ceil(y)));
                    }
        }
}

/// Heights of the scan rows: all vertices but the `smooth` ones, which are proposed as well, and an
/// even grid of `step`.
std::vector<I> scan_rows(
    const std::array<const Paths64*, 2>& regions,
    I step,
    const std::vector<std::pair<I, I>>& smooth,
    Proposals& out
) {
    // Closed-set contacts survive even when feasible polygon area is zero.
    std::vector<I> rows{out.bottom, out.top};

    for (const Paths64* region : regions)
        for (const Path64& ring : *region)
            for (const Point64& v : ring) {
                if (!smooth.empty() &&
                    std::binary_search(smooth.begin(), smooth.end(), std::make_pair(v.x, v.y)))
                    continue;

                out.add(v.x, v.y);

                if (v.y >= out.bottom && v.y <= out.top)
                    rows.push_back(v.y);
            }

    // Bound scan work independently of coordinate scale; critical boundary rows remain included.
    step = std::max<I>(step, (out.top - out.bottom) / MAX_GRID_ROWS + 1);

    for (I y = out.bottom; y < out.top; y += step)
        rows.push_back(y);

    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    if (rows.size() > MAX_SCAN_ROWS)
        rows.resize(MAX_SCAN_ROWS);

    return rows;
}

/// The points where an edge meets the rows. It only meets those between its ends, so it visits
/// those alone.
void propose_crossings(
    Point64 a,
    Point64 b,
    const std::vector<I>& rows,
    Proposals& out
) {
    if (a.y == b.y) {
        if (std::binary_search(rows.begin(), rows.end(), a.y)) {
            out.add(a.x, a.y);
            out.add(b.x, a.y);
        }

        return;
    }

    const auto last = std::upper_bound(rows.begin(), rows.end(), std::max(a.y, b.y));

    for (auto row = std::lower_bound(rows.begin(), rows.end(), std::min(a.y, b.y)); row != last;
        ++row) {
        const long double x =
            a.x + static_cast<long double>(*row - a.y) * (b.x - a.x) / (b.y - a.y);
        out.add(static_cast<I>(std::floor(x)), *row);
        out.add(static_cast<I>(std::ceil(x)), *row);
    }
}

/// Vertices of the free and of the forbidden region, and the points where scan rows meet their
/// boundaries. False when stopped.
bool propose_scan_rows(
    const Paths64& feasible,
    const Paths64& forbidden,
    I step,
    const std::vector<std::pair<I, I>>& smooth,
    const Stop& stop,
    Proposals& out
) {
    const std::array<const Paths64*, 2> regions{&feasible, &forbidden};
    const std::vector<I> rows = scan_rows(
        regions,
        step,
        smooth,
        out
    );

    for (I y : rows) {
        out.add(out.left, y);
        out.add(out.right, y);
    }

    for (const Paths64* region : regions)
        for (const Path64& ring : *region) {
            if (stopped(stop))
                return false;

            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
                propose_crossings(
                    ring[j],
                    ring[i],
                    rows,
                    out
                );
        }

    return true;
}

/// The numbers 0, 1, ... in the order of their keys, equal keys by number: as a stable sort gives
/// it, made only as far as it is read.
template <class K>
class OnDemand {
    std::vector<std::pair<K, size_t>> heap;
    std::vector<size_t> sorted;

public:
    bool empty() const {
        return heap.empty() && sorted.empty();
    }

    template <class F>
    void fill(size_t count, F key) {
        heap.clear();
        sorted.clear();
        heap.reserve(count);

        for (size_t i = 0; i < count; ++i)
            heap.emplace_back(key(i), i);

        std::make_heap(heap.begin(), heap.end(), std::greater<>());
    }

    size_t at(size_t i) {
        while (sorted.size() <= i) {
            std::pop_heap(heap.begin(), heap.end(), std::greater<>());
            sorted.push_back(heap.back().second);
            heap.pop_back();
        }

        return sorted[i];
    }
};

/// The edges of a region sorted into rows by height, for a query that tests many points: a point
/// only meets the edges of its row. Same decisions as PointInPolygon ring by ring with the winding
/// numbers added: on an edge, or the winding number from the crossings to its right, with the same
/// cross product.
struct EdgeRows {
    I low = 0;
    I high = -1;
    size_t bands = 0;
    long long tested = 0;
    std::vector<std::vector<std::pair<Point64, Point64>>> rows;

    size_t band(I y) const {
        return static_cast<size_t>((y - low) * static_cast<I>(bands) / (high - low + 1));
    }

    /// Sorts the edges into rows by height.
    void build(const Paths64& region) {
        size_t edges = 0;
        bool any = false;

        for (const Clipper2Lib::Path64& ring : region)
            for (Clipper2Lib::Point64 q : ring) {
                if (!any) {
                    low = high = q.y;
                    any = true;
                }

                low = std::min(low, q.y);
                high = std::max(high, q.y);
                ++edges;
            }

        bands = std::max<size_t>(1, std::min<size_t>(1024, edges / 2));
        rows.assign(bands, {});

        if (!any)
            return;

        for (const Clipper2Lib::Path64& ring : region)
            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
                const Clipper2Lib::Point64 a = ring[j];
                const Clipper2Lib::Point64 b = ring[i];

                for (size_t k = band(std::min(a.y, b.y)), end = band(std::max(a.y, b.y)); k <= end;
                    ++k)
                    rows[k].emplace_back(a, b);
            }
    }

    /// 1: on the boundary of the region, 0: outside it, -1: inside.
    int locate(I x, I y) const {
        if (y < low || y > high)
            return 0;

        const Point64 q(x, y);
        int winding = 0;

        for (const std::pair<Clipper2Lib::Point64, Clipper2Lib::Point64>& edge : rows[band(y)]) {
            const Clipper2Lib::Point64 a = edge.first;
            const Clipper2Lib::Point64 b = edge.second;

            if (a.y == b.y) {
                if (q.y == a.y && q.x >= std::min(a.x, b.x) && q.x <= std::max(a.x, b.x))
                    return 1;

                continue;
            }

            if (q.y < std::min(a.y, b.y) || q.y > std::max(a.y, b.y))
                continue;

            const double side = CrossProduct(a, b, q);

            if (side == 0)
                return 1;

            if (a.y < b.y) {
                if (q.y < b.y && side > 0)
                    ++winding;
            } else if (q.y < a.y && side < 0)
                --winding;
        }

        if (winding != 0)
            return -1;

        return 0;
    }
};

using GridPoint = std::pair<I, I>;

/// A box on the grid.
struct GridBox {
    I left = 0;
    I bottom = 0;
    I right = 0;
    I top = 0;

    I width() const {
        return right - left;
    }

    I height() const {
        return top - bottom;
    }

    bool contains(I x, I y) const {
        return x >= left && x <= right && y >= bottom && y <= top;
    }

    Point64 center() const {
        return Point64((left + right) / 2, (bottom + top) / 2);
    }
};

/// The box around a ring.
GridBox box_of(const Path64& ring) {
    GridBox box{ring.front().x,
        ring.front().y,
        ring.front().x,
        ring.front().y};

    for (const Point64& p : ring) {
        box.left = std::min(box.left, p.x);
        box.bottom = std::min(box.bottom, p.y);
        box.right = std::max(box.right, p.x);
        box.top = std::max(box.top, p.y);
    }

    return box;
}

/// What the number `direction` of Geometry::positions asks for.
struct ScanDirection {
    bool holes_only = false;   // value 16: positions inside holes of placed parts only
    bool corners_only = false; // bit 3 with limit 1: the first position, from the corners of the
                               // free region without scan rows (the query of the layout search)
    bool by_columns = false;   // bit 2: nearest column first, otherwise nearest row first
    bool from_right = false;   // bit 0
    bool from_top = false;     // bit 1

    ScanDirection(int direction, int limit) {
        holes_only = direction >= 16 && (direction & 16) != 0;

        if (holes_only)
            direction -= 16;

        const int bits = ((direction % 16) + 16) % 16;
        corners_only = (bits & 8) != 0 && limit == 1;
        by_columns = (bits & 4) != 0;
        from_right = (bits & 1) != 0;
        from_top = (bits & 2) != 0;
    }

    /// The point as seen from the corner the scan starts at: smaller comes first.
    GridPoint key(GridPoint p) const {
        if (from_right)
            p.first = -p.first;

        if (from_top)
            p.second = -p.second;

        if (!by_columns)
            std::swap(p.first, p.second);

        return p;
    }

    /// The point back from its place in the order.
    GridPoint point(GridPoint key) const {
        if (!by_columns)
            std::swap(key.first, key.second);

        if (from_right)
            key.first = -key.first;

        if (from_top)
            key.second = -key.second;

        return key;
    }

    /// Sorts the points in the order of the scan.
    void sort(std::vector<GridPoint>& points) const {
        for (GridPoint& p : points)
            p = key(p);

        std::sort(points.begin(), points.end());

        for (GridPoint& p : points)
            p = point(p);

        points.erase(std::unique(points.begin(), points.end()), points.end());
    }
};

/// Open holes of the placed parts that the moving shape fits by its box, the smallest first. A
/// position inside one of them comes before every position on open ground: no larger part can use
/// that room.
class HoleRooms {
    /// A hole a part may lie in.
    struct Room {
        const Path64* ring;
        Point64 offset;
        GridBox box;
        long double area;
    };

    const IntegerShape& moving;
    std::vector<Room> rooms;
    std::vector<size_t> ranks;
    Point64 probe{0, 0}; // a vertex of the moving shape

public:
    explicit HoleRooms(const IntegerShape& shape) : moving(shape) {
        for (size_t i = 0; i < shape.material.size(); ++i)
            if (shape.ring_sign[i] > 0) {
                probe = shape.material[i].front();
                break;
            }
    }

    bool empty() const {
        return rooms.empty();
    }

    /// Adds the holes of a placed part that are large enough.
    void add_holes(const IntegerShape& holder, Point64 offset) {
        for (size_t k = 0; k < holder.open_holes.size(); ++k) {
            const std::array<I, 4>& box = holder.open_boxes[k];

            if (moving.max_x - moving.min_x > box[2] - box[0] ||
                moving.max_y - moving.min_y > box[3] - box[1])
                continue;

            const Path64& ring = holder.material[holder.open_holes[k]];
            const GridBox placed{box[0] + offset.x,
                box[1] + offset.y,
                box[2] + offset.x,
                box[3] + offset.y};
            rooms.push_back(
                {&ring,
                    offset,
                    placed,
                    -static_cast<long double>(twice_area(ring))}
            );
        }
    }

    /// Holes of practically the same size share a rank: among them the scan direction decides, as
    /// on open ground.
    void sort_by_size() {
        std::stable_sort(rooms.begin(), rooms.end(), [](const Room& a, const Room& b) {
            return a.area < b.area;
        });
        ranks.assign(rooms.size() + 1, rooms.size());

        for (size_t i = 0, current = 0; i < rooms.size(); ++i) {
            if (i > 0 && rooms[i].area > rooms[current].area * 1.01L)
                current = i;

            ranks[i] = current;
        }
    }

    /// Rank of the hole a valid position lies in, the number of rooms on open ground. Exact for
    /// valid positions: the box is inside the hole's box, one vertex is inside the hole and nothing
    /// overlaps the holder.
    size_t rank(GridPoint p) const {
        for (size_t i = 0; i < rooms.size(); ++i) {
            const Room& room = rooms[i];

            if (moving.min_x + p.first < room.box.left || moving.max_x + p.first > room.box.right ||
                moving.min_y + p.second < room.box.bottom || moving.max_y + p.second > room.box.top)
                continue;

            const Point64 vertex(
                probe.x + p.first - room.offset.x, probe.y + p.second - room.offset.y
            );

            if (PointInPolygon(vertex, *room.ring) != PointInPolygonResult::IsOutside)
                return ranks[i];
        }

        return ranks[rooms.size()];
    }

    /// Positions in holes first, by the rank of the hole; the order inside a rank and on open
    /// ground stays.
    void sort_holes_first(std::vector<GridPoint>& points, bool holes_only) const {
        if (rooms.empty())
            return;

        std::vector<std::vector<GridPoint>> by_rank(rooms.size() + 1);

        for (const GridPoint& p : points)
            by_rank[rank(p)].push_back(p);

        if (holes_only)
            by_rank[rooms.size()].clear();

        points.clear();

        for (const std::vector<GridPoint>& part : by_rank)
            points.insert(points.end(), part.begin(), part.end());
    }
};

/// An outline that goes into a hole: the moving one into a hole of a fixed shape (`inner_moves`),
/// or a fixed one into a hole of the moving shape.
struct CavityTask {
    const Path64* fixed;
    const Path64* moving;
    Point64 offset; // of the fixed shape
    GridBox range;  // of the moving shape, by the boxes
    bool inner_moves;

    /// The hole is cut out of the no-fit polygon and the inner shape has play in it, so the free
    /// region already yields its places; a few alignments remain as a net for shapes that fit
    /// without play.
    bool covered;

    const Path64& inner() const {
        if (inner_moves)
            return *moving;

        return *fixed;
    }

    const Path64& hole() const {
        if (inner_moves)
            return *fixed;

        return *moving;
    }

    /// From the inner outline to the frame of the hole, with the moving shape at (x, y).
    Point64 shift(I x, I y) const {
        if (inner_moves)
            return Point64(x - offset.x, y - offset.y);

        return Point64(offset.x - x, offset.y - y);
    }
};

/// Indices of the vertices that lie farthest in the eight main directions.
std::array<size_t, 8> extreme_vertices(const Path64& ring) {
    std::array<size_t, 8> extreme{};
    std::array<I, 8> best{};

    for (size_t i = 0; i < ring.size(); ++i) {
        const Point64 q = ring[i];
        const std::array<I, 8> value{q.x,
            -q.x,
            q.y,
            -q.y,
            q.x + q.y,
            -q.x - q.y,
            q.x - q.y,
            q.y - q.x};

        for (size_t k = 0; k < 8; ++k)
            if (i == 0 || value[k] > best[k]) {
                best[k] = value[k];
                extreme[k] = i;
            }
    }

    return extreme;
}

/// Positions that bring a vertex of one outline onto a vertex of the other, for zero-width cavities
/// that boolean polygon output cannot represent. Every proposal is checked independently.
class CavitySearch {
    const IntegerShape& moving;
    std::vector<CavityTask> tasks;

    /// Whether the hole has more room for the shape than rounding and the stand-in of the hole take
    /// away; the stand-in is smaller by up to the tolerance on every side.
    bool has_play(const IntegerShape& holder, const GridBox& hole) const {
        const I slack = static_cast<I>(4 * holder.hole_tolerance);
        const I play_x = hole.width() - (moving.max_x - moving.min_x);
        const I play_y = hole.height() - (moving.max_y - moving.min_y);

        return play_x > hole.width() / 1000 + 4 + slack &&
               play_y > hole.height() / 1000 + 4 + slack;
    }

    /// Proposes places at which the corners of part and hole meet.
    template <class Add>
    void sample(const CavityTask& task, size_t budget, Add add) const {
        const Path64& inner = task.inner();
        const Path64& hole = task.hole();
        const std::array<size_t, 8> extreme = extreme_vertices(inner);
        auto propose = [&](I x, I y) {
            if (!task.range.contains(x, y))
                return;

            // Cheap necessary condition before the exact material test.
            const Point64 shift = task.shift(x, y);

            for (size_t index : extreme)
                if (PointInPolygon(
                        Point64(inner[index].x + shift.x, inner[index].y + shift.y), hole
                    ) == PointInPolygonResult::IsOutside)
                    return;

            add(x, y);
        };
        const Point64 fixed_center = box_of(*task.fixed).center();
        const Point64 moving_center = box_of(*task.moving).center();
        propose(
            fixed_center.x + task.offset.x - moving_center.x,
            fixed_center.y + task.offset.y - moving_center.y
        );
        const size_t combinations = task.fixed->size() * task.moving->size();
        budget = std::min(budget, combinations);

        if (task.covered)
            budget = std::min<size_t>(budget, 64);

        // Evenly spread over all pairs, so that late edges of a contour get their share.
        for (size_t i = 0; i < budget; ++i) {
            const size_t index =
                static_cast<size_t>(static_cast<long double>(i) * combinations / budget);
            const Point64 a = (*task.fixed)[index / task.moving->size()];
            const Point64 b = (*task.moving)[index % task.moving->size()];
            propose(a.x + task.offset.x - b.x, a.y + task.offset.y - b.y);
        }
    }

public:
    explicit CavitySearch(const IntegerShape& shape) : moving(shape) {
    }

    /// The moving shape into the holes of a fixed one.
    void add_holes_of(const IntegerShape& holder, Point64 offset) {
        for (size_t i = 0; i < holder.material.size(); ++i) {
            if (holder.ring_sign[i] >= 0)
                continue;

            const Path64& hole = holder.material[i];
            const GridBox box = box_of(hole);

            if (moving.max_x - moving.min_x > box.width() ||
                moving.max_y - moving.min_y > box.height())
                continue;

            const bool open = std::find(holder.open_holes.begin(), holder.open_holes.end(), i) !=
                              holder.open_holes.end();
            const bool covered = open && has_play(holder, box);
            const GridBox range{box.left + offset.x - moving.min_x,
                box.bottom + offset.y - moving.min_y,
                box.right + offset.x - moving.max_x,
                box.top + offset.y - moving.max_y};

            for (size_t k = 0; k < moving.material.size(); ++k)
                if (moving.ring_sign[k] > 0)
                    tasks.push_back(
                        {&hole,
                            &moving.material[k],
                            offset,
                            range,
                            true,
                            covered}
                    );
        }
    }

    /// A fixed shape into the holes of the moving one.
    void add_holes_around(const IntegerShape& fixed, Point64 offset) {
        for (size_t i = 0; i < moving.material.size(); ++i) {
            if (moving.ring_sign[i] >= 0)
                continue;

            const Path64& hole = moving.material[i];
            const GridBox box = box_of(hole);

            if (fixed.max_x - fixed.min_x > box.width() || fixed.max_y - fixed.min_y > box.height())
                continue;

            const GridBox range{fixed.max_x + offset.x - box.right,
                fixed.max_y + offset.y - box.top,
                fixed.min_x + offset.x - box.left,
                fixed.min_y + offset.y - box.bottom};

            for (size_t k = 0; k < fixed.material.size(); ++k)
                if (fixed.ring_sign[k] > 0)
                    tasks.push_back(
                        {&fixed.material[k],
                            &hole,
                            offset,
                            range,
                            false,
                            false}
                    );
        }
    }

    /// Every cavity gets its share of the samples before one of them gets more. False when stopped.
    template <class Add>
    bool propose(const Stop& stop, Add add) const {
        for (size_t i = 0; i < tasks.size(); ++i) {
            if (stopped(stop))
                return false;

            size_t budget = CAVITY_SAMPLES / tasks.size();

            if (i < CAVITY_SAMPLES % tasks.size())
                ++budget;

            sample(tasks[i], budget, add);
        }

        return true;
    }
};

/// Whether points lie inside a region: ring by ring for the first few, then with EdgeRows.
class RegionTest {
    const Paths64& region;
    std::vector<int> signs;
    std::vector<GridBox> boxes;
    EdgeRows edge_rows;

    /// True when the point lies inside, by counting the rings around it.
    bool inside_by_rings(GridPoint p) const {
        int winding = 0;

        for (size_t i = 0; i < region.size(); ++i) {
            // Outside the box is outside the ring: the many small rings around free pockets cost
            // nothing.
            if (!boxes[i].contains(p.first, p.second))
                continue;

            const PointInPolygonResult location =
                PointInPolygon(Point64(p.first, p.second), region[i]);

            if (location == PointInPolygonResult::IsOn)
                return false;

            if (location == PointInPolygonResult::IsInside)
                winding += signs[i];
        }

        return winding != 0;
    }

public:
    explicit RegionTest(const Paths64& paths) : region(paths) {
        for (const Path64& ring : region) {
            if (twice_area(ring) > 0)
                signs.push_back(1);
            else
                signs.push_back(-1);

            boxes.push_back(box_of(ring));
        }
    }

    /// On the boundary is not inside.
    bool inside(GridPoint p) {
        if (++edge_rows.tested <= LOCATE_BY_ROWS_AFTER)
            return inside_by_rings(p);

        if (edge_rows.bands == 0)
            edge_rows.build(region);

        return edge_rows.locate(p.first, p.second) < 0;
    }
};

/// How a search ended.
enum class Search {
    FOUND,
    NOTHING,
    STOPPED
};
}

Geometry::Geometry(const Problem& p, const Config& c) : impl_(std::make_unique<Impl>(p, c)) {
}

Geometry::~Geometry() = default;

const std::vector<Variant>& Geometry::variants() const {
    return impl_->variants;
}

const std::vector<int>& Geometry::variants_for(int part) const {
    return impl_->by_part.at(part);
}

GeometryStats Geometry::stats() const {
    return {impl_->hits.load(), impl_->misses.load()};
}

bool Geometry::valid(
    int moving,
    Point p,
    const std::vector<Placement>& placed,
    int sheet
) const {
    return impl_->valid(
        moving,
        quantize(p.x, impl_->config.scale),
        quantize(p.y, impl_->config.scale),
        placed,
        sheet
    );
}

bool Geometry::fills_holes() const {
    for (size_t i = 0; i < impl_->variants.size(); ++i)
        if (!impl_->shapes[i]->open_holes.empty())
            return true;

    return false;
}

bool Geometry::in_hole(
    int moving,
    Point p,
    const std::vector<Placement>& placed,
    int sheet
) const {
    const Impl& g = *impl_;
    const auto& shape = *g.shapes.at(moving);
    const I x = quantize(p.x, g.config.scale);
    const I y = quantize(p.y, g.config.scale);
    Point64 probe(0, 0);

    for (size_t mi = 0; mi < shape.material.size(); ++mi)
        if (shape.ring_sign[mi] > 0) {
            probe = shape.material[mi].front();
            break;
        }

    for (const Placement& other : placed)
        if (other.sheet == sheet) {
            const auto& holder = *g.shapes.at(other.variant);
            const I ox = quantize(other.x, g.config.scale);
            const I oy = quantize(other.y, g.config.scale);

            for (size_t k = 0; k < holder.open_holes.size(); ++k) {
                const auto& box = holder.open_boxes[k];

                if (shape.min_x + x < box[0] + ox || shape.max_x + x > box[2] + ox ||
                    shape.min_y + y < box[1] + oy || shape.max_y + y > box[3] + oy)
                    continue;

                if (PointInPolygon(
                        Point64(probe.x + x - ox, probe.y + y - oy),
                        holder.material[holder.open_holes[k]]
                    ) != PointInPolygonResult::IsOutside)
                    return true;
            }
        }

    return false;
}

/// One call of Geometry::positions.
struct Geometry::Impl::PositionSearch {
    Impl& g;
    const int moving;
    const std::vector<Placement>& placed;
    const int sheet;
    const int limit;
    const Stop& stop;
    const ScanDirection scan;
    const IntegerShape& shape;
    const Bounds& bounds;
    const GridBox range; // of the positions, by the box of the shape
    std::vector<std::pair<int, Point64>> obstacles;
    HoleRooms rooms;
    std::shared_ptr<const StockRegion> stock;
    Paths64 forbidden;
    std::set<GridPoint> cavity_points;
    std::vector<GridPoint> candidates; // in the order of the scan
    std::optional<RegionTest> forbidden_test;
    std::map<GridPoint, bool> validity;
    PacedStop paced;
    std::vector<GridPoint> selected;

    PositionSearch(
        Impl& geometry,
        int moving,
        const std::vector<Placement>& placed,
        int sheet,
        int direction,
        int limit,
        const Stop& stop
    )
        : g(geometry),
          moving(moving),
          placed(placed),
          sheet(sheet),
          limit(limit),
          stop(stop),
          scan(direction, limit),
          shape(*geometry.shapes.at(moving)),
          bounds(geometry.variants.at(moving).bounds),
          range(position_range()),
          rooms(shape),
          paced{stop} {
    }

    /// All steps; returns the places in the order in which they should be tried.
    std::vector<Point> run() {
        if (range.left > range.right || range.bottom > range.top)
            return {};

        collect_obstacles();

        if (scan.holes_only && rooms.empty())
            return {};

        if (!find_forbidden() || !propose())
            return {};

        scan.sort(candidates);
        rooms.sort_holes_first(candidates, scan.holes_only);
        forbidden_test.emplace(forbidden);

        if (scan.corners_only)
            select_corner();
        else if (select_first() && limit > 1)
            select_more();

        return result();
    }

private:
    /// The range in which the part lies on the sheet.
    GridBox position_range() const {
        const double scale = g.config.scale;
        GridBox box;
        box.left = std::max(-shape.min_x, static_cast<I>(std::ceil(-bounds.min_x * scale - 1e-5)));
        box.right = std::min(
            g.width - shape.max_x,
            static_cast<I>(std::floor((g.source_width - bounds.max_x) * scale + 1e-5))
        );
        box.bottom =
            std::max(-shape.min_y, static_cast<I>(std::ceil(-bounds.min_y * scale - 1e-5)));
        box.top = std::min(
            g.height - shape.max_y,
            static_cast<I>(std::floor((g.source_height - bounds.max_y) * scale + 1e-5))
        );

        return box;
    }

    /// The placed parts of the sheet and its keep-outs.
    void collect_obstacles() {
        for (const Placement& p : placed)
            if (p.sheet == sheet)
                obstacles.push_back(
                    {p.variant, {quantize(p.x, g.config.scale), quantize(p.y, g.config.scale)}}
                );

        for (const std::pair<int, Point64>& obstacle : obstacles)
            rooms.add_holes(*g.shapes[obstacle.first], obstacle.second);

        rooms.sort_by_size();
    }

    /// The region the reference point must stay out of. Adds the keep-outs of the sheet to the
    /// obstacles. False when stopped.
    bool find_forbidden() {
        stock = g.stock_region(moving, stop);

        if (!stock)
            return false;

        forbidden = stock->region;
        std::vector<std::pair<int, Point64>> fixed;

        for (size_t d = g.variants.size() + stock->covered; d < g.shapes.size(); ++d)
            fixed.push_back({static_cast<int>(d), {0, 0}});

        fixed.insert(fixed.end(), obstacles.begin(), obstacles.end());

        if (!g.ground.empty()) {
            for (size_t d : g.islands)
                obstacles.push_back({static_cast<int>(d), {0, 0}});
        } else {
            for (size_t d = g.variants.size(); d < g.shapes.size(); ++d)
                obstacles.push_back({static_cast<int>(d), {0, 0}});
        }

        return g.forbidden(
                   moving,
                   fixed,
                   forbidden,
                   stop
               ) &&
               !stopped(stop);
    }

    /// Fills `candidates`, unsorted. False when stopped.
    bool propose() {
        Proposals proposals{range.left,
            range.right,
            range.bottom,
            range.top, {}};
        proposals.add(range.left, range.bottom);
        proposals.add(range.right, range.bottom);
        proposals.add(range.left, range.top);
        proposals.add(range.right, range.top);

        if (scan.corners_only)
            propose_corners(forbidden, proposals);
        else if (!propose_rows(proposals))
            return false;

        if (!propose_cavities(proposals))
            return false;

        candidates = std::move(proposals.points);

        return true;
    }

    /// Proposes places on rows through the free region.
    bool propose_rows(Proposals& proposals) const {
        const Path64 box{{range.left, range.bottom}, {range.right, range.bottom},
            {range.right, range.top}, {range.left, range.top}};
        const Paths64 feasible = Difference(Paths64{box}, forbidden, FillRule::NonZero);
        const double step = std::max(g.config.scan_step, 1 / g.config.scale);

        return propose_scan_rows(
            feasible,
            forbidden,
            std::max<I>(1, quantize(step, g.config.scale)),
            stock->smooth,
            stop,
            proposals
        );
    }

    /// Proposes places in holes and between parts that touch.
    bool propose_cavities(Proposals& proposals) {
        CavitySearch cavities(shape);

        for (const std::pair<int, Point64>& obstacle : obstacles) {
            if (stopped(stop))
                return false;

            cavities.add_holes_of(*g.shapes[obstacle.first], obstacle.second);
        }

        for (const std::pair<int, Point64>& obstacle : obstacles) {
            if (stopped(stop))
                return false;

            cavities.add_holes_around(*g.shapes[obstacle.first], obstacle.second);
        }

        return cavities.propose(stop, [&](I x, I y) {
            if (range.contains(x, y)) {
                cavity_points.emplace(x, y);
                proposals.add(x, y);
            }
        });
    }

    /// True when the part can lie there; every answer is kept.
    bool valid(GridPoint p) {
        const std::map<GridPoint, bool>::const_iterator known = validity.find(p);

        if (known != validity.end())
            return known->second;

        // The forbidden region does not know cavities without width.
        const bool allowed = cavity_points.count(p) || !forbidden_test->inside(p);
        const bool answer = allowed && g.valid(
                                           moving,
                                           p.first,
                                           p.second,
                                           placed,
                                           sheet
                                       );
        validity.emplace(p, answer);

        return answer;
    }

    /// A corner that came out of a rounded intersection can overlap by a grid unit; its eight grid
    /// neighbours repair that.
    bool select_neighbour(GridPoint p) {
        for (I dy = -1; dy <= 1; ++dy)
            for (I dx = -1; dx <= 1; ++dx) {
                const GridPoint q{p.first + dx, p.second + dy};

                if ((dx || dy) && range.contains(q.first, q.second) && valid(q)) {
                    selected.push_back(q);
                    return true;
                }
            }

        return false;
    }

    /// Chooses the first places in the order of the scan.
    void select_corner() {
        for (const GridPoint& p : candidates) {
            if (paced())
                return;

            if (valid(p)) {
                selected.push_back(p);
                return;
            }

            if (!cavity_points.count(p) && select_neighbour(p))
                return;
        }
    }

    /// The first valid candidate of the scan. False without one.
    bool select_first() {
        for (const GridPoint& p : candidates) {
            if (paced())
                return false;

            if (valid(p)) {
                selected.push_back(p);
                return true;
            }
        }

        return false;
    }

    /// Chooses more places, spread over the sheet.
    void select_more();

    std::vector<Point> result() const {
        std::vector<Point> points;

        for (const GridPoint& p : selected)
            points.push_back({p.first / g.config.scale, p.second / g.config.scale});

        return points;
    }
};

/// More positions after the first, by four orders in turn: the scan, the scan by columns, the least
/// growth of the used box, and the farthest from the chosen ones. Only the first few of each order
/// are looked at, so it is made on demand.
struct Geometry::Impl::SpreadOrders {
    /// Orders by which further places are chosen.
    enum Order {
        SCAN,
        COLUMNS,
        ENVELOPE,
        FARTHEST
    };

    const PositionSearch& search;
    const std::vector<GridPoint>& candidates;
    OnDemand<std::tuple<size_t, I, I>> columns;
    OnDemand<long double> envelope;
    OnDemand<long double> farthest;
    long double used_x = 0;
    long double used_y = 0;

    /// Squared distance of every candidate to the nearest chosen position.
    std::vector<long double> closest;
    size_t measured = 0;

    explicit SpreadOrders(const PositionSearch& positions)
        : search(positions),
          candidates(positions.candidates),
          closest(positions.candidates.size(), std::numeric_limits<long double>::max()) {
        const Impl& g = search.g;

        for (const Placement& p : search.placed) {
            if (p.sheet != search.sheet)
                continue;

            const Bounds& box = g.variants[p.variant].bounds;
            used_x = std::max(used_x, static_cast<long double>((p.x + box.max_x) * g.config.scale));
            used_y = std::max(used_y, static_cast<long double>((p.y + box.max_y) * g.config.scale));
        }
    }

    /// Brings the distances up to date with the chosen positions and prepares the order.
    void prepare(Order order) {
        measure();
        const size_t count = candidates.size();

        if (order == COLUMNS && columns.empty())
            columns.fill(count, [&](size_t i) {
                return column_key(candidates[i]);
            });

        if (order == ENVELOPE && envelope.empty())
            envelope.fill(count, [&](size_t i) {
                return envelope_area(candidates[i]);
            });

        if (order == FARTHEST)
            farthest.fill(count, [&](size_t i) {
                return -closest[i];
            });
    }

    /// Index of the i-th candidate in this order.
    size_t at(Order order, size_t i) {
        switch (order) {
            case COLUMNS:
                return columns.at(i);
            case ENVELOPE:
                return envelope.at(i);
            case FARTHEST:
                return farthest.at(i);
            default:
                return i;
        }
    }

private:
    /// Updates the distance of every place to the chosen ones.
    void measure() {
        for (; measured < search.selected.size(); ++measured) {
            const GridPoint q = search.selected[measured];

            for (size_t i = 0; i < candidates.size(); ++i) {
                const long double x = static_cast<long double>(candidates[i].first - q.first);
                const long double y = static_cast<long double>(candidates[i].second - q.second);
                closest[i] = std::min(closest[i], x * x + y * y);
            }
        }
    }

    /// Crosswise to the scan: its columns if the scan goes by rows.
    std::tuple<size_t, I, I> column_key(GridPoint p) const {
        const GridPoint key = search.scan.key(p);
        size_t rank = 0;

        if (!search.rooms.empty())
            rank = search.rooms.rank(p);

        return std::make_tuple(rank, key.second, key.first);
    }

    long double envelope_area(GridPoint p) const {
        const double scale = search.g.config.scale;
        const long double right = static_cast<long double>(p.first) + search.bounds.max_x * scale;
        const long double top = static_cast<long double>(p.second) + search.bounds.max_y * scale;

        return std::max(used_x, right) * std::max(used_y, top);
    }
};

void Geometry::Impl::PositionSearch::select_more() {
    SpreadOrders orders(*this);
    const long double separation = std::max<long double>(
        1, std::min(shape.max_x - shape.min_x, shape.max_y - shape.min_y) * .05L
    );

    // The first candidate of the order that is valid and new. `apart`: at some distance from the
    // chosen positions.
    auto select_next = [&](SpreadOrders::Order order, bool apart) {
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (paced())
                return Search::STOPPED;

            const size_t k = orders.at(order, i);
            const GridPoint p = candidates[k];

            if (apart && orders.closest[k] < separation * separation) {
                if (order == SpreadOrders::FARTHEST)
                    break; // the others are nearer still

                continue;
            }

            if (std::find(selected.begin(), selected.end(), p) == selected.end() && valid(p)) {
                selected.push_back(p);
                return Search::FOUND;
            }
        }

        return Search::NOTHING;
    };

    for (int slot = 1; slot < limit && !stopped(stop); ++slot) {
        const SpreadOrders::Order order = static_cast<SpreadOrders::Order>(slot % 4);
        orders.prepare(order);
        // The distance is a preference, never a reason to lose narrow fits.
        Search found = select_next(order, true);

        if (found == Search::NOTHING)
            found = select_next(order, false);

        if (found != Search::FOUND)
            return;
    }
}

std::vector<Point> Geometry::positions(
    int moving,
    const std::vector<Placement>& placed,
    int sheet,
    int direction,
    int limit,
    const Stop& stop
) {
    if (limit <= 0 || stopped(stop))
        return {};

    return Impl::PositionSearch(
        *impl_,
        moving,
        placed,
        sheet,
        direction,
        limit,
        stop
    )
        .run();
}
}
