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

/// What the corners of a counter-clockwise outline say about it.
enum class Turns {
    back,  // it runs back over itself somewhere
    once,  // convex and round once
    other, // anything else
};

/// Whether an outline is convex and goes round once, or runs back over itself.
inline Turns turnsOf(const Path64& p) {
    const size_t n = p.size();
    int way = 0;
    int first = 0;
    int changes = 0; // how often the outline turns from right to left or back
    bool convex = true;

    for (size_t i = 0; i < n; i++) {
        const Point64& a = p[i];
        const Point64& b = p[(i + 1) % n];
        const Point64& c = p[(i + 2) % n];
        const int s = Clipper2Lib::CrossProductSign(a, b, c);
        const int x = (b.x > a.x) - (b.x < a.x);

        if (s < 0)
            convex = false;

        if (s == 0 && ((b.x > a.x && c.x < b.x) || (b.x < a.x && c.x > b.x) ||
                          (b.y > a.y && c.y < b.y) || (b.y < a.y && c.y > b.y)))
            return Turns::back;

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
        return Turns::once;

    return Turns::other;
}

/// Do two edges of the outline that are no neighbours meet?
inline bool meetsItself(const Path64& p) {
    using Clipper2Lib::CrossProductSign;

    struct Edge {
        int64_t x0;
        int64_t x1;
        int64_t y0;
        int64_t y1;
        size_t i;
    };

    const size_t n = p.size();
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
                return true;
        }

    return false;
}

/// Drops repeated points and makes the outline counter-clockwise. False when it crosses or touches
/// itself.
inline bool simpleOutline(Path64& p, bool& convex) {
    p.erase(std::unique(p.begin(), p.end()), p.end());

    while (p.size() > 1 && p.front() == p.back())
        p.pop_back();

    if (p.size() < 3)
        return false;

    if (Clipper2Lib::Area(p) < 0)
        std::reverse(p.begin(), p.end());

    const Turns turns = turnsOf(p);
    convex = turns == Turns::once;

    if (turns == Turns::back)
        return false;

    return convex || !meetsItself(p);
}

/// The convolution of two outlines from simpleOutline, as closed lines.
class Convolution {
public:
    Convolution(const Path64& A, const Path64& B) : A_(A), B_(B), n_(A.size()), m_(B.size()) {
        sortEdges();
        // vertices of B with edges of A, then the other way round
        turns(
            m_,
            n_,
            0, [&](size_t j, size_t i) {
                return Line(i * m_ + j, (i + 1) % n_ * m_ + j);
            }
        );
        turns(
            n_,
            0,
            1, [&](size_t i, size_t e) {
                return Line(i * m_ + (e - n_), i * m_ + (e - n_ + 1) % m_);
            }
        );
    }

    size_t size() const {
        return lines_.size();
    }

    /// Would a union of the lines be slow? So it is for outlines that are notches all over: the
    /// union walks over all lines at a height for each of their ends.
    bool dense() const {
        double climb = 0;

        for (const Line& l : lines_)
            climb += std::fabs(
                static_cast<double>(
                    A_[l.first / m_].y + B_[l.first % m_].y - A_[l.second / m_].y -
                    B_[l.second % m_].y
                )
            );

        const double height = static_cast<double>(
            Clipper2Lib::GetBounds(A_).Height() + Clipper2Lib::GetBounds(B_).Height()
        );

        return climb / height * static_cast<double>(lines_.size()) > 1e6;
    }

    /// As many lines leave a pair as arrive: follows them until each is used.
    Paths64 loops() {
        std::sort(lines_.begin(), lines_.end());
        Paths64 out;
        std::vector<char> used(lines_.size(), 0);

        for (size_t s = 0; s < lines_.size(); s++) {
            if (used[s])
                continue;

            Path64 loop;

            for (size_t k = s;;) {
                used[k] = 1;
                loop.push_back(A_[lines_[k].first / m_] + B_[lines_[k].first % m_]);
                const uint64_t to = lines_[k].second;

                if (to == lines_[s].first)
                    break;

                k = static_cast<size_t>(
                    std::lower_bound(lines_.begin(), lines_.end(), Line(to, 0)) - lines_.begin()
                );

                while (used[k])
                    k++;
            }

            out.push_back(std::move(loop));
        }

        return out;
    }

private:
    // From (vertex of A) * m + (vertex of B) to another such pair
    using Line = std::pair<uint64_t, uint64_t>;

    static bool lower(const Point64& d) {
        return d.y < 0 || (d.y == 0 && d.x < 0);
    }

    static int side(const Point64& u, const Point64& v) {
        return Clipper2Lib::CrossProductSign(Point64(0, 0), u, u + v);
    }

    /// All edges in the order of their directions. Of equal directions those of A come second.
    void sortEdges() {
        dir_.resize(n_ + m_);

        for (size_t i = 0; i < n_; i++)
            dir_[i] = A_[(i + 1) % n_] - A_[i];

        for (size_t j = 0; j < m_; j++)
            dir_[n_ + j] = B_[(j + 1) % m_] - B_[j];

        std::vector<uint32_t> order(n_ + m_);
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
            const Point64& u = dir_[a];
            const Point64& v = dir_[b];

            if (lower(u) != lower(v))
                return lower(v);

            const int s = side(u, v);

            if (s)
                return s > 0;

            return a >= n_ && b < n_;
        });
        rank_.resize(n_ + m_);

        for (uint32_t k = 0; k < n_ + m_; k++) {
            rank_[order[k]] = k;

            for (int s : {0, 1})
                before_[s].push_back(static_cast<uint32_t>(sorted_[s].size()));

            sorted_[order[k] >= n_].push_back(order[k]);
        }
    }

    /// At every vertex of one outline, whose edges start at `first`, the edges of the `other` one
    /// that lie in its turn.
    template <class MakeLine>
    void turns(
        size_t count,
        size_t first,
        int other,
        const MakeLine& line
    ) {
        const std::vector<uint32_t>& list = sorted_[other];

        for (size_t v = 0; v < count; v++) {
            size_t from = first + (v + count - 1) % count;
            size_t to = first + v;
            const int s = side(dir_[from], dir_[to]);

            if (s == 0)
                continue;

            if (s < 0)
                std::swap(from, to);

            size_t k = before_[other][rank_[from]];
            size_t left = before_[other][rank_[to]] - k;

            if (rank_[from] > rank_[to])
                left += list.size();

            for (; left > 0; left--, k++) {
                if (k == list.size())
                    k = 0;

                Line l = line(v, list[k]);

                if (s < 0)
                    std::swap(l.first, l.second);

                lines_.push_back(l);
            }
        }
    }

    const Path64& A_;
    const Path64& B_;
    const size_t n_;
    const size_t m_;
    std::vector<Point64> dir_;        // of the edges of A, then of B
    std::vector<uint32_t> rank_;      // of each edge in the order of directions
    std::vector<uint32_t> sorted_[2]; // the edges of A and of B in that order
    std::vector<uint32_t> before_[2]; // how many of them come before a rank
    std::vector<Line> lines_;
};

/// The solvers try only the vertices of the feasible region. Positions where two corners meet (a_i
/// - b_j) can lie in the middle of a straight run and are missing from the sum of few edges. They
/// are put back.
class VertexSums {
public:
    explicit VertexSums(Paths64& loops) : loops_(loops) {
    }

    /// Adds the sums of two corners that lie on the edges of the loops.
    void add(const Path64& A, const Path64& negB) {
        if (A.empty() || negB.empty() || static_cast<double>(A.size()) * negB.size() > 4e6)
            return;

        if (!measure())
            return;

        fillGrid();
        extra_.resize(loops_.size());

        for (size_t li = 0; li < loops_.size(); li++)
            extra_[li].resize(loops_[li].size());

        for (const Point64& a : A)
            for (const Point64& b : negB)
                offer(Point64(a.x + b.x, a.y + b.y));

        if (any_)
            for (size_t li = 0; li < loops_.size(); li++)
                insert(loops_[li], extra_[li]);
    }

private:
    struct EdgeRef {
        int loop;
        int idx;
    };

    /// The bounds and the cells of the grid, false when there is nothing to do.
    bool measure() {
        size_t edges = 0;

        for (const Path64& l : loops_) {
            edges += l.size();

            for (const Point64& p : l) {
                minx_ = std::min(minx_, p.x);
                miny_ = std::min(miny_, p.y);
                maxx_ = std::max(maxx_, p.x);
                maxy_ = std::max(maxy_, p.y);
            }
        }

        if (edges == 0 || maxx_ <= minx_ || maxy_ <= miny_)
            return false;

        cells_ =
            std::max(1, std::min(256, static_cast<int>(std::sqrt(static_cast<double>(edges)))));
        cellWidth_ = static_cast<double>(maxx_ - minx_) / cells_;
        cellHeight_ = static_cast<double>(maxy_ - miny_) / cells_;

        return true;
    }

    int cellX(int64_t x) const {
        return std::max(0, std::min(cells_ - 1, static_cast<int>((x - minx_) / cellWidth_)));
    }

    int cellY(int64_t y) const {
        return std::max(0, std::min(cells_ - 1, static_cast<int>((y - miny_) / cellHeight_)));
    }

    /// Sorts the edges into the cells of the grid.
    void fillGrid() {
        grid_.resize(static_cast<size_t>(cells_) * cells_);

        for (size_t li = 0; li < loops_.size(); li++) {
            const Path64& l = loops_[li];

            for (size_t i = 0; i < l.size(); i++) {
                const Point64& p = l[i];
                const Point64& q = l[(i + 1) % l.size()];
                const int x0 = cellX(std::min(p.x, q.x));
                const int x1 = cellX(std::max(p.x, q.x));
                const int y0 = cellY(std::min(p.y, q.y));
                const int y1 = cellY(std::max(p.y, q.y));

                if (static_cast<long long>(x1 - x0 + 1) * (y1 - y0 + 1) > 4 * (cells_ + 1))
                    continue; // long diagonal: skip

                for (int gy = y0; gy <= y1; gy++)
                    for (int gx = x0; gx <= x1; gx++)
                        grid_[static_cast<size_t>(gy) * cells_ + gx].push_back(
                            {static_cast<int>(li), static_cast<int>(i)}
                        );
            }
        }
    }

    /// Is s on the edge from p to q, but at neither end?
    static bool within(const Point64& s, const Point64& p, const Point64& q) {
        if (s.x < std::min(p.x, q.x) || s.x > std::max(p.x, q.x) || s.y < std::min(p.y, q.y) ||
            s.y > std::max(p.y, q.y))
            return false;

        if ((s.x == p.x && s.y == p.y) || (s.x == q.x && s.y == q.y))
            return false;

        return Clipper2Lib::ProductsAreEqual(
            q.x - p.x,
            s.y - p.y,
            q.y - p.y,
            s.x - p.x
        );
    }

    /// Notes the point at the first edge it lies on.
    void offer(const Point64& s) {
        if (s.x < minx_ || s.x > maxx_ || s.y < miny_ || s.y > maxy_)
            return;

        for (const EdgeRef& e : grid_[static_cast<size_t>(cellY(s.y)) * cells_ + cellX(s.x)]) {
            const Path64& l = loops_[e.loop];

            if (within(s, l[e.idx], l[(e.idx + 1) % l.size()])) {
                extra_[e.loop][e.idx].push_back(s);
                any_ = true;
                return;
            }
        }
    }

    /// Puts extra points into a loop.
    static void insert(Path64& loop, std::vector<Path64>& extra) {
        Path64 out;
        out.reserve(loop.size() + 8);

        for (size_t i = 0; i < loop.size(); i++) {
            const Point64 p = loop[i];
            Path64& ex = extra[i];
            out.push_back(p);
            std::sort(ex.begin(), ex.end(), [&p](const Point64& u, const Point64& v) {
                return std::llabs(u.x - p.x) + std::llabs(u.y - p.y) <
                       std::llabs(v.x - p.x) + std::llabs(v.y - p.y);
            });

            for (size_t k = 0; k < ex.size(); k++)
                if (k == 0 || ex[k].x != ex[k - 1].x || ex[k].y != ex[k - 1].y)
                    out.push_back(ex[k]);
        }

        loop.swap(out);
    }

    Paths64& loops_;
    int64_t minx_ = INT64_MAX;
    int64_t miny_ = INT64_MAX;
    int64_t maxx_ = INT64_MIN;
    int64_t maxy_ = INT64_MIN;
    int cells_ = 1; // in each direction
    double cellWidth_ = 0;
    double cellHeight_ = 0;
    std::vector<std::vector<EdgeRef>> grid_;
    std::vector<std::vector<Path64>> extra_; // points to add, per loop and edge
    bool any_ = false;
};

/// The sums of convex pieces are rounded in every step: they work on a grid this much finer.
constexpr int64_t FINE = 16;

/// The outline in convex pieces on the fine grid, measured from its first point: the tolerance of
/// decompose grows with the distance. `points` = corners of all pieces.
inline bool convexPieces(const Path64& ring, std::vector<Path64>& pieces, size_t& points) {
    std::vector<Point> outline;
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
            q.push_back(Point64((ring[i].x - ring[0].x) * FINE, (ring[i].y - ring[0].y) * FINE));

        pieces.push_back(convexdecomp::hull(std::move(q)));
        points += part.size();
    }

    return true;
}

/// The same sum from the sums of convex pieces. They are united in two steps, one piece of A with
/// all of B first: all at once they cross each other too often. False when the pieces have more
/// than four edges per edge of the convolution.
inline bool sumOfPieces(
    const Path64& A,
    const Path64& B,
    size_t lines,
    Paths64& sum
) {
    std::vector<Path64> pieces[2];
    size_t points[2] = {0, 0};

    if (!convexPieces(A, pieces[0], points[0]) || !convexPieces(B, pieces[1], points[1]))
        return false;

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
/// Both come back without repeated points and counter-clockwise. False when an outline crosses or
/// touches itself; then `sum` is left alone.
inline bool minkowskiRegion(Path64& A, Path64& B, Paths64& sum) {
    bool convexA;
    bool convexB;

    if (!simpleOutline(A, convexA) || !simpleOutline(B, convexB))
        return false;

    if (convexA && convexB) {
        sum = {convexdecomp::minkowskiConvex(A, B)};

        return true;
    }

    Convolution lines(A, B);
    Paths64 out;

    if (!lines.dense() || !sumOfPieces(
                              A,
                              B,
                              lines.size(),
                              out
                          ))
        out = Clipper2Lib::Union(lines.loops(), Clipper2Lib::FillRule::NonZero);

    sum = std::move(out);

    return true;
}

/// The same with the sums of two corners that lie on straight edges.
inline bool minkowskiFilled(Path64 A, Path64 B, Paths64& sum) {
    if (!minkowskiRegion(A, B, sum))
        return false;

    VertexSums(sum).add(A, B);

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
        c.AddSubject(Convolution(A, B).loops());

        if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::Negative, out))
            return false;
    }

    VertexSums(out).add(A, B);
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
