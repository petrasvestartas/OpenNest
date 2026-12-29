#pragma once
// Convex decomposition of a simple polygon and the Minkowski sum of two convex polygons.
//
// The sum of two convex polygons is built in linear time by merging two edge sequences. The pieces
// serve the inner fit in sheets that cross or touch themselves: one sum per piece and edge of the
// sheet instead of one quad per pair of edges. All other sums come from ClipperFast.h.
//
// The decomposition is ear clipping followed by Hertel-Mehlhorn merging. It only ever reports
// pieces whose areas add up to the polygon's area and that are convex; otherwise it reports failure
// and the caller keeps the boundary sweep.

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

#include "Point.h"
#include "clipper2/clipper.h"

namespace nest {
namespace convexdecomp {

inline double cross(const Point& o, const Point& a, const Point& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

inline double signedArea(const std::vector<Point>& p) {
    double a = 0;

    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        a += p[j].x * p[i].y - p[i].x * p[j].y;

    return 0.5 * a;
}

using Piece = std::vector<int>; // vertex indices, counter-clockwise

/// Ear clipping: the triangles of `poly`, empty when it is not a simple polygon. `eps` is a
/// tolerance of areas.
class EarClipping {
public:
    EarClipping(const std::vector<Point>& poly, bool ccw, double eps)
        : poly_(poly), eps_(eps), ring_(poly.size()), prev_(poly.size()), next_(poly.size()) {
        const int n = static_cast<int>(poly.size());

        for (int i = 0; i < n; i++) {
            if (ccw)
                ring_[i] = i;
            else
                ring_[i] = n - 1 - i;

            prev_[i] = (i + n - 1) % n;
            next_[i] = (i + 1) % n;
        }
    }

    /// Cuts off ears until nothing is left.
    std::vector<Piece> triangles() {
        std::vector<Piece> found;
        found.reserve(poly_.size());
        int remaining = static_cast<int>(poly_.size());
        int cur = 0;
        int sinceClip = 0;

        while (remaining > 3) {
            const bool flat = std::fabs(corner(cur)) <= eps_;

            if (flat && isSpike(cur))
                return {};

            if (!flat && !isEar(cur)) {
                cur = next_[cur];

                if (++sinceClip > remaining)
                    return {}; // no ear: not a simple polygon

                continue;
            }

            if (!flat)
                found.push_back(triangle(cur));

            next_[prev_[cur]] = next_[cur];
            prev_[next_[cur]] = prev_[cur];
            remaining--;
            sinceClip = 0;
            cur = prev_[cur];
        }

        if (corner(cur) > eps_)
            found.push_back(triangle(cur));

        return found;
    }

private:
    const Point& at(int k) const {
        return poly_[ring_[k]];
    }

    double corner(int k) const {
        return cross(at(prev_[k]), at(k), at(next_[k]));
    }

    Piece triangle(int k) const {
        return {ring_[prev_[k]], ring_[k], ring_[next_[k]]};
    }

    /// Whether the flat vertex `k` is the tip of a zero-width spike.
    bool isSpike(int k) const {
        const Point& a = at(prev_[k]);
        const Point& b = at(k);
        const Point& c = at(next_[k]);

        return (a.x - b.x) * (c.x - b.x) + (a.y - b.y) * (c.y - b.y) > 0;
    }

    /// True when corner k can be cut off.
    bool isEar(int k) const {
        const Point& a = at(prev_[k]);
        const Point& b = at(k);
        const Point& c = at(next_[k]);

        if (cross(a, b, c) <= eps_)
            return false; // reflex or flat

        for (int q = next_[next_[k]]; q != prev_[k]; q = next_[q]) {
            const Point& p = at(q);

            if ((p.x == a.x && p.y == a.y) || (p.x == b.x && p.y == b.y) ||
                (p.x == c.x && p.y == c.y))
                continue;

            if (cross(a, b, p) >= -eps_ && cross(b, c, p) >= -eps_ && cross(c, a, p) >= -eps_)
                return false;
        }

        return true;
    }

    const std::vector<Point>& poly_;
    double eps_;
    std::vector<int> ring_; // ring_ is counter-clockwise; the other two leave out clipped vertices
    std::vector<int> prev_;
    std::vector<int> next_;
};

inline bool convexAt(
    const std::vector<Point>& poly,
    const Piece& piece,
    size_t i,
    double eps
) {
    const size_t m = piece.size();
    return cross(poly[piece[(i + m - 1) % m]], poly[piece[i]], poly[piece[(i + 1) % m]]) >= -eps;
}

/// Where the edge from `u` to `v` begins in `piece`; its size when it has no such edge.
inline size_t edgeIn(const Piece& piece, int u, int v) {
    size_t i = 0;

    while (i < piece.size() && !(piece[i] == u && piece[(i + 1) % piece.size()] == v))
        i++;

    return i;
}

/// Hertel-Mehlhorn: merges the triangles across a diagonal while the union stays convex. Merged
/// pieces are left empty.
inline std::vector<Piece> mergeConvex(
    const std::vector<Point>& poly, const std::vector<Piece>& triangles, double eps
) {
    // Every directed edge of a piece maps to that piece; a diagonal is an edge whose reverse is
    // also present. Each diagonal is examined once, in clipping order.
    std::vector<Piece> pieces = triangles;
    std::unordered_map<long long, int> owner;
    const auto key = [&](int u, int v) {
        return static_cast<long long>(u) * static_cast<int>(poly.size()) + v;
    };

    for (size_t t = 0; t < pieces.size(); t++)
        for (size_t k = 0; k < 3; k++)
            owner[key(pieces[t][k], pieces[t][(k + 1) % 3])] = static_cast<int>(t);

    for (const Piece& triangle : triangles) {
        for (size_t k = 0; k < 3; k++) {
            const int u = triangle[k];
            const int v = triangle[(k + 1) % 3];
            const auto left = owner.find(key(u, v));
            const auto right = owner.find(key(v, u));

            if (left == owner.end() || right == owner.end() || left->second == right->second)
                continue;

            const int kept = left->second;
            Piece& A = pieces[kept];
            Piece& B = pieces[right->second];
            const size_t ia = edgeIn(A, u, v);
            const size_t ib = edgeIn(B, v, u);

            if (ia == A.size() || ib == B.size())
                continue;

            // A: ... u v ...   B: ... v u ...   merged: A from v round to u, then B after u up to
            //                  before v
            Piece merged;
            merged.reserve(A.size() + B.size() - 2);

            for (size_t q = 0; q < A.size(); q++)
                merged.push_back(A[(ia + 1 + q) % A.size()]);

            for (size_t q = 1; q + 1 < B.size(); q++)
                merged.push_back(B[(ib + 1 + q) % B.size()]);

            if (!(convexAt(
                      poly,
                      merged,
                      0,
                      eps
                  ) &&
                    convexAt(
                        poly,
                        merged,
                        A.size() - 1,
                        eps
                    )))
                continue;

            owner.erase(key(u, v));
            owner.erase(key(v, u));

            for (size_t q = 0; q < B.size(); q++) {
                const auto it = owner.find(key(B[q], B[(q + 1) % B.size()]));

                if (it != owner.end())
                    it->second = kept;
            }

            A = std::move(merged);
            B.clear();
        }
    }

    return pieces;
}

/// The area of a piece, 0 when it is not convex and counter-clockwise.
inline double convexArea(const std::vector<Point>& poly, const Piece& piece, double eps) {
    std::vector<Point> points;
    points.reserve(piece.size());

    for (int i : piece)
        points.push_back(poly[i]);

    const double area = signedArea(points);

    if (area <= 0)
        return 0;

    for (size_t k = 0; k < piece.size(); k++)
        if (!convexAt(
                poly,
                piece,
                k,
                eps
            ))
            return 0;

    return area;
}

/// Convex pieces of the simple polygon `poly` as lists of vertex indices, counter-clockwise.
/// Returns false (and no pieces) when the polygon could not be decomposed reliably.
inline bool decompose(const std::vector<Point>& poly, std::vector<Piece>& pieces) {
    pieces.clear();

    if (poly.size() < 3)
        return false;

    const double area = signedArea(poly);

    if (std::fabs(area) <= 0)
        return false;

    double ext = 0;

    for (const Point& p : poly)
        ext = std::max(ext, std::max(std::fabs(p.x), std::fabs(p.y)));

    const double eps = 1e-12 * std::max(1.0, ext) * std::max(1.0, ext); // area-scale tolerance

    const std::vector<Piece> triangles = EarClipping(poly, area > 0, eps).triangles();

    if (triangles.empty())
        return false;

    std::vector<Piece> found;
    double sum = 0;

    for (Piece& piece : mergeConvex(poly, triangles, eps)) {
        if (piece.size() < 3)
            continue;

        const double part = convexArea(poly, piece, eps);

        if (part <= 0)
            return false;

        sum += part;
        found.push_back(std::move(piece));
    }

    if (std::fabs(sum - std::fabs(area)) > 1e-9 * std::fabs(area) + eps)
        return false;

    pieces = std::move(found);

    return true;
}

/// Convex hull (counter-clockwise, no collinear points) of a small integer point set. Used to make
/// a piece exactly convex again after its vertices were rotated and rounded to the integer grid.
inline Clipper2Lib::Path64 hull(Clipper2Lib::Path64 pts) {
    using Clipper2Lib::Point64;

    std::sort(pts.begin(), pts.end(), [](const Point64& a, const Point64& b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    pts.erase(
        std::unique(
            pts.begin(), pts.end(),
            [](const Point64& a, const Point64& b) {
                return a.x == b.x && a.y == b.y;
            }
        ),
        pts.end()
    );
    const int n = static_cast<int>(pts.size());

    if (n < 3)
        return pts;

    auto cr = [](const Point64& o, const Point64& a, const Point64& b) {
        return static_cast<long double>(a.x - o.x) * static_cast<long double>(b.y - o.y) -
               static_cast<long double>(a.y - o.y) * static_cast<long double>(b.x - o.x);
    };
    Clipper2Lib::Path64 h(2 * n);
    int k = 0;

    for (int i = 0; i < n; i++) {
        while (k >= 2 && cr(h[k - 2], h[k - 1], pts[i]) <= 0)
            k--;

        h[k++] = pts[i];
    }

    for (int i = n - 2, t = k + 1; i >= 0; i--) {
        while (k >= t && cr(h[k - 2], h[k - 1], pts[i]) <= 0)
            k--;

        h[k++] = pts[i];
    }

    h.resize(k - 1);

    return h;
}

/// Minkowski sum of two convex counter-clockwise polygons (edge merge, linear time).
inline Clipper2Lib::Path64 minkowskiConvex(
    const Clipper2Lib::Path64& P, const Clipper2Lib::Path64& Q
) {
    using Clipper2Lib::Point64;

    const size_t n = P.size();
    const size_t m = Q.size();
    Clipper2Lib::Path64 out;

    if (n == 0 || m == 0)
        return out;

    auto lowest = [](const Clipper2Lib::Path64& p) {
        size_t b = 0;

        for (size_t i = 1; i < p.size(); i++)
            if (p[i].y < p[b].y || (p[i].y == p[b].y && p[i].x < p[b].x))
                b = i;

        return b;
    };
    size_t i0 = lowest(P);
    size_t j0 = lowest(Q);
    size_t i = 0;
    size_t j = 0;
    out.reserve(n + m);

    while (i < n || j < m) {
        const Point64& p = P[(i0 + i) % n];
        const Point64& q = Q[(j0 + j) % m];
        out.emplace_back(p.x + q.x, p.y + q.y);

        if (i >= n) {
            j++;
            continue;
        }

        if (j >= m) {
            i++;
            continue;
        }

        const Point64& pn = P[(i0 + i + 1) % n];
        const Point64& qn = Q[(j0 + j + 1) % m];
        const long double c =
            static_cast<long double>(pn.x - p.x) * static_cast<long double>(qn.y - q.y) -
            static_cast<long double>(pn.y - p.y) * static_cast<long double>(qn.x - q.x);

        if (c > 0)
            i++;
        else if (c < 0)
            j++;
        else {
            i++;
            j++;
        }
    }

    return out;
}

} // namespace convexdecomp
} // namespace nest
