#pragma once
// Convex decomposition of a simple polygon and the Minkowski sum of two convex polygons.
//
// Why: the pair no-fit polygon is the Minkowski sum A (+) (-B). Clipper2's MinkowskiSum sweeps one
// outline along the other and unions |A| * |B| quads, which dominates the solve for parts with a few
// dozen vertices or more (measured: 97 % of the placement time). With A and B cut into convex
// pieces, A (+) (-B) is the union of the pairwise sums of the pieces, each built in linear time by
// merging two edge sequences: (reflex vertices of A) * (reflex vertices of B) small convex polygons
// instead of |A| * |B| quads, and the union is the exact FILLED sum (no deep-overlap artifacts).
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
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) a += p[j].x * p[i].y - p[i].x * p[j].y;
    return 0.5 * a;
}

/// Convex pieces of the simple polygon `poly` as lists of vertex indices, counter-clockwise.
/// Returns false (and no pieces) when the polygon could not be decomposed reliably.
inline bool decompose(const std::vector<Point>& poly, std::vector<std::vector<int>>& pieces) {
    pieces.clear();
    const int n = static_cast<int>(poly.size());
    if (n < 3) return false;
    const double area = signedArea(poly);
    if (std::fabs(area) <= 0) return false;
    const bool ccw = area > 0;
    double ext = 0;
    for (auto& p : poly) ext = std::max(ext, std::max(std::fabs(p.x), std::fabs(p.y)));
    const double eps = 1e-12 * std::max(1.0, ext) * std::max(1.0, ext);   // area-scale tolerance

    // working ring in counter-clockwise order
    std::vector<int> ring(n);
    for (int i = 0; i < n; i++) ring[i] = ccw ? i : n - 1 - i;

    // --- ear clipping -> triangles ---
    std::vector<std::vector<int>> tris;
    tris.reserve(n);
    std::vector<int> prev(n), next(n);
    for (int i = 0; i < n; i++) { prev[i] = (i + n - 1) % n; next[i] = (i + 1) % n; }
    auto P = [&](int k) -> const Point& { return poly[ring[k]]; };
    auto isEar = [&](int k) -> bool {
        const Point& a = P(prev[k]); const Point& b = P(k); const Point& c = P(next[k]);
        if (cross(a, b, c) <= eps) return false;                       // reflex or flat
        for (int q = next[next[k]]; q != prev[k]; q = next[q]) {
            const Point& p = P(q);
            if ((p.x == a.x && p.y == a.y) || (p.x == b.x && p.y == b.y) || (p.x == c.x && p.y == c.y)) continue;
            if (cross(a, b, p) >= -eps && cross(b, c, p) >= -eps && cross(c, a, p) >= -eps) return false;
        }
        return true;
    };
    int remaining = n, cur = 0, sinceClip = 0;
    while (remaining > 3) {
        const Point& a = P(prev[cur]); const Point& b = P(cur); const Point& c = P(next[cur]);
        const double cr = cross(a, b, c);
        bool clip = false;
        if (std::fabs(cr) <= eps) {
            // flat vertex: drop it unless it is a spike tip folding back on itself
            const double dot = (a.x - b.x) * (c.x - b.x) + (a.y - b.y) * (c.y - b.y);
            if (dot > 0) return false;                                  // zero-width spike
            clip = true;
        } else if (isEar(cur)) {
            tris.push_back({ring[prev[cur]], ring[cur], ring[next[cur]]});
            clip = true;
        }
        if (clip) {
            next[prev[cur]] = next[cur];
            prev[next[cur]] = prev[cur];
            remaining--;
            sinceClip = 0;
            cur = prev[cur];
        } else {
            cur = next[cur];
            if (++sinceClip > remaining) return false;                  // no ear: not a simple polygon
        }
    }
    if (cross(P(prev[cur]), P(cur), P(next[cur])) > eps)
        tris.push_back({ring[prev[cur]], ring[cur], ring[next[cur]]});
    if (tris.empty()) return false;

    // --- Hertel-Mehlhorn: merge across a diagonal while the union stays convex ---
    auto convexAt = [&](const std::vector<int>& poly_, size_t i) {
        const size_t m = poly_.size();
        return cross(poly[poly_[(i + m - 1) % m]], poly[poly_[i]], poly[poly_[(i + 1) % m]]) >= -eps;
    };
    // Every directed edge of a piece maps to that piece; a diagonal is an edge whose reverse is
    // also present. Each diagonal is examined once, in clipping order.
    std::vector<std::vector<int>> polys = tris;
    std::unordered_map<long long, int> owner;
    auto ekey = [n](int u, int v) { return static_cast<long long>(u) * n + v; };
    for (size_t t = 0; t < polys.size(); t++)
        for (size_t k = 0; k < 3; k++) owner[ekey(polys[t][k], polys[t][(k + 1) % 3])] = static_cast<int>(t);
    for (size_t t = 0; t < tris.size(); t++) {
        for (size_t k = 0; k < 3; k++) {
            const int u = tris[t][k], v = tris[t][(k + 1) % 3];
            auto ia_ = owner.find(ekey(u, v));
            auto ib_ = owner.find(ekey(v, u));
            if (ia_ == owner.end() || ib_ == owner.end() || ia_->second == ib_->second) continue;
            const int pa = ia_->second, pb = ib_->second;
            auto& A = polys[pa];
            auto& B = polys[pb];
            size_t ia = 0, ib = 0;
            while (ia < A.size() && !(A[ia] == u && A[(ia + 1) % A.size()] == v)) ia++;
            while (ib < B.size() && !(B[ib] == v && B[(ib + 1) % B.size()] == u)) ib++;
            if (ia == A.size() || ib == B.size()) continue;
            // A: ... u v ...   B: ... v u ...   merged: A from v round to u, then B after u up to before v
            std::vector<int> M;
            M.reserve(A.size() + B.size() - 2);
            for (size_t q = 0; q < A.size(); q++) M.push_back(A[(ia + 1 + q) % A.size()]);
            for (size_t q = 1; q + 1 < B.size(); q++) M.push_back(B[(ib + 1 + q) % B.size()]);
            if (!(convexAt(M, 0) && convexAt(M, A.size() - 1))) continue;
            owner.erase(ekey(u, v));
            owner.erase(ekey(v, u));
            for (size_t q = 0; q < B.size(); q++) {
                auto it = owner.find(ekey(B[q], B[(q + 1) % B.size()]));
                if (it != owner.end()) it->second = pa;
            }
            A = std::move(M);
            B.clear();
        }
    }

    double sum = 0;
    for (auto& pl : polys) {
        if (pl.size() < 3) continue;
        std::vector<Point> pts;
        pts.reserve(pl.size());
        for (int idx : pl) pts.push_back(poly[idx]);
        const double a = signedArea(pts);
        if (a <= 0) { pieces.clear(); return false; }
        for (size_t k = 0; k < pl.size(); k++)
            if (!convexAt(pl, k)) { pieces.clear(); return false; }
        sum += a;
        pieces.push_back(pl);
    }
    if (std::fabs(sum - std::fabs(area)) > 1e-9 * std::fabs(area) + eps) { pieces.clear(); return false; }
    return true;
}

/// Convex hull (counter-clockwise, no collinear points) of a small integer point set. Used to make a
/// piece exactly convex again after its vertices were rotated and rounded to the integer grid.
inline Clipper2Lib::Path64 hull(Clipper2Lib::Path64 pts) {
    using Clipper2Lib::Point64;
    std::sort(pts.begin(), pts.end(), [](const Point64& a, const Point64& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    pts.erase(std::unique(pts.begin(), pts.end(), [](const Point64& a, const Point64& b) { return a.x == b.x && a.y == b.y; }), pts.end());
    const int n = static_cast<int>(pts.size());
    if (n < 3) return pts;
    auto cr = [](const Point64& o, const Point64& a, const Point64& b) {
        return static_cast<long double>(a.x - o.x) * static_cast<long double>(b.y - o.y) -
               static_cast<long double>(a.y - o.y) * static_cast<long double>(b.x - o.x);
    };
    Clipper2Lib::Path64 h(2 * n);
    int k = 0;
    for (int i = 0; i < n; i++) {
        while (k >= 2 && cr(h[k - 2], h[k - 1], pts[i]) <= 0) k--;
        h[k++] = pts[i];
    }
    for (int i = n - 2, t = k + 1; i >= 0; i--) {
        while (k >= t && cr(h[k - 2], h[k - 1], pts[i]) <= 0) k--;
        h[k++] = pts[i];
    }
    h.resize(k - 1);
    return h;
}

/// Minkowski sum of two convex counter-clockwise polygons (edge merge, linear time).
inline Clipper2Lib::Path64 minkowskiConvex(const Clipper2Lib::Path64& P, const Clipper2Lib::Path64& Q) {
    using Clipper2Lib::Point64;
    const size_t n = P.size(), m = Q.size();
    Clipper2Lib::Path64 out;
    if (n == 0 || m == 0) return out;
    auto lowest = [](const Clipper2Lib::Path64& p) {
        size_t b = 0;
        for (size_t i = 1; i < p.size(); i++)
            if (p[i].y < p[b].y || (p[i].y == p[b].y && p[i].x < p[b].x)) b = i;
        return b;
    };
    size_t i0 = lowest(P), j0 = lowest(Q), i = 0, j = 0;
    out.reserve(n + m);
    while (i < n || j < m) {
        const Point64& p = P[(i0 + i) % n];
        const Point64& q = Q[(j0 + j) % m];
        out.emplace_back(p.x + q.x, p.y + q.y);
        if (i >= n) { j++; continue; }
        if (j >= m) { i++; continue; }
        const Point64& pn = P[(i0 + i + 1) % n];
        const Point64& qn = Q[(j0 + j + 1) % m];
        const long double c = static_cast<long double>(pn.x - p.x) * static_cast<long double>(qn.y - q.y) -
                              static_cast<long double>(pn.y - p.y) * static_cast<long double>(qn.x - q.x);
        if (c > 0) i++;
        else if (c < 0) j++;
        else { i++; j++; }
    }
    return out;
}

} // namespace convexdecomp
} // namespace nest
