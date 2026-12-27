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

// Which way a, b, c turn: 1 left, -1 right, 0 straight. Exact at every size a coordinate can have
// here.
int orient(Point64 a, Point64 b, Point64 c) {
    return CrossProductSign(a, b, c);
}

bool on_segment(Point64 a, Point64 b, Point64 p) {
    return orient(a, b, p) == 0 && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) &&
           p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
}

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

Paths64 translate(const Paths64& paths, I x, I y) {
    Paths64 out = paths;

    for (Clipper2Lib::Path64& p : out)
        for (Clipper2Lib::Point64& v : p) {
            v.x += x;
            v.y += y;
        }

    return out;
}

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

Paths64 merge_convex(Paths64 pieces) {
    for (int round = 0; round < 32; ++round) {
        std::map<std::pair<I, I>, std::vector<size_t>> vertex_owners;

        for (size_t i = 0; i < pieces.size(); ++i)
            for (Clipper2Lib::Point64 p : pieces[i])
                vertex_owners[{p.x, p.y}].push_back(i);

        std::vector<bool> used(pieces.size(), false);
        Paths64 next;
        size_t merged = 0;

        for (size_t i = 0; i < pieces.size(); ++i)
            if (!used[i]) {
                std::set<size_t> neighbors;

                for (Clipper2Lib::Point64 p : pieces[i])
                    for (std::size_t j : vertex_owners[{p.x, p.y}])
                        if (j != i && !used[j])
                            neighbors.insert(j);

                Path64 joined;
                size_t chosen = pieces.size();

                for (std::size_t j : neighbors) {
                    Path64 vertices = pieces[i];
                    vertices.insert(vertices.end(), pieces[j].begin(), pieces[j].end());
                    Path64 h = hull(std::move(vertices));
                    long double expected = twice_area(pieces[i]) + twice_area(pieces[j]);

                    // Floating area is only a cheap rejection. Integer Boolean difference
                    // proves no material was added before accepting a convex merge.
                    if (std::abs(twice_area(h) - expected) >
                        std::max<long double>(1, std::abs(expected) * 1e-14L))
                        continue;

                    if (has_area(
                            Difference(Paths64{h}, Paths64{pieces[i], pieces[j]}, FillRule::NonZero)
                        ))
                        continue;

                    joined = std::move(h);
                    chosen = j;
                    break;
                }

                used[i] = true;

                if (chosen < pieces.size()) {
                    used[chosen] = true;
                    ++merged;
                    next.push_back(std::move(joined));
                } else
                    next.push_back(std::move(pieces[i]));
            }

        pieces = std::move(next);

        if (!merged)
            break;
    }

    return pieces;
}

Paths64 triangulate_simple(Path64 ring) {
    // Preserve source vertices rather than rounding intersections at trapezoid seams.
    bool removed = true;

    while (removed && ring.size() > 3) {
        removed = false;

        for (size_t i = 0; i < ring.size(); ++i)
            if (orient(
                    ring[(i + ring.size() - 1) % ring.size()], ring[i], ring[(i + 1) % ring.size()]
                ) == 0) {
                ring.erase(ring.begin() + i);
                removed = true;
                break;
            }
    }

    Paths64 triangles;

    while (ring.size() > 3) {
        bool ear = false;

        for (size_t i = 0; i < ring.size(); ++i) {
            size_t before = (i + ring.size() - 1) % ring.size();
            size_t after = (i + 1) % ring.size();
            Clipper2Lib::Point64 a = ring[before];
            Clipper2Lib::Point64 b = ring[i];
            Clipper2Lib::Point64 c = ring[after];

            if (orient(a, b, c) <= 0)
                continue;

            bool contains = false;

            for (size_t j = 0; j < ring.size(); ++j)
                if (j != before && j != i && j != after) {
                    Clipper2Lib::Point64 q = ring[j];

                    if (q.x < std::min(
                                  {a.x,
                                      b.x,
                                      c.x}
                              ) ||
                        q.x > std::max({a.x, b.x, c.x}) ||
                        q.y < std::min(
                                  {a.y,
                                      b.y,
                                      c.y}
                              ) ||
                        q.y > std::max({a.y, b.y, c.y}))
                        continue;

                    if (orient(a, b, q) >= 0 && orient(b, c, q) >= 0 && orient(c, a, q) >= 0) {
                        contains = true;
                        break;
                    }
                }

            if (contains)
                continue;

            triangles.push_back({a, b, c});
            ring.erase(ring.begin() + i);
            ear = true;
            break;
        }

        if (!ear)
            return {};
    }

    if (ring.size() == 3)
        triangles.push_back(ring);

    return triangles;
}

// An edge of a ring from its left end `a` to its right end `b`; sign +1 when the ring runs from `a`
// to `b`.
struct SweepEdge {
    Point64 a;
    Point64 b;
    int sign;
};

// Height of an edge at a whole x, rounded down (side -1) or up (side +1). Exact: the division only
// gives the first guess.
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
}

// Cuts the area inside rings (holes run the other way round) into convex pieces with a vertical cut
// at every vertex. A cut that meets an edge between two grid points is rounded away from the
// material: the pieces cover all of it and at most one grid unit more. Rings may touch. Where they
// cross, the strip between two cuts is covered by one larger piece.
Paths64 trapezoids(const Paths64& rings) {
    std::vector<SweepEdge> edges;
    std::vector<I> cuts;

    for (const Clipper2Lib::Path64& ring : rings)
        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const Clipper2Lib::Point64 a = ring[j];
            const Clipper2Lib::Point64 b = ring[i];
            cuts.push_back(a.x);

            if (a.x < b.x)
                edges.push_back({a, b, 1});
            else if (a.x > b.x)
                edges.push_back({b, a, -1});
        }

    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    std::stable_sort(edges.begin(), edges.end(), [](const auto& e, const auto& f) {
        return e.a.x < f.a.x;
    });
    Paths64 out;
    auto emit = [&](Path64 corners) {
        corners = hull(std::move(corners));

        if (corners.size() >= 3)
            out.push_back(std::move(corners));
    };

    struct Strip {
        size_t low;
        size_t high;
        I x;
    }; // the material between two edges, from x on

    auto finish = [&](const Strip& s, I x) {
        Path64 corners;

        for (I at : {s.x, x}) {
            corners.emplace_back(at, edge_height(edges[s.low], at, -1));
            corners.emplace_back(at, edge_height(edges[s.high], at, 1));
        }

        emit(std::move(corners));
    };
    std::vector<Strip> open;
    std::vector<Strip> next;
    std::vector<size_t> active;
    std::vector<std::pair<long double, size_t>> order;
    size_t entering = 0;

    for (size_t k = 0; k + 1 < cuts.size(); ++k) {
        const I x0 = cuts[k];
        const I x1 = cuts[k + 1];
        active.erase(
            std::remove_if(
                active.begin(), active.end(),
                [&](size_t e) {
                    return edges[e].b.x <= x0;
                }
            ),
            active.end()
        );

        for (; entering < edges.size() && edges[entering].a.x <= x0; ++entering)
            active.push_back(entering);

        order.clear();
        next.clear();

        for (size_t e : active) {
            const auto& [a, b, sign] = edges[e];
            order.emplace_back(a.y + (x0 - a.x + (x1 - x0) * 0.5L) * (b.y - a.y) / (b.x - a.x), e);
        }

        std::sort(order.begin(), order.end());
        // A strip of material ends where as many edges of either sense lie below: nothing lies
        // between two strips.
        int winding = 0;

        for (size_t i = 0, first = 0; i < order.size(); ++i) {
            winding += edges[order[i].second].sign;

            if (winding)
                continue;

            bool ordered = true; // the edges do not cross inside the strip

            for (size_t j = first; j < i; ++j)
                for (I x : {x0, x1})
                    ordered = ordered && edge_height(edges[order[j].second], x, 1) <=
                                             edge_height(edges[order[j + 1].second], x, -1);

            if (ordered)
                next.push_back({order[first].second, order[i].second, x0});
            else {
                Path64 corners;

                for (size_t j = first; j <= i; ++j)
                    for (I x : {x0, x1})
                        for (int side : {-1, 1})
                            corners.emplace_back(x, edge_height(edges[order[j].second], x, side));

                emit(std::move(corners));
            }

            first = i + 1;
        }

        for (const Strip& s : open) {
            auto same = std::find_if(next.begin(), next.end(), [&](const Strip& n) {
                return n.low == s.low && n.high == s.high;
            });

            if (same != next.end())
                same->x = s.x;
            else
                finish(s, x0);
        }

        open.swap(next);
    }

    for (const Strip& s : open)
        finish(s, cuts.back());

    return out;
}

namespace {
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

// Outer simplification of a counter-clockwise ring: the result contains the ring and leaves it by
// at most `tolerance`. Straight edges and every corner between a convex and a concave stretch are
// kept exactly. A concave run of vertices is shortened with chords, which lie outside the
// material; a convex run with the intersection points of edges that are kept, which lie outside
// too. Nothing is inflated, so a notch stays open at any width and straight contacts stay exact.
// The caller checks containment. Empty when the ring is too small to gain anything.
Path64 simplify_outward(const Path64& ring, double tolerance) {
    using L = long double;
    const size_t n = ring.size();

    if (n < 8 || !(tolerance > 0))
        return {};

    std::vector<int> type(n);

    for (size_t i = 0; i < n; ++i)
        type[i] =
            orient(ring[(i + n - 1) % n], ring[i], ring[(i + 1) % n]); // +1 convex, -1 concave

    // Anchors stay: the first and the last vertex of every run of equal turns.
    std::vector<size_t> anchors;

    for (size_t i = 0; i < n; ++i)
        if (type[i] == 0 || type[i] != type[(i + n - 1) % n] || type[i] != type[(i + 1) % n])
            anchors.push_back(i);

    if (anchors.empty())
        anchors.push_back(0);

    if (anchors.size() == 1)
        anchors.push_back((anchors.front() + n / 2) % n);

    std::sort(anchors.begin(), anchors.end());
    Path64 out;

    for (size_t a = 0; a < anchors.size(); ++a) {
        const size_t p = anchors[a];
        const size_t q = anchors[(a + 1) % anchors.size()];
        const size_t edges = (q + n - p) % n; // edges of the chain from p to q
        const auto point = [&](size_t j) {
            return ring[(p + j) % n];
        };
        out.push_back(point(0));

        if (edges < 2)
            continue;

        if (type[(p + 1) % n] < 0) {
            // Concave run: every chord between two of its vertices lies outside the material.
            Path64 chain;

            for (size_t j = 0; j <= edges; ++j)
                chain.push_back(point(j));

            const auto simple = RamerDouglasPeucker(chain, tolerance);

            for (size_t j = 1; j + 1 < simple.size(); ++j)
                out.push_back(simple[j]);

            continue;
        }

        // Convex run: edge `cur` is kept and joined to the farthest later edge whose line meets
        // it within the tolerance of the vertices that are cut off.
        const auto corner = [&](size_t cur, size_t m, Point64& result) {
            const Point64 a0 = point(cur);
            const Point64 a1 = point(cur + 1);
            const Point64 b0 = point(m);
            const Point64 b1 = point(m + 1);

            if (m == cur + 1) {
                result = a1;
                return true;
            }

            const L d1x = static_cast<L>(a1.x - a0.x);
            const L d1y = static_cast<L>(a1.y - a0.y);
            const L d2x = static_cast<L>(b1.x - b0.x);
            const L d2y = static_cast<L>(b1.y - b0.y);
            const L cross = d1x * d2y - d1y * d2x;
            const L dot = d1x * d2x + d1y * d2y;
            const L l1 = std::sqrt(d1x * d1x + d1y * d1y);
            const L l2 = std::sqrt(d2x * d2x + d2y * d2y);

            if (!(cross > 0) || !(l1 > 0) || !(l2 > 0))
                return false;

            if (dot < 0 && cross < 0.5L * l1 * l2)
                return false; // the two edges turn by more than 150 degrees

            const L wx = static_cast<L>(b0.x - a1.x);
            const L wy = static_cast<L>(b0.y - a1.y);
            const L lambda = (wx * d2y - wy * d2x) / cross;
            const L mu = (d1x * wy - d1y * wx) / cross;

            if (lambda < 0 || mu < 0)
                return false;

            const L qx = a1.x + lambda * d1x;
            const L qy = a1.y + lambda * d1y;
            // The new corner is the point of the result that lies farthest from the ring; every
            // edge that is cut off must also point between the two kept edges.
            L nearest = std::numeric_limits<L>::infinity();

            for (size_t j = cur + 1; j < m; ++j) {
                const Point64 u = point(j);
                const Point64 v = point(j + 1);
                const L ex = static_cast<L>(v.x - u.x);
                const L ey = static_cast<L>(v.y - u.y);

                if (!(d1x * ey - d1y * ex > 0) || !(ex * d2y - ey * d2x > 0))
                    return false;

                const L length2 = ex * ex + ey * ey;
                L t;

                if (length2 > 0)
                    t = ((qx - u.x) * ex + (qy - u.y) * ey) / length2;
                else
                    t = 0;

                t = std::min<L>(1, std::max<L>(0, t));
                const L dx = qx - (u.x + t * ex);
                const L dy = qy - (u.y + t * ey);
                nearest = std::min(nearest, dx * dx + dy * dy);
            }

            if (nearest > static_cast<L>(tolerance) * tolerance)
                return false;

            // Rounding must not move the corner into the material. The nearest grid point that is
            // not inside either kept edge keeps a straight edge exactly where it is.
            const I rx = static_cast<I>(std::llround(qx));
            const I ry = static_cast<I>(std::llround(qy));
            L closest = std::numeric_limits<L>::infinity();

            for (I dy = -1; dy <= 1; ++dy)
                for (I dx = -1; dx <= 1; ++dx) {
                    const Point64 grid(rx + dx, ry + dy);

                    if (orient(a0, a1, grid) > 0 || orient(b0, b1, grid) > 0)
                        continue;

                    const L ex = grid.x - qx;
                    const L ey = grid.y - qy;
                    const L d = ex * ex + ey * ey;

                    if (d < closest) {
                        closest = d;
                        result = grid;
                    }
                }

            if (closest < std::numeric_limits<L>::infinity())
                return true;

            // Otherwise one and a half grid units outward from both kept edges.
            const L bx = d1y / l1 + d2y / l2;
            const L by = -d1x / l1 - d2x / l2;
            const L b2 = bx * bx + by * by;
            result = Point64(
                static_cast<I>(std::llround(qx + 3 * bx / b2)),
                static_cast<I>(std::llround(qy + 3 * by / b2))
            );

            return true;
        };
        size_t cur = 0;

        while (cur + 1 < edges) {
            size_t best = cur + 1;
            Point64 joint = point(cur + 1);

            // Galloping search for the farthest edge that can be joined.
            for (size_t step = 1;; step *= 2) {
                const size_t m = std::min(edges - 1, cur + 1 + step);
                Point64 candidate;

                if (m > best && corner(cur, m, candidate)) {
                    best = m;
                    joint = candidate;

                    if (m == edges - 1)
                        break;

                    continue;
                }

                size_t low = best;
                size_t high = m; // `low` can be joined, `high` cannot (or equals `low`)

                while (high > low + 1) {
                    const size_t middle = (low + high) / 2;

                    if (corner(cur, middle, candidate)) {
                        low = middle;
                        joint = candidate;
                    } else
                        high = middle;
                }

                best = low;
                break;
            }

            out.push_back(joint);
            cur = best;
        }
    }

    out.erase(std::unique(out.begin(), out.end()), out.end());

    while (out.size() > 1 && out.front() == out.back())
        out.pop_back();

    return out;
}

// A ring of the free area of a sheet (free ground on its left) with fewer points and never more
// ground: first chords past points that lie on the far side of them, within `tolerance`, then the
// stretches that bulge into the sheet as simplify_outward does it. The first step also takes out
// the points that lie a grid unit off an edge where keep-out pieces meet.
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

// The points where a curve just goes on: it turns by less than a fifth of a radian and is not at
// its lowest, highest, leftmost or rightmost point.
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

struct IntegerShape {
    Paths64 material;
    Paths64 bulk;
    I min_x = 0;
    I min_y = 0;
    I max_x = 0;
    I max_y = 0;
    std::vector<signed char>
        // per material ring: +1 counter-clockwise (outline), -1 clockwise (hole), 0 without area
        ring_sign;
    mutable std::once_flag decompose_once;
    mutable Paths64 convex;
    // Holes that another part of the job fits into (set by Geometry): indices into `material` and
    // their boxes.
    std::vector<size_t> open_holes;
    std::vector<std::array<I, 4>> open_boxes;
    // open holes are cut out as stand-ins that lie inside them by at most this, grid units; 0:
    // exactly
    double hole_tolerance = 0;
    mutable std::once_flag hollow_once;
    mutable Paths64 hollow;

    explicit IntegerShape(Paths64 p, double proxy_tolerance = 0, bool outward = false)
        : material(std::move(p)) {
        min_x = min_y = std::numeric_limits<I>::max();
        max_x = max_y = std::numeric_limits<I>::min();

        for (const Clipper2Lib::Path64& r : material)
            for (Clipper2Lib::Point64 q : r) {
                min_x = std::min(min_x, q.x);
                max_x = std::max(max_x, q.x);
                min_y = std::min(min_y, q.y);
                max_y = std::max(max_y, q.y);
            }

        for (const Clipper2Lib::Path64& r : material) {
            const long double area = twice_area(r);
            ring_sign.push_back(area > 0 ? 1 : area < 0 ? -1 : 0);
        }

        for (const Clipper2Lib::Path64& r : material)
            if (twice_area(r) > 0) {
                Paths64 candidate{r};

                if (proxy_tolerance > 0) {
                    const std::size_t split = r.size() / 2;
                    Path64 one(r.begin(), r.begin() + split + 1);
                    Path64 two(r.begin() + split, r.end());
                    two.push_back(r.front());
                    one = RamerDouglasPeucker(one, proxy_tolerance);
                    two = RamerDouglasPeucker(two, proxy_tolerance);
                    one.pop_back();
                    two.pop_back();
                    one.insert(one.end(), two.begin(), two.end());
                    Clipper2Lib::Path64 simple = std::move(one);

                    // Inflation has no speed benefit for already simple outlines and
                    // would unnecessarily discard exact rectangle/triangle contacts.
                    if (simple.size() >= 3 && simple.size() + 2 < r.size()) {
                        Paths64 expanded = InflatePaths(
                            Paths64{simple},
                            proxy_tolerance + 2,
                            JoinType::Miter,
                            EndType::Polygon
                        );

                        if (!expanded.empty() &&
                            !has_area(Difference(Paths64{r}, expanded, FillRule::NonZero)))
                            candidate = std::move(expanded);
                    }

                    if (outward) {
                        // One-sided outline: preferred unless it keeps far more vertices than the
                        // inflated one (an outline whose turns alternate gains nothing from it).
                        size_t inflated = 0;

                        for (const Clipper2Lib::Path64& ring : candidate)
                            inflated += ring.size();

                        const Path64 outer = simplify_outward(r, proxy_tolerance);

                        if (outer.size() >= 3 && outer.size() + 2 < r.size() &&
                            outer.size() <= 2 * inflated + 8) {
                            Paths64 cleaned = Union(Paths64{outer}, FillRule::NonZero);

                            if (cleaned.size() == 1 && twice_area(cleaned.front()) > 0 &&
                                !has_area(Difference(Paths64{r}, cleaned, FillRule::NonZero)))
                                candidate = std::move(cleaned);
                        }
                    }
                }

                bulk.insert(bulk.end(), candidate.begin(), candidate.end());
            }
    }

    // A shape that is an exact quarter-turn copy of another keeps that shape's bulk outline.
    IntegerShape(Paths64 p, Paths64 turned_bulk, int)
        : material(std::move(p)), bulk(std::move(turned_bulk)) {
        for (const Clipper2Lib::Path64& r : material) {
            const long double area = twice_area(r);
            ring_sign.push_back(area > 0 ? 1 : area < 0 ? -1 : 0);
        }

        min_x = min_y = std::numeric_limits<I>::max();
        max_x = max_y = std::numeric_limits<I>::min();

        for (const Clipper2Lib::Path64& r : material)
            for (Clipper2Lib::Point64 q : r) {
                min_x = std::min(min_x, q.x);
                max_x = std::max(max_x, q.x);
                min_y = std::min(min_y, q.y);
                max_y = std::max(max_y, q.y);
            }
    }

    // Convex pieces of the bulk outline without these holes (clockwise rings).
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

    const Paths64& pieces() const {
        std::call_once(decompose_once, [this] {
            if (bulk.size() == 1) {
                bool is_convex = true;
                const Clipper2Lib::Path64& r = bulk.front();
                for (size_t i = 0; i < r.size(); ++i)
                    if (orient(r[i], r[(i + 1) % r.size()], r[(i + 2) % r.size()]) < 0) {
                        is_convex = false;
                        break;
                    }
                if (is_convex) {
                    convex.push_back(hull(r));
                    return;
                }
                Paths64 triangles = triangulate_simple(r);
                if (!triangles.empty()) {
                    convex = merge_convex(std::move(triangles));
                    return;
                }
            }
            convex = cut({});
        });
        return convex;
    }

    // Convex pieces of the bulk outline without the open holes. The no-fit polygon made from them
    // leaves the places inside these holes free, so they are found like any other free place:
    // against the hole's edge and against the parts that already lie in the hole.
    const Paths64& hollow_pieces() const {
        std::call_once(hollow_once, [this] {
            Paths64 holes;
            for (size_t index : open_holes) {
                // A hole with many points is cut out as a simpler ring inside it that keeps its
                // notches and curves, like the outlines: the no-fit polygon costs by the number of
                // convex pieces.
                const Path64& hole = material[index];
                Path64 inner;

                if (hole_tolerance > 0)
                    inner = simplify_outward(hole, hole_tolerance);
                else
                    inner = Path64{};

                bool use = inner.size() >= 3 && inner.size() + 2 < hole.size();
                if (use) {
                    Path64 forward(inner.rbegin(), inner.rend());
                    Path64 exact(hole.rbegin(), hole.rend());
                    Paths64 cleaned = Union(Paths64{forward}, FillRule::NonZero);
                    use = cleaned.size() == 1 && twice_area(cleaned.front()) > 0 &&
                          !has_area(Difference(cleaned, Paths64{exact}, FillRule::NonZero));
                    if (use)
                        inner = std::move(cleaned.front());
                }
                holes.push_back(use ? std::move(inner) : hole);
                if (twice_area(holes.back()) > 0)
                    std::reverse(holes.back().begin(), holes.back().end());
            }
            hollow = cut(std::move(holes));
        });
        return hollow;
    }

    // Whether a shape of this width and height can lie in one of the open holes, by the boxes.
    bool holds(I w, I h) const {
        for (const auto& box : open_boxes)
            if (w <= box[2] - box[0] && h <= box[3] - box[1])
                return true;

        return false;
    }
};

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

// For loops whose rounds are short: asks `stop` (a clock) only every 32nd time. A stop is noticed
// at most 31 rounds late.
struct PacedStop {
    const Stop& stop;
    unsigned calls = 0;

    bool operator()() {
        return (++calls & 31u) == 0 && stopped(stop);
    }
};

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

// Rings with the lexicographically smallest vertex first, in sorted order: equal sets compare
// equal.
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

// Rotation that makes the minimum-area bounding rectangle of a convex hull axis-parallel. Such a
// rectangle has a side on a hull edge, so every edge direction is tried. Among equal rectangles the
// smallest turn wins. With one or two rotations the longer side is laid along the longer sheet
// side.
double aligned_angle(const Path64& outline, int rotations, bool sheet_long_x) {
    constexpr double tau = 6.2831853071795864769;

    if (outline.size() < 3)
        return 0;

    long double best_area = std::numeric_limits<long double>::infinity();
    double best = 0;
    bool best_wide = true;

    for (size_t i = 0; i < outline.size(); ++i) {
        const Clipper2Lib::Point64 a = outline[i];
        const Clipper2Lib::Point64 b = outline[(i + 1) % outline.size()];
        const long double dx = static_cast<long double>(b.x - a.x);
        const long double dy = static_cast<long double>(b.y - a.y);
        const long double length = std::sqrt(dx * dx + dy * dy);

        if (!(length > 0))
            continue;

        long double lo_u = 0;
        long double hi_u = 0;
        long double lo_v = 0;
        long double hi_v = 0;

        for (size_t k = 0; k < outline.size(); ++k) {
            const long double x = static_cast<long double>(outline[k].x - a.x);
            const long double y = static_cast<long double>(outline[k].y - a.y);
            const long double u = (x * dx + y * dy) / length;
            const long double v = (y * dx - x * dy) / length;

            if (k == 0) {
                lo_u = hi_u = u;
                lo_v = hi_v = v;
            }

            lo_u = std::min(lo_u, u);
            hi_u = std::max(hi_u, u);
            lo_v = std::min(lo_v, v);
            hi_v = std::max(hi_v, v);
        }

        const long double w = hi_u - lo_u;
        const long double h = hi_v - lo_v;
        const long double area = w * h;
        // The turn that lays this edge along x, reduced to a quarter turn around zero.
        const double turn =
            std::remainder(-std::atan2(static_cast<double>(dy), static_cast<double>(dx)), tau / 4);
        const bool flipped =
            std::abs(
                std::remainder(
                    -std::atan2(static_cast<double>(dy), static_cast<double>(dx)) - turn, tau / 2
                )
            ) > 1e-9;
        // is the box wider than tall after `turn`
        bool wide;

        if (flipped)
            wide = h >= w;
        else
            wide = w >= h;

        if (area < best_area * (1 - 1e-12L) ||
            (area <= best_area * (1 + 1e-12L) && std::abs(turn) < std::abs(best) - 1e-12)) {
            best_area = std::min(best_area, area);
            best = turn;
            best_wide = wide;
        }
    }

    if (std::abs(best) < 1e-9)
        best = 0;

    if ((rotations == 1 || rotations == 2) && best_wide != sheet_long_x)
        best += tau / 4;

    return best;
}

struct Geometry::Impl {
    Config config;
    I width;
    I height;
    double source_width;
    double source_height;
    std::vector<Variant> variants;
    std::vector<std::vector<int>> by_part;
    std::vector<std::shared_ptr<IntegerShape>> shapes; // variants followed by stock defects
    // Quarter-turn families: variant = `turns` quarter turns of variant `canon`; turned[canon][k]
    // is that variant or -1.
    std::vector<int> canon;
    std::vector<int> turns;
    std::vector<std::array<int, 4>> turned;
    mutable std::mutex mutex;
    std::map<std::pair<int, int>, std::shared_ptr<const Paths64>> cache;
    std::atomic<uint64_t> hits{0};
    std::atomic<uint64_t> misses{0};
    // The free area of a sheet whose outline has many points, slightly smaller (simplify_inward);
    // empty: the keep-outs are taken one by one. `islands`: the keep-outs inside it, which are
    // holes of the sheet.
    Paths64 ground;
    std::vector<size_t> islands;

    // Where a shape meets the first `covered` keep-outs of the sheet. `smooth`, sorted: its
    // smooth_points; a scan row through each would only repeat its neighbours.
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
            size_t aligned_count =
                0; // angles[aligned_first..+aligned_count) come from the aligned base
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

    void merge_stock(double tolerance) {
        if (stock_count() < FINE_OUTLINE)
            return;

        Paths64 pieces;

        for (size_t d = variants.size(); d < shapes.size(); ++d)
            pieces.insert(pieces.end(), shapes[d]->material.begin(), shapes[d]->material.end());

        const Paths64 exact = Difference(
            Paths64{Rect64(
                0,
                0,
                width,
                height
            )
                    .AsPath()},
            pieces, FillRule::NonZero
        );
        std::vector<std::pair<I, I>> curved;

        for (const Clipper2Lib::Path64& ring : exact)
            smooth_points(RamerDouglasPeucker(ring, 2.0), curved);

        if (curved.size() < FINE_OUTLINE)
            return;

        // The largest tolerance that costs less than a ten thousandth of the sheet.
        const double area = Area(exact);

        for (; tolerance >= 2 && ground.empty(); tolerance /= 2) {
            Paths64 simple;
            bool convex;

            for (const Clipper2Lib::Path64& ring : exact) {
                simple.push_back(simplify_inward(ring, tolerance));
                Clipper2Lib::Path64 checked = simple.back();

                if (!nest::clipfast::simpleOutline(checked, convex)) {
                    simple.clear();
                    break;
                }
            }

            if (!simple.empty() && Area(simple) >= area * (1 - 1e-4) &&
                !has_area(Difference(simple, exact, FillRule::NonZero)))
                ground = std::move(simple);
        }

        const I rim = std::max(width, height) /
                      100000; // the outside of the outline ends this near to the box, or on it

        for (const Clipper2Lib::Path64& ring : exact) {
            const auto box = GetBounds(ring);

            if (Area(ring) > 0 || box.left < rim || box.top < rim || box.right > width - rim ||
                box.bottom > height - rim)
                continue;

            for (size_t d = variants.size(); d < shapes.size(); ++d)
                if (PointInPolygon(shapes[d]->material.front().front(), ring) !=
                    PointInPolygonResult::IsOutside)
                    islands.push_back(d);
        }
    }

    // The same for every query and every sheet.
    std::shared_ptr<const StockRegion> stock_region(int moving, const Stop& stop) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto i = stock_regions.find(moving);

            if (i != stock_regions.end())
                return i->second;
        }
        const Paths64& bulk = shapes[moving]->bulk;
        const bool joined = !ground.empty() && bulk.size() == 1;
        StockRegion result;
        Paths64& region = result.region;

        if (joined)
            result.covered = stock_count();
        else if (stock_count() >= 2 * GROUP)
            result.covered = stock_count() / GROUP * GROUP;
        else
            result.covered = 0;

        if (joined) {
            // The convolution of the outline, walked backwards, with the turned shape winds -1
            // times round the positions where the shape lies inside the outline, and round a hole
            // of the sheet once or more where it meets the hole.
            Path64 reflected = bulk.front();

            for (Clipper2Lib::Point64& p : reflected) {
                p.x = -p.x;
                p.y = -p.y;
            }

            Paths64 inside;
            Paths64 holes;

            for (Clipper2Lib::Path64 ring : ground) {
                const bool outer = Area(ring) > 0;
                std::reverse(ring.begin(), ring.end());
                const Paths64 loops = nest::clipfast::convolution(ring, reflected);
                const Paths64 part = Union(loops, outer ? FillRule::Negative : FillRule::NonZero);
                (outer ? inside : holes)
                    .insert((outer ? inside : holes).end(), part.begin(), part.end());
            }

            region = Difference(
                Paths64{Rect64(
                    -2 * width,
                    -2 * height,
                    3 * width,
                    3 * height
                )
                        .AsPath()},
                inside, FillRule::NonZero
            );
            region.insert(region.end(), holes.begin(), holes.end());
            region = Union(region, FillRule::NonZero);

            for (const Clipper2Lib::Path64& ring : region)
                smooth_points(ring, result.smooth);

            std::sort(result.smooth.begin(), result.smooth.end());
        } else
            for (size_t i = 0; i < result.covered;) {
                for (const size_t end = i + GROUP; i < end; ++i) {
                    std::shared_ptr<const Paths64> pair =
                        nfp(static_cast<int>(variants.size() + i), moving, stop);

                    if (!pair)
                        return {};

                    region.insert(region.end(), pair->begin(), pair->end());
                }

                region = Union(region, FillRule::NonZero);
            }

        if (stopped(stop))
            return {};

        std::lock_guard<std::mutex> lock(mutex);

        return stock_regions.emplace(moving, std::make_shared<const StockRegion>(std::move(result)))
            .first->second;
    }

    std::shared_ptr<const Paths64> nfp(int fixed, int moving, const Stop& stop) {
        auto key = std::make_pair(fixed, moving);
        // The moving shape fits a hole of the fixed one: the hole is cut out, so the reflected
        // pair, which knows nothing of it, cannot stand in.
        const auto& moved = *shapes.at(moving);
        const bool hollow =
            shapes.at(fixed)->holds(moved.max_x - moved.min_x, moved.max_y - moved.min_y);
        const auto& held = *shapes.at(fixed);
        const bool reverse_hollow = moved.holds(held.max_x - held.min_x, held.max_y - held.min_y);
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto i = cache.find(key);

            if (i != cache.end()) {
                ++hits;
                return i->second;
            }
        }

        if (stopped(stop))
            return {};

        if ((reverse_hollow && !hollow) || (!reverse_hollow && !hollow && moving < fixed &&
                                               static_cast<size_t>(fixed) < variants.size())) {
            // The fixed shape fits a hole of the moving one: the mirror image of the pair with the
            // hole cut out. Without holes: of the pair with the lower number first. The same
            // polygon whichever is asked for first.
            std::shared_ptr<const Paths64> base = nfp(moving, fixed, stop);

            if (!base)
                return {};

            std::shared_ptr<Clipper2Lib::Paths64> reflected = std::make_shared<Paths64>(*base);

            for (Clipper2Lib::Path64& ring : *reflected)
                for (Clipper2Lib::Point64& p : ring) {
                    p.x = -p.x;
                    p.y = -p.y;
                }

            std::lock_guard<std::mutex> lock(mutex);
            ++hits;

            return cache.emplace(key, std::shared_ptr<const Paths64>(reflected)).first->second;
        }

        if (static_cast<size_t>(fixed) < variants.size() && turns[fixed] != 0) {
            // NFP(R^k F, m) = R^k NFP(F, R^-k m): reuse the family's result when R^-k m is itself a
            // variant.
            const int k = turns[fixed];
            const int counterpart = turned[canon[moving]][(turns[moving] - k + 4) % 4];

            if (counterpart >= 0) {
                std::shared_ptr<const Paths64> base = nfp(canon[fixed], counterpart, stop);

                if (!base)
                    return {};

                std::shared_ptr<const Clipper2Lib::Paths64> result =
                    std::make_shared<const Paths64>(quarter_turns(*base, k));
                std::lock_guard<std::mutex> lock(mutex);
                ++hits;

                return cache.emplace(key, result).first->second;
            }
        }

        const Paths64& a = hollow ? shapes.at(fixed)->hollow_pieces() : shapes.at(fixed)->pieces();

        if (stopped(stop))
            return {};

        const Paths64& b = shapes.at(moving)->pieces();
        Paths64 sums;
        PacedStop paced{stop};

        // The bulk outline (holes filled) is conservative for holed shapes; only the holes the
        // moving shape fits into are cut out. Every position still passes the unchanged full
        // material validator.
        for (const Clipper2Lib::Path64& x : a) {
            Paths64 row;

            for (const Clipper2Lib::Path64& y : b) {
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

        std::shared_ptr<const Clipper2Lib::Paths64> result =
            std::make_shared<const Paths64>(Union(sums, FillRule::NonZero));

        if (stopped(stop))
            return {};
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto inserted = cache.emplace(key, result);

            if (inserted.second)
                ++misses;
            else {
                ++hits;
                result = inserted.first->second;
            }
        }

        return result;
    }

    // Where the moving shape meets one of the obstacles, added to `region`. Queries that follow
    // each other share most of their obstacles, so the region of every full group of the first ones
    // is kept. The groups are cut by number alone:
    // the result depends on the obstacles and their order, not on the queries before.
    static constexpr size_t KEPT_POINTS = 1000000;

    // Whether two shapes at their places overlap. The searches ask the same again and again
    // (alignments in holes above all), so the last answers are kept, each in the slot its key falls
    // into.
    struct Overlaps {
        struct Entry {
            std::array<I, 4> at{};
            int moving = -1;
            int other = -1;
            bool overlap = false;
        };

        std::vector<Entry> entries;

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

    struct Regions {
        std::unordered_map<std::uint64_t, Paths64> kept;
        size_t points = 0;
        Overlaps overlaps;
    };

    mutable std::map<std::thread::id, Regions>
        regions; // guarded by mutex; the entry of a thread is used by that thread only

    bool forbidden(
        int moving,
        const std::vector<std::pair<int, Point64>>& obstacles,
        Paths64& region,
        const Stop& stop
    ) {
        const bool alone = region.empty() && obstacles.size() < 2 * GROUP;
        Regions* mine;
        {
            std::lock_guard<std::mutex> lock(mutex);
            mine = &regions[std::this_thread::get_id()];
        }
        std::uint64_t key = static_cast<std::uint64_t>(moving) + 1;
        auto mix = [&](std::uint64_t v) {
            key = (key ^ v) * 0x9e3779b97f4a7c15ULL;
            key ^= key >> 32;
        };
        std::vector<std::uint64_t> keys; // of the first GROUP, 2 GROUP, ... obstacles

        for (size_t i = 0; i < obstacles.size(); ++i) {
            mix(static_cast<std::uint64_t>(obstacles[i].first));
            mix(static_cast<std::uint64_t>(obstacles[i].second.x));
            mix(static_cast<std::uint64_t>(obstacles[i].second.y));

            if ((i + 1) % GROUP == 0 && !alone)
                keys.push_back(key); // a few are united at once
        }

        size_t done = keys.size();

        while (done > 0 && !mine->kept.count(keys[done - 1]))
            --done;

        if (done > 0)
            region = mine->kept.find(keys[done - 1])->second;

        for (size_t i = done * GROUP; i < obstacles.size();) {
            for (const size_t end = i / GROUP < keys.size() ? i + GROUP : obstacles.size(); i < end;
                ++i) {
                std::shared_ptr<const Paths64> pair = nfp(obstacles[i].first, moving, stop);

                if (!pair)
                    return false;

                Paths64 shifted = translate(*pair, obstacles[i].second.x, obstacles[i].second.y);
                region.insert(region.end(), shifted.begin(), shifted.end());
            }

            if (stopped(stop))
                return false;

            // One region instead of overlapping ones: a point is then located quickly, and no inner
            // vertex is proposed.
            region = Union(region, FillRule::NonZero);

            if (i % GROUP == 0 && i / GROUP <= keys.size()) {
                for (const Clipper2Lib::Path64& ring : region)
                    mine->points += ring.size();

                if (mine->points > KEPT_POINTS) {
                    mine->kept.clear();
                    mine->points = 0;
                }

                mine->kept.emplace(keys[i / GROUP - 1], region);
            }
        }

        return true;
    }

    bool valid(
        int moving,
        I x,
        I y,
        const std::vector<Placement>& placed,
        int sheet
    ) const {
        if (moving < 0 || static_cast<size_t>(moving) >= variants.size())
            return false;

        const auto& shape = *shapes[moving];
        const Bounds& bounds = variants[moving].bounds;
        const double dx = x / config.scale;
        const double dy = y / config.scale;

        if (bounds.min_x + dx < -1e-10 || bounds.min_y + dy < -1e-10 ||
            bounds.max_x + dx > source_width + 1e-10 || bounds.max_y + dy > source_height + 1e-10)
            return false;

        if (shape.min_x + x < 0 || shape.min_y + y < 0 || shape.max_x + x > width ||
            shape.max_y + y > height)
            return false;

        Overlaps* known;
        {
            std::lock_guard<std::mutex> lock(mutex);
            known = &regions[std::this_thread::get_id()].overlaps;
        }
        Paths64 moved;
        auto candidate = [&]() -> const Paths64& {
            if (moved.empty())
                moved = translate(shape.material, x, y);

            return moved;
        };
        auto collides = [&](int other, I ox, I oy) {
            const auto& obstacle = *shapes.at(other);

            if (shape.max_x + x <= obstacle.min_x + ox || shape.min_x + x >= obstacle.max_x + ox ||
                shape.max_y + y <= obstacle.min_y + oy || shape.min_y + y >= obstacle.max_y + oy)
                return false;

            const std::array<I, 4> at{x,
                y,
                ox,
                oy};
            auto& entry = known->slot(moving, other, at);

            if (entry.moving != moving || entry.other != other || entry.at != at)
                entry = {at,
                    moving,
                    other,
                    has_area(Intersect(
                        candidate(), translate(obstacle.material, ox, oy), FillRule::NonZero
                    ))};

            return entry.overlap;
        };

        for (const Placement& p : placed)
            if (p.sheet == sheet &&
                collides(p.variant, quantize(p.x, config.scale), quantize(p.y, config.scale)))
                return false;

        Paths64 touched; // of a fine outline many pieces are near: all at once

        for (size_t d = 0; d < stock_boxes.size(); ++d) {
            const auto& box = stock_boxes[d];

            if (shape.max_x + x <= box[0] || shape.min_x + x >= box[2] ||
                shape.max_y + y <= box[1] || shape.min_y + y >= box[3])
                continue;

            const Paths64& piece = shapes[variants.size() + d]->material;

            if (!ground.empty())
                touched.insert(touched.end(), piece.begin(), piece.end());
            else if (has_area(Intersect(candidate(), piece, FillRule::NonZero)))
                return false;
        }

        return touched.empty() || !has_area(Intersect(candidate(), touched, FillRule::NonZero));
    }
};

namespace {
// Positions a query proposes inside the box the shape's origin may lie in: unsorted, with
// duplicates. They are sorted and made unique once, and each one that is chosen passes the exact
// test.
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

// Corners of the free region: the vertices of the forbidden region and the points where its
// boundary crosses the box. Enough for the first position in a packing direction (the query of the
// layout search).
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

// Vertices of the free and of the forbidden region, and the points where scan rows meet their
// boundaries. The rows are the heights of all vertices but the `smooth` ones and an even grid of
// `step`. False when stopped.
bool propose_scan_rows(
    const Paths64& feasible,
    const Paths64& forbidden,
    I step,
    const std::vector<std::pair<I, I>>& smooth,
    const Stop& stop,
    Proposals& out
) {
    const I bottom = out.bottom;
    const I top = out.top;
    // Closed-set contacts survive even when feasible polygon area is zero.
    std::vector<I> rows{bottom, top};

    for (const Clipper2Lib::Paths64* paths : {&feasible, &forbidden})
        for (const Clipper2Lib::Path64& ring : *paths)
            for (Clipper2Lib::Point64 v : ring) {
                if (!smooth.empty() &&
                    std::binary_search(smooth.begin(), smooth.end(), std::make_pair(v.x, v.y)))
                    continue;

                out.add(v.x, v.y);

                if (v.y >= bottom && v.y <= top)
                    rows.push_back(v.y);
            }

    // Bound scan work independently of coordinate scale; critical boundary rows remain included.
    step = std::max<I>(step, (top - bottom) / MAX_GRID_ROWS + 1);

    for (I y = bottom; y < top; y += step)
        rows.push_back(y);

    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    if (rows.size() > MAX_SCAN_ROWS)
        rows.resize(MAX_SCAN_ROWS);

    for (I y : rows) {
        out.add(out.left, y);
        out.add(out.right, y);
    }

    // An edge only meets the rows between its ends, so it visits those alone.
    for (const Clipper2Lib::Paths64* paths : {&feasible, &forbidden})
        for (const Clipper2Lib::Path64& ring : *paths) {
            if (stopped(stop))
                return false;

            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
                const Clipper2Lib::Point64 a = ring[j];
                const Clipper2Lib::Point64 b = ring[i];

                if (a.y == b.y) {
                    if (std::binary_search(rows.begin(), rows.end(), a.y)) {
                        out.add(a.x, a.y);
                        out.add(b.x, a.y);
                    }

                    continue;
                }

                const auto last = std::upper_bound(rows.begin(), rows.end(), std::max(a.y, b.y));

                for (auto row = std::lower_bound(rows.begin(), rows.end(), std::min(a.y, b.y));
                    row != last; ++row) {
                    const long double x =
                        a.x + static_cast<long double>(*row - a.y) * (b.x - a.x) / (b.y - a.y);
                    out.add(static_cast<I>(std::floor(x)), *row);
                    out.add(static_cast<I>(std::ceil(x)), *row);
                }
            }
        }

    return true;
}

// The numbers 0, 1, ... in the order of their keys, equal keys by number: as a stable sort gives
// it, made only as far as it is read.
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

// The edges of a region sorted into rows by height, for a query that tests many points: a point
// only meets the edges of its row. Same decisions as PointInPolygon ring by ring with the winding
// numbers added: on an edge, or the winding number from the crossings to its right, with the same
// cross product.
struct EdgeRows {
    I low = 0;
    I high = -1;
    size_t bands = 0;
    long long tested = 0;
    std::vector<std::vector<std::pair<Point64, Point64>>> rows;

    size_t band(I y) const {
        return static_cast<size_t>((y - low) * static_cast<I>(bands) / (high - low + 1));
    }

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

    // 1: on the boundary of the region, 0: outside it, -1: inside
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

std::vector<Point> Geometry::positions(
    int moving,
    const std::vector<Placement>& placed,
    int sheet,
    int direction,
    int limit,
    const Stop& stop
) {
    Impl& g = *impl_;

    if (limit <= 0 || stopped(stop))
        return {};

    // Value 16 of the direction asks for positions inside holes of placed parts only.
    const bool holes_only = direction >= 16 && (direction & 16) != 0;

    if (holes_only)
        direction -= 16;

    // Bit 3 of the direction asks for the first position alone, taken from the corners of the free
    // region without scan rows (the query of the layout search).
    const bool corners_only = (((direction % 16) + 16) % 16 & 8) != 0 && limit == 1;
    const auto& shape = *g.shapes.at(moving);
    const Bounds& bounds = g.variants.at(moving).bounds;
    const I left =
        std::max(-shape.min_x, static_cast<I>(std::ceil(-bounds.min_x * g.config.scale - 1e-5)));
    const I right = std::min(
        g.width - shape.max_x,
        static_cast<I>(std::floor((g.source_width - bounds.max_x) * g.config.scale + 1e-5))
    );
    const I bottom =
        std::max(-shape.min_y, static_cast<I>(std::ceil(-bounds.min_y * g.config.scale - 1e-5)));
    const I top = std::min(
        g.height - shape.max_y,
        static_cast<I>(std::floor((g.source_height - bounds.max_y) * g.config.scale + 1e-5))
    );

    if (left > right || bottom > top)
        return {};

    Paths64 forbidden;
    std::vector<std::pair<int, Point64>> obstacles;

    for (const Placement& p : placed)
        if (p.sheet == sheet)
            obstacles.push_back(
                {p.variant, {quantize(p.x, g.config.scale), quantize(p.y, g.config.scale)}}
            );

    // Open holes of the placed parts that the moving shape fits by its box, the smallest first. A
    // position inside one of them comes before every position on open ground: no larger part can
    // use that room.
    struct Room {
        const Path64* ring;
        Point64 offset;
        I left;
        I bottom;
        I right;
        I top;
        long double area;
    };

    std::vector<Room> rooms;

    for (const std::pair<int, Clipper2Lib::Point64>& obstacle : obstacles) {
        const auto& holder = *g.shapes[obstacle.first];

        for (size_t k = 0; k < holder.open_holes.size(); ++k) {
            const auto& box = holder.open_boxes[k];

            if (shape.max_x - shape.min_x > box[2] - box[0] ||
                shape.max_y - shape.min_y > box[3] - box[1])
                continue;

            const Clipper2Lib::Path64& ring = holder.material[holder.open_holes[k]];
            rooms.push_back(
                {&ring,
                    obstacle.second,
                    box[0] + obstacle.second.x,
                    box[1] + obstacle.second.y,
                    box[2] + obstacle.second.x,
                    box[3] + obstacle.second.y,
                    -static_cast<long double>(twice_area(ring))}
            );
        }
    }

    if (holes_only && rooms.empty())
        return {};

    std::stable_sort(rooms.begin(), rooms.end(), [](const Room& a, const Room& b) {
        return a.area < b.area;
    });
    // Holes of practically the same size share a rank: among them the scan direction decides, as on
    // open ground.
    std::vector<size_t> rank(rooms.size() + 1, rooms.size());

    for (size_t i = 0, current = 0; i < rooms.size(); ++i) {
        if (i > 0 && rooms[i].area > rooms[current].area * 1.01L)
            current = i;

        rank[i] = current;
    }

    Point64 probe(0, 0);

    for (size_t mi = 0; mi < shape.material.size(); ++mi)
        if (shape.ring_sign[mi] > 0) {
            probe = shape.material[mi].front();
            break;
        }

    // Index of the room a position lies in, rooms.size() on open ground. Exact for valid positions:
    // the box is inside the hole's box, one vertex is inside the hole and nothing overlaps the
    // holder.
    auto room_of = [&](I x, I y) {
        for (size_t i = 0; i < rooms.size(); ++i) {
            const Room& r = rooms[i];

            if (shape.min_x + x < r.left || shape.max_x + x > r.right ||
                shape.min_y + y < r.bottom || shape.max_y + y > r.top)
                continue;

            if (PointInPolygon(
                    Point64(probe.x + x - r.offset.x, probe.y + y - r.offset.y), *r.ring
                ) != PointInPolygonResult::IsOutside)
                return i;
        }

        return rooms.size();
    };
    const auto stock = g.stock_region(moving, stop);

    if (!stock)
        return {};

    forbidden = stock->region;
    std::vector<std::pair<int, Point64>> fixed_first;

    for (size_t d = g.variants.size() + stock->covered; d < g.shapes.size(); ++d)
        fixed_first.push_back({static_cast<int>(d), {0, 0}});

    fixed_first.insert(fixed_first.end(), obstacles.begin(), obstacles.end());

    if (!g.ground.empty())
        for (size_t d : g.islands)
            obstacles.push_back({static_cast<int>(d), {0, 0}});
    else
        for (size_t d = g.variants.size(); d < g.shapes.size(); ++d)
            obstacles.push_back({static_cast<int>(d), {0, 0}});

    if (!g.forbidden(
            moving,
            fixed_first,
            forbidden,
            stop
        ))
        return {};

    if (stopped(stop))
        return {};

    Proposals proposals{left,
        right,
        bottom,
        top, {}};
    auto add = [&](I x, I y) {
        proposals.add(x, y);
    };
    add(left, bottom);
    add(right, bottom);
    add(left, top);
    add(right, top);

    if (corners_only)
        propose_corners(forbidden, proposals);
    else {
        const Paths64 feasible = Difference(
            Paths64{{{left, bottom}, {right, bottom}, {right, top}, {left, top}}}, forbidden,
            FillRule::NonZero
        );
        const I step = std::max<I>(
            1, quantize(std::max(g.config.scan_step, 1 / g.config.scale), g.config.scale)
        );

        if (!propose_scan_rows(
                feasible,
                forbidden,
                step,
                stock->smooth,
                stop,
                proposals
            ))
            return {};
    }

    // Include alignment with material-hole vertices for zero-width cavities that
    // boolean polygon output cannot represent. Every proposal is independently checked.
    std::set<std::pair<I, I>> cavity_candidates;
    auto add_cavity = [&](I x, I y) {
        if (x >= left && x <= right && y >= bottom && y <= top) {
            cavity_candidates.emplace(x, y);
            add(x, y);
        }
    };
    auto fits_box = [](const Path64& ring, I w, I h) {
        I lx = ring.front().x;
        I rx = lx;
        I by = ring.front().y;
        I ty = by;

        for (Clipper2Lib::Point64 p : ring) {
            lx = std::min(lx, p.x);
            rx = std::max(rx, p.x);
            by = std::min(by, p.y);
            ty = std::max(ty, p.y);
        }

        return w <= rx - lx && h <= ty - by;
    };
    auto ring_box = [](const Path64& ring) {
        std::array<I, 4> box{ring.front().x,
            ring.front().y,
            ring.front().x,
            ring.front().y};

        for (Clipper2Lib::Point64 p : ring) {
            box[0] = std::min(box[0], p.x);
            box[1] = std::min(box[1], p.y);
            box[2] = std::max(box[2], p.x);
            box[3] = std::max(box[3], p.y);
        }

        return box;
    };

    // `inner_moves`: the moving outline goes into a hole of a fixed shape; otherwise a
    // fixed outline goes into a hole of the moving shape.
    // `covered`: the hole is cut out of the no-fit polygon and the inner shape has play in it, so
    // the free
    // region already yields its places; a few alignments remain as a net for shapes that fit without play.
    struct CavityTask {
        const Path64* fixed;
        const Path64* moving;
        Point64 offset;
        I left;
        I bottom;
        I right;
        I top;
        bool inner_moves;
        bool covered;
    };

    std::vector<CavityTask> cavity_tasks;

    for (std::pair<int, Clipper2Lib::Point64> obstacle : obstacles) {
        if (stopped(stop))
            return {};

        const auto& holder = *g.shapes[obstacle.first];

        for (size_t ri = 0; ri < holder.material.size(); ++ri)
            if (holder.ring_sign[ri] < 0) {
                const Clipper2Lib::Path64& r = holder.material[ri];

                if (!fits_box(r, shape.max_x - shape.min_x, shape.max_y - shape.min_y))
                    continue;

                std::array<I, 4> box = ring_box(r);
                const I play_x = box[2] - box[0] - (shape.max_x - shape.min_x);
                const I play_y = box[3] - box[1] - (shape.max_y - shape.min_y);
                const I slack = static_cast<I>(
                    4 * holder.hole_tolerance
                ); // the stand-in of the hole is smaller by up to the tolerance on every side
                const bool covered =
                    std::find(holder.open_holes.begin(), holder.open_holes.end(), ri) !=
                        holder.open_holes.end() &&
                    play_x > (box[2] - box[0]) / 1000 + 4 + slack &&
                    play_y > (box[3] - box[1]) / 1000 + 4 + slack;

                for (size_t mi = 0; mi < shape.material.size(); ++mi)
                    if (shape.ring_sign[mi] > 0)
                        cavity_tasks.push_back(
                            {&r,
                                &shape.material[mi],
                                obstacle.second,
                                box[0] + obstacle.second.x - shape.min_x,
                                box[1] + obstacle.second.y - shape.min_y,
                                box[2] + obstacle.second.x - shape.max_x,
                                box[3] + obstacle.second.y - shape.max_y,
                                true,
                                covered}
                        );
            }
    }

    for (std::pair<int, Clipper2Lib::Point64> obstacle : obstacles) {
        if (stopped(stop))
            return {};

        const auto& fixed = *g.shapes[obstacle.first];

        for (size_t ci = 0; ci < shape.material.size(); ++ci)
            if (shape.ring_sign[ci] < 0) {
                const Clipper2Lib::Path64& cavity = shape.material[ci];

                if (!fits_box(cavity, fixed.max_x - fixed.min_x, fixed.max_y - fixed.min_y))
                    continue;

                std::array<I, 4> box = ring_box(cavity);

                for (size_t ri = 0; ri < fixed.material.size(); ++ri)
                    if (fixed.ring_sign[ri] > 0) {
                        const Clipper2Lib::Path64& r = fixed.material[ri];
                        cavity_tasks.push_back(
                            {&r,
                                &cavity,
                                obstacle.second,
                                fixed.max_x + obstacle.second.x - box[2],
                                fixed.max_y + obstacle.second.y - box[3],
                                fixed.min_x + obstacle.second.x - box[0],
                                fixed.min_y + obstacle.second.y - box[1],
                                false,
                                false}
                        );
                    }
            }
    }

    // Give every eligible cavity a share before sampling more vertices from any
    // one cavity. Uniform pair-index sampling avoids starving late contour edges.
    const size_t total_budget = CAVITY_SAMPLES;

    for (size_t task = 0; task < cavity_tasks.size(); ++task) {
        if (stopped(stop))
            return {};

        const CavityTask& t = cavity_tasks[task];
        // Cheap necessary condition before the exact material test: the extreme vertices
        // of the inner outline must not lie outside the hole that is to contain it.
        const Path64& inner = t.inner_moves ? *t.moving : *t.fixed;
        const Path64& hole = t.inner_moves ? *t.fixed : *t.moving;
        std::array<size_t, 8> extreme{};
        {
            std::array<I, 8> best{};

            for (size_t i = 0; i < inner.size(); ++i) {
                const Clipper2Lib::Point64 q = inner[i];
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
        }
        auto inside_hole = [&](I x, I y) {
            // Inner vertex in the hole's own frame: moving shapes sit at (x,y), fixed ones at the
            // offset.
            I dx;

            if (t.inner_moves)
                dx = x - t.offset.x;
            else
                dx = t.offset.x - x;

            I dy;

            if (t.inner_moves)
                dy = y - t.offset.y;
            else
                dy = t.offset.y - y;

            for (size_t index : extreme)
                if (PointInPolygon(Point64(inner[index].x + dx, inner[index].y + dy), hole) ==
                    PointInPolygonResult::IsOutside)
                    return false;

            return true;
        };
        auto add_task = [&](I x, I y) {
            if (x >= t.left && x <= t.right && y >= t.bottom && y <= t.top && inside_hole(x, y))
                add_cavity(x, y);
        };
        auto center = [](const Path64& ring) {
            I lx = ring.front().x;
            I rx = lx;
            I by = ring.front().y;
            I ty = by;

            for (Clipper2Lib::Point64 p : ring) {
                lx = std::min(lx, p.x);
                rx = std::max(rx, p.x);
                by = std::min(by, p.y);
                ty = std::max(ty, p.y);
            }

            return Point64((lx + rx) / 2, (by + ty) / 2);
        };
        Point64 fc = center(*t.fixed);
        Point64 mc = center(*t.moving);
        add_task(fc.x + t.offset.x - mc.x, fc.y + t.offset.y - mc.y);
        size_t budget = total_budget / cavity_tasks.size() +
                        (task < total_budget % cavity_tasks.size() ? 1 : 0);
        const size_t combinations = t.fixed->size() * t.moving->size();
        budget = std::min(budget, combinations);

        if (t.covered)
            budget = std::min<size_t>(budget, 64);

        for (size_t i = 0; i < budget; ++i) {
            size_t index = static_cast<size_t>(static_cast<long double>(i) * combinations / budget);
            Clipper2Lib::Point64 a = (*t.fixed)[index / t.moving->size()];
            Clipper2Lib::Point64 b = (*t.moving)[index % t.moving->size()];
            add_task(a.x + t.offset.x - b.x, a.y + t.offset.y - b.y);
        }
    }

    std::vector<std::pair<I, I>> ordered = std::move(proposals.points);
    // Bit 2 selects column-major order (nearest column first); the default is row-major.
    const bool column_major = (((direction % 8) + 8) % 8 & 4) != 0;
    direction = ((direction % 4) + 4) % 4;
    // Turned to (row, column) as seen from the corner the scan starts at, sorted, and turned back.
    auto turn = [&](bool back) {
        for (auto& p : ordered) {
            if (back && !column_major)
                std::swap(p.first, p.second);

            if (direction & 1)
                p.first = -p.first;

            if (direction & 2)
                p.second = -p.second;

            if (!back && !column_major)
                std::swap(p.first, p.second);
        }
    };
    turn(false);
    std::sort(ordered.begin(), ordered.end());
    turn(true);
    ordered.erase(std::unique(ordered.begin(), ordered.end()), ordered.end());
    using Key = std::pair<I, I>;
    // Positions in holes first, by the rank of the hole; the order inside a rank and on open ground
    // stays.
    auto hole_first = [&](std::vector<Key>& list) {
        if (rooms.empty())
            return;

        std::vector<std::vector<Key>> by_rank(rooms.size() + 1);

        for (auto p : list)
            by_rank[rank[room_of(p.first, p.second)]].push_back(p);

        if (holes_only)
            by_rank[rooms.size()].clear();

        list.clear();

        for (const auto& part : by_rank)
            list.insert(list.end(), part.begin(), part.end());
    };
    hole_first(ordered);
    std::vector<int> forbidden_sign;

    for (const Clipper2Lib::Path64& ring : forbidden)
        forbidden_sign.push_back(twice_area(ring) > 0 ? 1 : -1);

    // A point outside the box of a ring is outside the ring: the many small rings around free
    // pockets cost nothing.
    std::vector<std::array<I, 4>> forbidden_box;

    for (const Clipper2Lib::Path64& ring : forbidden)
        forbidden_box.push_back(ring_box(ring));

    EdgeRows edge_rows;
    std::map<Key, bool> validity;
    auto valid_candidate = [&](Key p) {
        auto known = validity.find(p);

        if (known != validity.end())
            return known->second;

        bool allowed = true;

        if (!cavity_candidates.count(p) && ++edge_rows.tested > LOCATE_BY_ROWS_AFTER) {
            if (edge_rows.bands == 0)
                edge_rows.build(forbidden);

            allowed = edge_rows.locate(p.first, p.second) >= 0;
        } else if (!cavity_candidates.count(p)) {
            int winding = 0;
            bool boundary = false;

            for (size_t ring_index = 0; ring_index < forbidden.size(); ++ring_index) {
                const auto& box = forbidden_box[ring_index];

                if (p.first < box[0] || p.first > box[2] || p.second < box[1] || p.second > box[3])
                    continue;

                PointInPolygonResult location =
                    PointInPolygon(Point64(p.first, p.second), forbidden[ring_index]);

                if (location == PointInPolygonResult::IsOn) {
                    boundary = true;
                    break;
                }

                if (location == PointInPolygonResult::IsInside)
                    winding += forbidden_sign[ring_index];
            }

            if (!boundary && winding != 0)
                allowed = false;
        }

        bool valid = allowed && g.valid(
                                    moving,
                                    p.first,
                                    p.second,
                                    placed,
                                    sheet
                                );
        validity.emplace(p, valid);

        return valid;
    };
    std::vector<Point> result;
    std::vector<Key> selected;
    PacedStop paced{stop};
    auto accept = [&](Key p) {
        selected.push_back(p);
        result.push_back({p.first / g.config.scale, p.second / g.config.scale});
    };

    if (corners_only) {
        // A corner that came out of a rounded intersection can overlap by a grid unit; its eight
        // grid neighbours repair that.
        for (auto p : ordered) {
            if (paced())
                return result;

            if (valid_candidate(p)) {
                accept(p);
                return result;
            }

            if (cavity_candidates.count(p))
                continue;

            for (I dy = -1; dy <= 1; ++dy)
                for (I dx = -1; dx <= 1; ++dx) {
                    const Key q{p.first + dx, p.second + dy};

                    if ((dx || dy) && q.first >= left && q.first <= right && q.second >= bottom &&
                        q.second <= top && valid_candidate(q)) {
                        accept(q);
                        return result;
                    }
                }
        }

        return result;
    }

    // The first candidate (and limit=1 behavior) remains the directional scan.
    for (auto p : ordered) {
        if (paced())
            return result;

        if (valid_candidate(p)) {
            accept(p);
            break;
        }
    }

    if (result.empty() || limit == 1)
        return result;

    // More positions by three policies in turn: the first by columns, the one that lets the used
    // box grow least, and the farthest from the chosen ones. Only the first few of each order are
    // looked at, so it is made on demand.
    const size_t count = ordered.size();
    auto by_column = [&](Key p) {
        I x;

        if (direction & 1)
            x = -p.first;
        else
            x = p.first;

        I y;

        if (direction & 2)
            y = -p.second;
        else
            y = p.second;

        if (column_major)
            return std::make_pair(y, x);

        return std::make_pair(x, y);
    };
    OnDemand<std::tuple<size_t, I, I>> columns;
    OnDemand<long double> envelope;
    OnDemand<long double> farther;
    long double existing_x = 0;
    long double existing_y = 0;

    for (const Placement& p : placed)
        if (p.sheet == sheet) {
            existing_x = std::max(
                existing_x, static_cast<long double>(
                                (p.x + g.variants[p.variant].bounds.max_x) * g.config.scale
                            )
            );
            existing_y = std::max(
                existing_y, static_cast<long double>(
                                (p.y + g.variants[p.variant].bounds.max_y) * g.config.scale
                            )
            );
        }

    auto envelope_area = [&](Key p) {
        return std::max(
                   existing_x, static_cast<long double>(p.first) + bounds.max_x * g.config.scale
               ) *
               std::max(
                   existing_y, static_cast<long double>(p.second) + bounds.max_y * g.config.scale
               );
    };
    const long double separation = std::max<long double>(
        1, std::min(shape.max_x - shape.min_x, shape.max_y - shape.min_y) * .05L
    );
    // Squared distance of every candidate to the nearest chosen position, brought up to date with
    // each new one.
    std::vector<long double> closest(count, std::numeric_limits<long double>::max());
    size_t measured = 0;
    auto measure = [&] {
        for (; measured < selected.size(); ++measured) {
            const Key q = selected[measured];

            for (size_t i = 0; i < count; ++i) {
                const long double x = static_cast<long double>(ordered[i].first - q.first);
                const long double y = static_cast<long double>(ordered[i].second - q.second);
                closest[i] = std::min(closest[i], x * x + y * y);
            }
        }
    };

    for (int slot = 1; slot < limit && !stopped(stop); ++slot) {
        measure();
        std::function<size_t(size_t)> at = [](size_t i) {
            return i;
        };

        switch (slot % 4) {
            case 1:
                if (columns.empty())
                    columns.fill(count, [&](size_t i) {
                        const auto k = by_column(ordered[i]);
                        return std::make_tuple(
                            rooms.empty() ? size_t{0}
                                          : rank[room_of(ordered[i].first, ordered[i].second)],
                            k.first, k.second
                        );
                    });

                at = [&](size_t i) {
                    return columns.at(i);
                };
                break;
            case 2:
                if (envelope.empty())
                    envelope.fill(count, [&](size_t i) {
                        return envelope_area(ordered[i]);
                    });

                at = [&](size_t i) {
                    return envelope.at(i);
                };
                break;
            case 3:
                farther.fill(count, [&](size_t i) {
                    return -closest[i];
                });
                at = [&](size_t i) {
                    return farther.at(i);
                };
                break;
        }

        bool found = false;

        // First at some distance from the chosen positions. That is a preference, never a reason to
        // lose narrow fits.
        for (const bool apart : {true, false}) {
            for (size_t i = 0; i < count && !found; ++i) {
                if (paced())
                    return result;

                const size_t k = at(i);
                const Key p = ordered[k];

                if (apart && closest[k] < separation * separation) {
                    if (slot % 4 == 3)
                        break; // the others are nearer still

                    continue;
                }

                if (std::find(selected.begin(), selected.end(), p) == selected.end() &&
                    valid_candidate(p)) {
                    accept(p);
                    found = true;
                }
            }

            if (found)
                break;
        }

        if (!found)
            break;
    }

    return result;
}
}
