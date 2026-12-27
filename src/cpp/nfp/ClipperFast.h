#pragma once
// Minkowski sums of filled outlines from few edges, for the unions of Clipper2. Its own
// MinkowskiSum unites one quad per pair of edges, n * m of them, most of which lie deep inside the
// sum.
//
// Walk round both outlines at once: at a vertex of one, take only those edges of the other whose
// direction lies in the turn made there, backwards at a reflex vertex. That gives closed lines, the
// convolution of the two outlines (Guibas, Ramshaw and Stolfi 1983; Wein 2006). They wind round a
// position t as many times as "A meets t - B" has separate pieces, less its holes. The common part
// of two outlines without holes has no holes, so the number is 0 exactly where they do not meet:
// the non-zero rule gives the sum with all its pockets, and no false loop is left to be filtered
// out. This holds for outlines that neither cross nor touch themselves; the caller treats any other
// in the plain way.

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <numeric>
#include <utility>
#include <vector>

#include "ConvexDecomp.h"
#include "clipper2/clipper.h"

namespace nest {
namespace clipfast {

using Clipper2Lib::Path64;

using Clipper2Lib::Paths64;

using Clipper2Lib::Point64;

/// Drops repeated points and makes the outline counter-clockwise. False when it crosses or touches
/// itself.
inline bool simpleOutline(Path64& p, bool& convex) {
    using Clipper2Lib::CrossProductSign;

    p.erase(std::unique(p.begin(), p.end()), p.end());

    while (p.size() > 1 && p.front() == p.back())
        p.pop_back();

    const size_t n = p.size();

    if (n < 3)
        return false;

    if (Clipper2Lib::Area(p) < 0)
        std::reverse(p.begin(), p.end());

    int way = 0;
    int first = 0;
    int changes = 0; // how often the outline turns from right to left or back
    convex = true;

    for (size_t i = 0; i < n; i++) {
        const Point64& a = p[i];
        const Point64& b = p[(i + 1) % n];
        const Point64& c = p[(i + 2) % n];
        const int s = CrossProductSign(a, b, c);
        int x;

        if (b.x > a.x)
            x = 1;
        else if (b.x < a.x)
            x = -1;
        else
            x = 0;

        if (s < 0)
            convex = false;

        if (s == 0 &&
            ((b.x > a.x && c.x < b.x) || (b.x < a.x && c.x > b.x) || // turns back on itself
                (b.y > a.y && c.y < b.y) || (b.y < a.y && c.y > b.y)))
            return false;

        if (x && way && x != way)
            changes++;

        if (x)
            way = x;

        if (!first)
            first = x;
    }

    if (way != first)
        changes++;

    if (convex && changes == 2)
        return true; // goes round once

    convex = false;

    struct Edge {
        int64_t x0;
        int64_t x1;
        int64_t y0;
        int64_t y1;
        size_t i;
    };

    std::vector<Edge> e(n);

    for (size_t i = 0; i < n; i++) {
        const Point64& a = p[i];
        const Point64& b = p[(i + 1) % n];
        e[i] = {std::min(a.x, b.x),
            std::max(a.x, b.x),
            std::min(a.y, b.y),
            std::max(a.y, b.y),
            i};
    }

    std::sort(e.begin(), e.end(), [](const Edge& u, const Edge& v) {
        return u.x0 < v.x0;
    });

    for (size_t u = 0; u < n; u++)
        for (size_t v = u + 1; v < n && e[v].x0 <= e[u].x1; v++) {
            if (e[v].y0 > e[u].y1 || e[v].y1 < e[u].y0)
                continue;

            const size_t i = e[u].i;
            const size_t j = e[v].i;

            if ((i + 1) % n == j || (j + 1) % n == i)
                continue;

            const Point64& a = p[i];
            const Point64& b = p[(i + 1) % n];
            const Point64& c = p[j];
            const Point64& d = p[(j + 1) % n];

            if (CrossProductSign(a, b, c) * CrossProductSign(a, b, d) <= 0 &&
                CrossProductSign(c, d, a) * CrossProductSign(c, d, b) <= 0)
                return false;
        }

    return true;
}

/// The convolution of two outlines from simpleOutline, as closed lines. With `dense`: when a union
/// of the lines would be slow, for outlines that are notches all over, only their number is put
/// there and nothing returned.
inline Paths64 convolution(const Path64& A, const Path64& B, size_t* dense = nullptr) {
    const size_t n = A.size();
    const size_t m = B.size();
    // All edges in the order of their directions. Of equal directions those of A come second.
    std::vector<Point64> dir(n + m);

    for (size_t i = 0; i < n; i++)
        dir[i] = A[(i + 1) % n] - A[i];

    for (size_t j = 0; j < m; j++)
        dir[n + j] = B[(j + 1) % m] - B[j];

    std::vector<uint32_t> order(n + m);
    std::vector<uint32_t> rank(n + m);
    std::vector<uint32_t> before[2];
    std::iota(order.begin(), order.end(), 0u);
    auto lower = [](const Point64& d) {
        return d.y < 0 || (d.y == 0 && d.x < 0);
    };
    const Point64 zero(0, 0);
    auto side = [&](const Point64& u, const Point64& v) {
        return Clipper2Lib::CrossProductSign(zero, u, u + v);
    };
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const Point64& u = dir[a];
        const Point64& v = dir[b];
        if (lower(u) != lower(v))
            return lower(v);
        const int s = side(u, v);
        if (s)
            return s > 0;

        return a >= n && b < n;
    });
    std::vector<uint32_t> sorted[2];

    for (uint32_t k = 0; k < n + m; k++) {
        rank[order[k]] = k;

        for (int s : {0, 1})
            before[s].push_back(static_cast<uint32_t>(sorted[s].size()));

        sorted[order[k] >= n].push_back(order[k]);
    }

    // Lines from (vertex of A) * m + (vertex of B) to another such pair
    using Line = std::pair<uint64_t, uint64_t>;
    std::vector<Line> lines;
    auto turns = [&](size_t count,
                     size_t first,
                     int other,
                     auto&& line) {
        for (size_t v = 0; v < count; v++) {
            const size_t in = first + (v + count - 1) % count;
            const size_t out = first + v;
            const int s = side(dir[in], dir[out]);

            if (s == 0)
                continue;

            const std::vector<uint32_t>& list = sorted[other];
            size_t k = before[other][rank[s > 0 ? in : out]];
            const size_t end = before[other][rank[s > 0 ? out : in]];
            const bool wraps = rank[s > 0 ? in : out] > rank[s > 0 ? out : in];

            for (size_t left = wraps ? list.size() - k + end : end - k; left > 0; left--, k++) {
                if (k == list.size())
                    k = 0;

                Line l = line(v, list[k]);

                if (s < 0)
                    std::swap(l.first, l.second);

                lines.push_back(l);
            }
        }
    };
    turns(
        m,
        n,
        0, [&](size_t j, size_t i) {
            return Line(i * m + j, (i + 1) % n * m + j);
        }
    );
    turns(
        n,
        0,
        1, [&](size_t i, size_t e) {
            return Line(i * m + (e - n), i * m + (e - n + 1) % m);
        }
    );

    if (dense) { // the union walks over all lines at a height for each of their ends
        double climb = 0;

        for (const Line& l : lines)
            climb += std::fabs(
                static_cast<double>(
                    A[l.first / m].y + B[l.first % m].y - A[l.second / m].y - B[l.second % m].y
                )
            );

        const double height = static_cast<double>(
            Clipper2Lib::GetBounds(A).Height() + Clipper2Lib::GetBounds(B).Height()
        );

        if (climb / height * static_cast<double>(lines.size()) > 1e6) {
            *dense = lines.size();
            return {};
        }
    }

    std::sort(lines.begin(), lines.end());
    // As many lines leave a pair as arrive: follow them until each is used
    Paths64 loops;
    std::vector<char> used(lines.size(), 0);

    for (size_t s = 0; s < lines.size(); s++) {
        if (used[s])
            continue;

        Path64 loop;

        for (size_t k = s;;) {
            used[k] = 1;
            loop.push_back(A[lines[k].first / m] + B[lines[k].first % m]);
            const uint64_t to = lines[k].second;

            if (to == lines[s].first)
                break;

            k = static_cast<size_t>(
                std::lower_bound(lines.begin(), lines.end(), Line(to, 0)) - lines.begin()
            );

            while (used[k])
                k++;
        }

        loops.push_back(std::move(loop));
    }

    return loops;
}

// The solvers try only the vertices of the feasible region. Positions where two corners meet (a_i -
// b_j) can lie in the middle of a straight run and are missing from the sum of few edges. They are
// put back.
inline void addVertexSumsOnBoundary(Paths64& loops, const Path64& Ac, const Path64& negBc) {
    if (loops.empty() || Ac.empty() || negBc.empty())
        return;

    if (static_cast<double>(Ac.size()) * negBc.size() > 4e6)
        return;

    int64_t minx = INT64_MAX;
    int64_t miny = INT64_MAX;
    int64_t maxx = INT64_MIN;
    int64_t maxy = INT64_MIN;
    size_t edges = 0;

    for (Clipper2Lib::Path64& l : loops) {
        edges += l.size();

        for (Clipper2Lib::Point64& p : l) {
            minx = std::min(minx, p.x);
            miny = std::min(miny, p.y);
            maxx = std::max(maxx, p.x);
            maxy = std::max(maxy, p.y);
        }
    }

    if (edges == 0 || maxx <= minx || maxy <= miny)
        return;

    const int G =
        std::max(1, std::min(256, static_cast<int>(std::sqrt(static_cast<double>(edges)))));
    const double cw = static_cast<double>(maxx - minx) / G;
    const double ch = static_cast<double>(maxy - miny) / G;
    auto cellX = [&](int64_t x) {
        return std::max(0, std::min(G - 1, static_cast<int>((x - minx) / cw)));
    };
    auto cellY = [&](int64_t y) {
        return std::max(0, std::min(G - 1, static_cast<int>((y - miny) / ch)));
    };

    struct EdgeRef {
        int loop;
        int idx;
    };

    std::vector<std::vector<EdgeRef>> grid(static_cast<size_t>(G) * G);

    for (size_t li = 0; li < loops.size(); li++) {
        Clipper2Lib::Path64& l = loops[li];

        for (size_t i = 0; i < l.size(); i++) {
            const Point64& p = l[i];
            const Point64& q = l[(i + 1) % l.size()];
            const int x0 = cellX(std::min(p.x, q.x));
            const int x1 = cellX(std::max(p.x, q.x));
            const int y0 = cellY(std::min(p.y, q.y));
            const int y1 = cellY(std::max(p.y, q.y));

            if (static_cast<long long>(x1 - x0 + 1) * (y1 - y0 + 1) > 4 * (G + 1))
                continue; // long diagonal: skip

            for (int gy = y0; gy <= y1; gy++)
                for (int gx = x0; gx <= x1; gx++)
                    grid[static_cast<size_t>(gy) * G + gx].push_back(
                        {static_cast<int>(li), static_cast<int>(i)}
                    );
        }
    }

    // extra points per edge, keyed by (loop, edge index)
    std::vector<std::vector<std::vector<Point64>>> extra(loops.size());

    for (size_t li = 0; li < loops.size(); li++)
        extra[li].resize(loops[li].size());

    bool any = false;

    for (const Clipper2Lib::Point64& a : Ac) {
        for (const Clipper2Lib::Point64& b : negBc) {
            const Point64 s(a.x + b.x, a.y + b.y);

            if (s.x < minx || s.x > maxx || s.y < miny || s.y > maxy)
                continue;

            for (EdgeRef& e : grid[static_cast<size_t>(cellY(s.y)) * G + cellX(s.x)]) {
                Clipper2Lib::Path64& l = loops[e.loop];
                const Point64& p = l[e.idx];
                const Point64& q = l[(e.idx + 1) % l.size()];

                if (s.x < std::min(p.x, q.x) || s.x > std::max(p.x, q.x) ||
                    s.y < std::min(p.y, q.y) || s.y > std::max(p.y, q.y))
                    continue;

                if ((s.x == p.x && s.y == p.y) || (s.x == q.x && s.y == q.y))
                    continue;

                // not on the edge
                if (!Clipper2Lib::ProductsAreEqual(
                        q.x - p.x,
                        s.y - p.y,
                        q.y - p.y,
                        s.x - p.x
                    ))
                    continue;

                extra[e.loop][e.idx].push_back(s);
                any = true;
                break;
            }
        }
    }

    if (!any)
        return;

    for (size_t li = 0; li < loops.size(); li++) {
        Clipper2Lib::Path64& l = loops[li];
        Path64 out;
        out.reserve(l.size() + 8);

        for (size_t i = 0; i < l.size(); i++) {
            out.push_back(l[i]);
            Clipper2Lib::Path64& ex = extra[li][i];

            if (ex.empty())
                continue;

            const Point64 p = l[i];
            std::sort(ex.begin(), ex.end(), [&p](const Point64& u, const Point64& v) {
                return std::llabs(u.x - p.x) + std::llabs(u.y - p.y) <
                       std::llabs(v.x - p.x) + std::llabs(v.y - p.y);
            });

            for (size_t k = 0; k < ex.size(); k++)
                if (k == 0 || ex[k].x != ex[k - 1].x || ex[k].y != ex[k - 1].y)
                    out.push_back(ex[k]);
        }

        l.swap(out);
    }
}

/// The same sum from the sums of convex pieces. They are united in two steps, one piece of A with
/// all of B first: all at once they cross each other too often. Every step rounds, so it works on a
/// grid 16 times as fine. False when the pieces have more than four edges per edge of the
/// convolution.
inline bool sumOfPieces(
    const Path64& A,
    const Path64& B,
    size_t lines,
    Paths64& sum
) {
    static constexpr int64_t FINE =
        16; // static: MSVC does not let the lambda below read it otherwise
    std::vector<Path64> pieces[2];
    size_t points[2] = {0, 0};

    for (int s : {0, 1}) {
        const Path64& ring = s ? B : A;
        std::vector<Point>
            outline; // from its first point, the tolerance of decompose grows with the distance
        std::vector<std::vector<int>> parts;

        for (const Point64& p : ring)
            outline.push_back(
                {static_cast<double>(p.x - ring[0].x), static_cast<double>(p.y - ring[0].y)}
            );

        if (!convexdecomp::decompose(outline, parts))
            return false;

        for (const std::vector<int>& part : parts) {
            Path64 q;

            for (int i : part)
                q.push_back(
                    Point64((ring[i].x - ring[0].x) * FINE, (ring[i].y - ring[0].y) * FINE)
                );

            pieces[s].push_back(convexdecomp::hull(std::move(q)));
            points[s] += part.size();
        }
    }

    if (points[0] * pieces[1].size() + points[1] * pieces[0].size() > 4 * lines)
        return false;

    std::vector<Paths64> regions; // each with holes of its own: two are always subject and clip

    for (const Path64& a : pieces[0]) {
        Paths64 one;

        for (const Path64& b : pieces[1])
            one.push_back(convexdecomp::minkowskiConvex(a, b));

        regions.push_back(Clipper2Lib::Union(one, Clipper2Lib::FillRule::NonZero));
    }

    for (size_t step = 1; step < regions.size(); step *= 2)
        for (size_t i = 0; i + step < regions.size(); i += 2 * step)
            regions[i] =
                Clipper2Lib::Union(regions[i], regions[i + step], Clipper2Lib::FillRule::NonZero);

    auto near = [](int64_t v) {
        return (v + FINE / 2 - (v + FINE / 2 < 0 ? FINE - 1 : 0)) / FINE;
    };
    sum = std::move(regions[0]);

    for (Path64& p : sum)
        for (Point64& q : p)
            q = Point64(near(q.x), near(q.y)) + A[0] + B[0];

    sum = Clipper2Lib::Union(sum, Clipper2Lib::FillRule::NonZero);

    return true;
}

/// Sum of the filled outlines A and B: positive loops around it, negative ones around its pockets.
/// False when an outline crosses or touches itself; then `sum` is left alone.
inline bool minkowskiFilled(Path64 A, Path64 B, Paths64& sum) {
    bool convexA;
    bool convexB;

    if (!simpleOutline(A, convexA) || !simpleOutline(B, convexB))
        return false;

    if (convexA && convexB) {
        sum = {convexdecomp::minkowskiConvex(A, B)};
        addVertexSumsOnBoundary(sum, A, B);

        return true;
    }

    size_t dense = 0;
    Paths64 out = convolution(A, B, &dense);

    if (dense == 0)
        out = Clipper2Lib::Union(out, Clipper2Lib::FillRule::NonZero);
    else if (!sumOfPieces(
                 A,
                 B,
                 dense,
                 out
             ))
        out = Clipper2Lib::Union(convolution(A, B), Clipper2Lib::FillRule::NonZero);

    addVertexSumsOnBoundary(out, A, B);
    sum = std::move(out);

    return true;
}

/// Positions t at which the outline t - B lies inside the outline A, as positive loops. The same
/// count for the outside of A: walked the other way round, the lines wind -1 times round t where t
/// - B misses the outside, 0 times or more elsewhere. The one exception, A inside t - B, needs a B
/// at least as large as A, which does not fit anyway. False when an outline crosses or touches
/// itself; then `fit` is left alone.
inline bool minkowskiInside(Path64 A, Path64 B, Paths64& fit) {
    bool convex;

    if (!simpleOutline(A, convex) || !simpleOutline(B, convex))
        return false;

    const auto a = Clipper2Lib::GetBounds(A);
    const auto b = Clipper2Lib::GetBounds(B);
    Paths64 out;

    if (b.Width() <= a.Width() && b.Height() <= a.Height()) {
        std::reverse(A.begin(), A.end());
        Clipper2Lib::Clipper64 c;
        c.AddSubject(convolution(A, B));

        if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::Negative, out))
            return false;
    }

    addVertexSumsOnBoundary(out, A, B);
    fit = std::move(out);

    return true;
}

/// Positions t at which the outline t - B meets the material between A[0] and its holes, the other
/// rings of A. False when a ring crosses or touches itself; then `sum` is left alone.
inline bool minkowskiMaterial(const Paths64& A, const Path64& B, Paths64& sum) {
    Paths64 out;
    Paths64 fit;

    if (A.empty() || !minkowskiFilled(A[0], B, out))
        return false;

    for (size_t k = 1; k < A.size(); k++) {
        if (!minkowskiInside(A[k], B, fit))
            return false;

        for (Path64& p : fit) {
            std::reverse(p.begin(), p.end());
            out.push_back(std::move(p));
        }
    }

    sum = std::move(out);

    return true;
}

} // namespace clipfast
} // namespace nest
