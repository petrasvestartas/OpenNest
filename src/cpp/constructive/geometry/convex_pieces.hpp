// Outlines cut into convex pieces: ears for simple ones, a sweep for the others.
#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "grid_outlines.hpp"

namespace constructive {

/// Turn at vertex i of a ring: positive to the left, 0 straight.
inline int turn_at(const Path64& ring, size_t i) {
    const size_t n = ring.size();

    return orient(ring[(i + n - 1) % n], ring[i], ring[(i + 1) % n]);
}

/// Can the triangle at vertex i be cut off: is it convex, with no other vertex in it?
inline bool is_ear(const Path64& ring, size_t i) {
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
inline Paths64 triangulate_simple(Path64 ring) {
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
inline I edge_height(const SweepEdge& e, I x, int side) {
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

/// Cuts the area inside rings (holes run the other way round) into convex pieces with a vertical
/// cut at every vertex. A cut that meets an edge between two grid points is rounded away from the
/// material: the pieces cover all of it and at most one grid unit more. Rings may touch. Where they
/// cross, the strip between two cuts is covered by one larger piece.
inline Paths64 trapezoids(const Paths64& rings) {
    return Sweep(rings).run();
}

} // namespace constructive
