#include "NfpWorker.h"
#include <climits>
#include <cstdint>
#include <array>
#include "ConvexDecomp.h"
#include <algorithm>
#include <iostream>
#include <cmath>
#include <cstring>
#include <chrono>
#include <thread>
#include <atomic>
#include <unordered_set>
#include <limits>

namespace nest {

// Fast hash combining for integer cache keys (replaces string concatenation)
namespace {
    // Env-gated section timers (NFP_PROFILE): accumulated ns per section, printed by the C API.
    struct ProfTimer {
        std::atomic<long long>* acc;
        std::chrono::steady_clock::time_point t0;
        explicit ProfTimer(std::atomic<long long>* a) : acc(a) {
            if (acc) t0 = std::chrono::steady_clock::now();
        }
        ~ProfTimer() {
            if (acc) acc->fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                        std::chrono::steady_clock::now() - t0).count());
        }
    };
    inline bool profOn() {
        static const bool on = std::getenv("NFP_PROFILE") != nullptr;
        return on;
    }
    inline std::atomic<long long>* prof(int i) {
        return profOn() ? &nest::NfpWorker::ProfNs[i] : nullptr;
    }
    inline void profCount(nest::NfpWorker::ProfCounter c, long long n = 1) {
        if (profOn()) nest::NfpWorker::ProfCount[c].fetch_add(n, std::memory_order_relaxed);
    }
    inline long long pointCount(const Clipper2Lib::Paths64& paths) {
        long long n = 0;
        for (auto& p : paths) n += static_cast<long long>(p.size());
        return n;
    }

    inline uint64_t hashCombine(uint64_t seed, uint64_t v) {
        return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 12) + (seed >> 4));
    }

    inline uint64_t makeProcessKey(int asrc, int bsrc, float aRot, float bRot) {
        uint32_t ar, br;
        std::memcpy(&ar, &aRot, sizeof(float));
        std::memcpy(&br, &bRot, sizeof(float));
        uint64_t k = 0;
        k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(asrc + 1)));
        k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(bsrc + 1)));
        k = hashCombine(k, static_cast<uint64_t>(ar));
        k = hashCombine(k, static_cast<uint64_t>(br));
        return k;
    }

    inline uint64_t makeClipKey(int source, float rotation) {
        uint32_t r;
        std::memcpy(&r, &rotation, sizeof(float));
        return hashCombine(static_cast<uint64_t>(static_cast<uint32_t>(source + 1)),
                           static_cast<uint64_t>(r));
    }
    /// Insert N evenly-spaced points along each polygon edge, preserving vertices.
    NFP densifyPath(const NFP& path, int samplesPerEdge) {
        if (samplesPerEdge <= 0 || path.length() < 2) return path;
        NFP result;
        int n = path.length();
        for (int i = 0; i < n; i++) {
            result.AddPoint(path[i]);
            int next = (i + 1) % n;
            double dx = path[next].x - path[i].x;
            double dy = path[next].y - path[i].y;
            for (int s = 1; s <= samplesPerEdge; s++) {
                double t = static_cast<double>(s) / (samplesPerEdge + 1);
                result.AddPoint(Point(path[i].x + dx * t, path[i].y + dy * t));
            }
        }
        return result;
    }
    struct RotationCandidate {
        std::shared_ptr<NFP> rotatedPart;
        std::vector<std::shared_ptr<NFP>> sheetNfp;
    };

    // ---- fast squeeze-mode hull scoring (S3) -------------------------------------
    // Replicates getHull (D3::polygonHull monotone chain) + polygonArea exactly, but
    // merges two PRE-SORTED point sets per candidate instead of re-sorting every call.

    struct HullPt { double x, y; };

    inline bool hullPtLess(const HullPt& a, const HullPt& b) {
        if (a.x != b.x) return a.x < b.x;
        return a.y < b.y;
    }

    /// Monotone-chain upper hull indices over sorted pts (flipY=true => lower hull).
    /// Identical cross-product expression and pop condition as D3::computeUpperHullIndexes.
    void upperHullIndexes(const std::vector<HullPt>& pts, bool flipY, std::vector<int>& out) {
        int n = static_cast<int>(pts.size());
        out.clear();
        out.resize(2);
        out[0] = 0;
        out[1] = 1;
        int size = 2;
        auto Y = [&](int i) { return flipY ? -pts[i].y : pts[i].y; };
        for (int i = 2; i < n; ++i) {
            while (size > 1) {
                int a = out[size - 2], b = out[size - 1];
                double cr = (pts[b].x - pts[a].x) * (Y(i) - Y(a)) -
                            (Y(b) - Y(a)) * (pts[i].x - pts[a].x);
                if (cr <= 0) --size;
                else break;
            }
            if (size >= static_cast<int>(out.size())) out.resize(size + 1);
            out[size++] = i;
        }
        out.resize(size);
    }

    /// |convex hull area| of sortedA ∪ (sortedB + (dx,dy)). Equivalent to
    /// fabs(polygonArea(*getHull(all points))) — same hull vertex sequence (D3 emits
    /// upper hull right-to-left then lower hull left-to-right) and same shoelace order.
    double hullAreaMergedSorted(const std::vector<HullPt>& A, const std::vector<HullPt>& B,
                                double dx, double dy, std::vector<HullPt>& merged,
                                std::vector<int>& upper, std::vector<int>& lower) {
        merged.clear();
        merged.reserve(A.size() + B.size());
        size_t ia = 0, ib = 0;
        while (ia < A.size() && ib < B.size()) {
            HullPt bb{B[ib].x + dx, B[ib].y + dy};
            if (hullPtLess(bb, A[ia])) { merged.push_back(bb); ++ib; }
            else { merged.push_back(A[ia]); ++ia; }
        }
        for (; ia < A.size(); ++ia) merged.push_back(A[ia]);
        for (; ib < B.size(); ++ib) merged.push_back({B[ib].x + dx, B[ib].y + dy});
        if (merged.size() < 3) return 0;

        upperHullIndexes(merged, false, upper);
        upperHullIndexes(merged, true, lower);
        bool skipLeft = lower[0] == upper[0];
        bool skipRight = lower.back() == upper.back();

        // Walk the hull sequence (no materialization) accumulating the same cyclic
        // shoelace sum as GeometryUtil::polygonArea (j = previous point).
        int lstart = skipLeft ? 1 : 0;
        int lend = static_cast<int>(lower.size()) - (skipRight ? 1 : 0);
        int total = static_cast<int>(upper.size()) + (lend - lstart);
        auto hullAt = [&](int k) -> const HullPt& {
            int u = static_cast<int>(upper.size());
            return k < u ? merged[upper[u - 1 - k]] : merged[lower[lstart + (k - u)]];
        };
        double area = 0;
        for (int i = 0, j = total - 1; i < total; j = i++) {
            const HullPt& pj = hullAt(j);
            const HullPt& pi = hullAt(i);
            area += (pj.x + pi.x) * (pj.y - pi.y);
        }
        return std::fabs(0.5 * area);
    }

    // ---- sliding-compaction ray helpers --------------------------------------------
    // The vertex-replace compaction can only land on feasible-region VERTICES; the
    // score optimum along a slide direction is usually mid-edge. These helpers ray-cast
    // inside the feasible region (first boundary hit) so a part can slide continuously
    // toward the origin (Gomes & Oliveira-style compaction, +1-3pp in the literature).

    /// First crossing t > eps of ray R + t*d with any edge of any region loop
    /// (standard crossing test, half-open vertex rule; collinear edges pass through).
    double rayFirstHit(const std::vector<NFP>& region, double Rx, double Ry,
                       double dx, double dy) {
        double tMin = std::numeric_limits<double>::infinity();
        for (const auto& loop : region) {
            const int n = loop.length();
            for (int i = 0, j = n - 1; i < n; j = i++) {
                const double ax = loop[j].x - Rx, ay = loop[j].y - Ry;
                const double bx = loop[i].x - Rx, by = loop[i].y - Ry;
                const double sa = dx * ay - dy * ax;   // cross(d, a-R)
                const double sb = dx * by - dy * bx;   // cross(d, b-R)
                if (!((sa < 0 && sb >= 0) || (sb < 0 && sa >= 0))) continue;
                const double ex = bx - ax, ey = by - ay;
                const double denom = dx * ey - dy * ex;  // cross(d, b-a)
                if (denom == 0) continue;                 // collinear: slide along it
                const double t = (ax * ey - ay * ex) / denom; // cross(a-R, b-a)/denom
                if (t > 1e-7 && t < tMin) tMin = t;
            }
        }
        return std::isfinite(tMin) ? tMin : 0.0;
    }

    /// Even-odd containment over all region loops. On-boundary (pointInPolygon
    /// nullopt) counts as FEASIBLE — contact landings are valid placements.
    bool regionContains(const std::vector<NFP>& region, double px, double py) {
        Point p(px, py);
        bool inside = false;
        for (const auto& loop : region) {
            auto r = GeometryUtil::pointInPolygon(p, loop);
            if (!r.has_value()) return true;   // on a boundary => feasible
            if (*r) inside = !inside;          // even-odd across loops
        }
        return inside;
    }

    // ---- touching-perimeter (contact-length) scoring ------------------------------
    // Length of the candidate part's boundary that lies ON other placed parts' (or the
    // sheet's) boundary. Used to re-rank near-tie candidates: the bbox/gravity score is
    // indifferent among flush positions (and among ALL positions inside a hole island);
    // contact length prefers snug, interlocking placements (Burke et al. touching
    // perimeter — literature reports +4-8% utilization over bbox-only scoring).

    /// Overlap length between segment (p1,p2) and segment (q1,q2) when collinear
    /// within `tol` (perpendicular distance of both endpoints).
    double segmentContact(const Point& p1, const Point& p2,
                          const Point& q1, const Point& q2, double tol) {
        const double dx = q2.x - q1.x, dy = q2.y - q1.y;
        const double len2 = dx * dx + dy * dy;
        if (len2 < tol * tol) return 0;
        const double invLen = 1.0 / std::sqrt(len2);
        const double d1 = std::fabs(((p1.x - q1.x) * dy - (p1.y - q1.y) * dx) * invLen);
        if (d1 > tol) return 0;
        const double d2 = std::fabs(((p2.x - q1.x) * dy - (p2.y - q1.y) * dx) * invLen);
        if (d2 > tol) return 0;
        double t1 = ((p1.x - q1.x) * dx + (p1.y - q1.y) * dy) / len2;
        double t2 = ((p2.x - q1.x) * dx + (p2.y - q1.y) * dy) / len2;
        if (t1 > t2) std::swap(t1, t2);
        const double o = std::min(t2, 1.0) - std::max(t1, 0.0);
        return o > 0 ? o * std::sqrt(len2) : 0;
    }

    /// The edges of the parts placed on one sheet, at their positions: what contactLength compares
    /// a candidate with. One part is appended per placement, so the coordinates are added up once
    /// per part and not once per candidate position.
    struct PlacedEdges {
        struct Edge { Point from, to; };
        std::vector<Edge> edges;
        std::vector<size_t> firstEdge{0};            // part m owns edges [firstEdge[m], firstEdge[m + 1])
        std::vector<std::array<double, 4>> box;      // {minx, miny, maxx, maxy} of part m

        void add(const NFP& part, double ox, double oy) {
            const int n = part.length();
            for (int j = 0, jp = n - 1; j < n; jp = j++)
                edges.push_back({Point(part[jp].x + ox, part[jp].y + oy), Point(part[j].x + ox, part[j].y + oy)});
            firstEdge.push_back(edges.size());
            const auto bb = GeometryUtil::getPolygonBounds(part);
            box.push_back({bb.x + ox, bb.y + oy, bb.x + bb.width + ox, bb.y + bb.height + oy});
        }
    };

    /// Contact length of `part` shifted by (sx, sy) against all placed parts + the sheet: the sum,
    /// over the part's edges, of the lengths shared with a placed edge or a sheet edge.
    /// partBox: the part's bounding box as the caller scores it; partExtent: {minx, miny, maxx, maxy}
    /// straight from its vertices. Both unshifted.
    /// Cost: every pair (part edge, other edge) used to be tested. Now the other edges are first
    /// reduced to those whose box meets the shifted part's box, usually the few along the contact.
    /// The reduction only drops pairs that add exactly zero, and the remaining pairs are added in
    /// the same order, so the sum is the same number.
    double contactLength(const NFP& part, double sx, double sy, const PlacedEdges& scene,
                         const NFP& sheet, double tol, const std::array<double, 4>& partBox,
                         const std::array<double, 4>& partExtent,
                         std::vector<const PlacedEdges::Edge*>& closeEdges, std::vector<int>& closeSheetEdges) {
        closeEdges.clear();
        closeSheetEdges.clear();
        {
            // parts whose box is clear of the shifted part are skipped as a whole
            const double x0 = partBox[0] + sx - tol, y0 = partBox[1] + sy - tol;
            const double x1 = partBox[2] + sx + tol, y1 = partBox[3] + sy + tol;
            // an edge outside this box fails the per-edge box test below for every edge of the part
            const double ex0 = partExtent[0] + sx - tol, ey0 = partExtent[1] + sy - tol;
            const double ex1 = partExtent[2] + sx + tol, ey1 = partExtent[3] + sy + tol;
            for (size_t m = 0; m < scene.box.size(); m++) {
                const auto& b = scene.box[m];
                if (b[2] < x0 || b[0] > x1 || b[3] < y0 || b[1] > y1) continue;
                for (size_t e = scene.firstEdge[m]; e < scene.firstEdge[m + 1]; e++) {
                    const auto& ed = scene.edges[e];
                    if (std::max(ed.from.x, ed.to.x) < ex0 || std::min(ed.from.x, ed.to.x) > ex1 ||
                        std::max(ed.from.y, ed.to.y) < ey0 || std::min(ed.from.y, ed.to.y) > ey1) continue;
                    closeEdges.push_back(&ed);
                }
            }
            // Sheet edges had no box test: a shared length needs a point of the part within tol of
            // the edge, so twice tol is a safe margin against rounding.
            const double sx0 = ex0 - tol, sy0 = ey0 - tol, sx1 = ex1 + tol, sy1 = ey1 + tol;
            const int sn = sheet.length();
            for (int j = 0, jp = sn - 1; j < sn; jp = j++) {
                if (std::max(sheet[jp].x, sheet[j].x) < sx0 || std::min(sheet[jp].x, sheet[j].x) > sx1 ||
                    std::max(sheet[jp].y, sheet[j].y) < sy0 || std::min(sheet[jp].y, sheet[j].y) > sy1) continue;
                closeSheetEdges.push_back(j);
            }
        }
        if (closeEdges.empty() && closeSheetEdges.empty()) return 0;

        double contact = 0;
        const int pn = part.length();
        const int sn = sheet.length();
        for (int i = 0, ip = pn - 1; i < pn; ip = i++) {
            Point a1(part[ip].x + sx, part[ip].y + sy);
            Point a2(part[i].x + sx, part[i].y + sy);
            const double aMinX = std::min(a1.x, a2.x) - tol, aMaxX = std::max(a1.x, a2.x) + tol;
            const double aMinY = std::min(a1.y, a2.y) - tol, aMaxY = std::max(a1.y, a2.y) + tol;

            for (const PlacedEdges::Edge* ed : closeEdges) {
                const Point& b1 = ed->from;
                const Point& b2 = ed->to;
                if (std::max(b1.x, b2.x) < aMinX || std::min(b1.x, b2.x) > aMaxX ||
                    std::max(b1.y, b2.y) < aMinY || std::min(b1.y, b2.y) > aMaxY) continue;
                contact += segmentContact(a1, a2, b1, b2, tol);
            }
            for (int j : closeSheetEdges) {
                contact += segmentContact(a1, a2, sheet[j == 0 ? sn - 1 : j - 1], sheet[j], tol);
            }
        }
        return contact;
    }

    /// Find a strictly interior point of a loop (area-weighted centroid, falling back
    /// to points between edge midpoints and the centroid). Returns false if none found.
    bool interiorPointOf(const Clipper2Lib::Path64& loop, Clipper2Lib::Point64& out) {
        if (loop.size() < 3) return false;
        double cx = 0, cy = 0, a2 = 0;
        for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
            double cr = static_cast<double>(loop[j].x) * loop[i].y -
                        static_cast<double>(loop[i].x) * loop[j].y;
            a2 += cr;
            cx += (static_cast<double>(loop[j].x) + loop[i].x) * cr;
            cy += (static_cast<double>(loop[j].y) + loop[i].y) * cr;
        }
        if (a2 != 0) {
            Clipper2Lib::Point64 c(static_cast<int64_t>(cx / (3.0 * a2)),
                                   static_cast<int64_t>(cy / (3.0 * a2)));
            if (Clipper2Lib::PointInPolygon(c, loop) == Clipper2Lib::PointInPolygonResult::IsInside) {
                out = c;
                return true;
            }
            // fallback: probe between each edge midpoint and the centroid
            for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
                Clipper2Lib::Point64 m((loop[i].x + loop[j].x) / 2, (loop[i].y + loop[j].y) / 2);
                Clipper2Lib::Point64 probe((m.x + c.x) / 2, (m.y + c.y) / 2);
                if (Clipper2Lib::PointInPolygon(probe, loop) ==
                    Clipper2Lib::PointInPolygonResult::IsInside) {
                    out = probe;
                    return true;
                }
            }
        }
        return false;
    }

    /// Clipper2's MinkowskiSum is a boundary sweep (union of edge quads): its result is an
    /// annulus whose interior CW loop can be an ARTIFACT (B in deep overlap inside A —
    /// forbidden, not a hole). A CW loop is a genuine NFP hole (pocket where B fits) only
    /// if B placed inside it does NOT overlap A. Ac = scaled rotated A; negBc = scaled
    /// NEGATED rotated B (exactly as fed to MinkowskiSum); refPt = interior point of the
    /// loop in the same (pre-B[0]-shift) frame.
    bool isGenuineNfpHole(const Clipper2Lib::Path64& Ac, const Clipper2Lib::Path64& negBc,
                          const Clipper2Lib::Point64& refPt) {
        Clipper2Lib::Path64 bAt;
        bAt.reserve(negBc.size());
        // original B vertex = -negB; B placed with its reference (origin) at refPt
        for (auto& p : negBc) bAt.emplace_back(refPt.x - p.x, refPt.y - p.y);
        Clipper2Lib::Paths64 inter = Clipper2Lib::Intersect(
            Clipper2Lib::Paths64{Ac}, Clipper2Lib::Paths64{bAt}, Clipper2Lib::FillRule::NonZero);
        double interArea = 0;
        for (auto& p : inter) interArea += std::fabs(Clipper2Lib::Area(p));
        double aArea = std::fabs(Clipper2Lib::Area(Ac));
        double bArea = std::fabs(Clipper2Lib::Area(bAt));
        return interArea <= 1e-4 * std::min(aArea, bArea);
    }
    /// Exact Minkowski sum A (+) (-B) of two FILLED outlines as clean loops (positive = region,
    /// negative = pocket where B fits).
    /// Clipper2's MinkowskiSum is a boundary sweep: it covers every translation at which the two
    /// OUTLINES cross, but not the ones where B lies wholly inside A (or A inside B) without the
    /// outlines touching. Those deep overlaps come back as a hole of the result, and when such a
    /// hole touches the outer loop the union emits one self-touching loop, so no per-loop filter
    /// can remove it (measured: a 400 x 100 bar placed INSIDE an L-shaped part). If B + t lies in
    /// A then every vertex of B + t does, so t is in A - b0; likewise t is in a0 - B when A lies in
    /// B + t. Both sets are subsets of the true sum, so adding them fills exactly the missing
    /// region and nothing else: what is left of the holes are genuine pockets.
    // The placement only tries the VERTICES of the feasible region. The boundary sweep left every
    // vertex-to-vertex position (a_i - b_j) that lies on the NFP outline as a vertex, also in the
    // middle of a straight run (two corners meeting, flush edges of equal length); the union of
    // convex sums keeps only the corners. Put those positions back so both constructions offer the
    // same candidates.
    void addVertexSumsOnBoundary(Clipper2Lib::Paths64& loops, const Clipper2Lib::Path64& Ac, const Clipper2Lib::Path64& negBc) {
        using Clipper2Lib::Point64;
        if (loops.empty() || Ac.empty() || negBc.empty()) return;
        if (static_cast<double>(Ac.size()) * negBc.size() > 4e6) return;
        int64_t minx = INT64_MAX, miny = INT64_MAX, maxx = INT64_MIN, maxy = INT64_MIN;
        size_t edges = 0;
        for (auto& l : loops) {
            edges += l.size();
            for (auto& p : l) { minx = std::min(minx, p.x); miny = std::min(miny, p.y); maxx = std::max(maxx, p.x); maxy = std::max(maxy, p.y); }
        }
        if (edges == 0 || maxx <= minx || maxy <= miny) return;
        const int G = std::max(1, std::min(256, static_cast<int>(std::sqrt(static_cast<double>(edges)))));
        const double cw = static_cast<double>(maxx - minx) / G, ch = static_cast<double>(maxy - miny) / G;
        auto cellX = [&](int64_t x) { return std::max(0, std::min(G - 1, static_cast<int>((x - minx) / cw))); };
        auto cellY = [&](int64_t y) { return std::max(0, std::min(G - 1, static_cast<int>((y - miny) / ch))); };
        struct EdgeRef { int loop, idx; };
        std::vector<std::vector<EdgeRef>> grid(static_cast<size_t>(G) * G);
        for (size_t li = 0; li < loops.size(); li++) {
            auto& l = loops[li];
            for (size_t i = 0; i < l.size(); i++) {
                const Point64& p = l[i]; const Point64& q = l[(i + 1) % l.size()];
                const int x0 = cellX(std::min(p.x, q.x)), x1 = cellX(std::max(p.x, q.x));
                const int y0 = cellY(std::min(p.y, q.y)), y1 = cellY(std::max(p.y, q.y));
                if (static_cast<long long>(x1 - x0 + 1) * (y1 - y0 + 1) > 4 * (G + 1)) continue;   // long diagonal: skip
                for (int gy = y0; gy <= y1; gy++)
                    for (int gx = x0; gx <= x1; gx++) grid[static_cast<size_t>(gy) * G + gx].push_back({static_cast<int>(li), static_cast<int>(i)});
            }
        }
        // extra points per edge, keyed by (loop, edge index)
        std::vector<std::vector<std::vector<Point64>>> extra(loops.size());
        for (size_t li = 0; li < loops.size(); li++) extra[li].resize(loops[li].size());
        bool any = false;
        for (auto& a : Ac) {
            for (auto& b : negBc) {
                const Point64 s(a.x + b.x, a.y + b.y);
                if (s.x < minx || s.x > maxx || s.y < miny || s.y > maxy) continue;
                for (auto& e : grid[static_cast<size_t>(cellY(s.y)) * G + cellX(s.x)]) {
                    auto& l = loops[e.loop];
                    const Point64& p = l[e.idx]; const Point64& q = l[(e.idx + 1) % l.size()];
                    if (s.x < std::min(p.x, q.x) || s.x > std::max(p.x, q.x) || s.y < std::min(p.y, q.y) || s.y > std::max(p.y, q.y)) continue;
                    if ((s.x == p.x && s.y == p.y) || (s.x == q.x && s.y == q.y)) continue;
                    if (!Clipper2Lib::ProductsAreEqual(q.x - p.x, s.y - p.y, q.y - p.y, s.x - p.x)) continue;   // not on the edge
                    extra[e.loop][e.idx].push_back(s);
                    any = true;
                    break;
                }
            }
        }
        if (!any) return;
        for (size_t li = 0; li < loops.size(); li++) {
            auto& l = loops[li];
            Clipper2Lib::Path64 out;
            out.reserve(l.size() + 8);
            for (size_t i = 0; i < l.size(); i++) {
                out.push_back(l[i]);
                auto& ex = extra[li][i];
                if (ex.empty()) continue;
                const Point64 p = l[i];
                std::sort(ex.begin(), ex.end(), [&p](const Point64& u, const Point64& v) {
                    return std::llabs(u.x - p.x) + std::llabs(u.y - p.y) < std::llabs(v.x - p.x) + std::llabs(v.y - p.y); });
                for (size_t k = 0; k < ex.size(); k++)
                    if (k == 0 || ex[k].x != ex[k - 1].x || ex[k].y != ex[k - 1].y) out.push_back(ex[k]);
            }
            l.swap(out);
        }
    }

    Clipper2Lib::Paths64 minkowskiNfpLoops(const Clipper2Lib::Path64& Ac, const Clipper2Lib::Path64& negBc) {
        Clipper2Lib::Paths64 sweep = Clipper2Lib::MinkowskiSum(Ac, negBc, true);
        if (Ac.size() < 3 || negBc.size() < 3 || !NfpWorker::SweepFill) return sweep;
        Clipper2Lib::Path64 fillA, fillB;
        fillA.reserve(Ac.size());
        fillB.reserve(negBc.size());
        for (auto& p : Ac) fillA.emplace_back(p.x + negBc[0].x, p.y + negBc[0].y);
        for (auto& p : negBc) fillB.emplace_back(p.x + Ac[0].x, p.y + Ac[0].y);
        if (Clipper2Lib::Area(fillA) < 0) std::reverse(fillA.begin(), fillA.end());
        if (Clipper2Lib::Area(fillB) < 0) std::reverse(fillB.begin(), fillB.end());
        Clipper2Lib::Clipper64 c;
        c.AddSubject(sweep);
        c.AddSubject(Clipper2Lib::Paths64{fillA, fillB});
        Clipper2Lib::Paths64 out;
        if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, out)) return sweep;
        return out;
    }
    /// Inner fit of B in a CONVEX outline C, both scaled: a position is valid when it lies inside every edge of C
    /// moved inwards by the reach of B, so the result is an intersection of half-planes. `negB` is B[0] - B.
    /// Returns false when C is not convex; otherwise `fit` holds one counter-clockwise loop or nothing.
    /// With `slack` > 0 (NestConfig::exactFit) a part that fits is given the region widened by `slack` on every side,
    /// so a region of zero width (the part is exactly as wide as the sheet) and positions on its very edge keep an
    /// area through the integer steps that follow; snapOntoSheet then brings the chosen position back onto the sheet.
    bool convexInnerFit(Clipper2Lib::Path64 C, const Clipper2Lib::Path64& negB, Clipper2Lib::Paths64& fit, double slack = 0) {
        struct P { double x, y; };
        C.erase(std::unique(C.begin(), C.end()), C.end());
        while (C.size() > 1 && C.front() == C.back()) C.pop_back();
        const size_t n = C.size();
        if (n < 3) return false;
        if (Clipper2Lib::Area(C) < 0) std::reverse(C.begin(), C.end());
        double turned = 0;
        for (size_t i = 0; i < n; i++) {
            const auto &a = C[i], &b = C[(i + 1) % n], &c = C[(i + 2) % n];
            const double ux = double(b.x - a.x), uy = double(b.y - a.y), vx = double(c.x - b.x), vy = double(c.y - b.y);
            const double cross = ux * vy - uy * vx, dot = ux * vx + uy * vy;
            if (cross < 0 || (cross == 0 && dot < 0)) return false;
            turned += std::atan2(cross, dot);
        }
        if (turned > 3 * M_PI) return false;              // winds round more than once

        const double ox = double(C[0].x), oy = double(C[0].y);   // small numbers for the products
        double x0 = 0, y0 = 0, x1 = 0, y1 = 0, nx0 = 0, ny0 = 0, nx1 = 0, ny1 = 0;
        for (auto& p : C) { x0 = std::min(x0, p.x - ox); x1 = std::max(x1, p.x - ox); y0 = std::min(y0, p.y - oy); y1 = std::max(y1, p.y - oy); }
        for (auto& p : negB) { nx0 = std::min(nx0, double(p.x)); nx1 = std::max(nx1, double(p.x)); ny0 = std::min(ny0, double(p.y)); ny1 = std::max(ny1, double(p.y)); }
        std::vector<P> region, next;
        auto cut = [&](double wider) {
        region = {{x0 + nx0 - wider, y0 + ny0 - wider}, {x1 + nx1 + wider, y0 + ny0 - wider},
                  {x1 + nx1 + wider, y1 + ny1 + wider}, {x0 + nx0 - wider, y1 + ny1 + wider}};
        for (size_t i = 0; i < n && !region.empty(); i++) {
            const auto &a = C[i], &b = C[(i + 1) % n];
            const double ux = double(b.x - a.x), uy = double(b.y - a.y);
            double reach = -std::numeric_limits<double>::infinity();
            for (auto& p : negB) reach = std::max(reach, ux * p.y - uy * p.x);
            const double limit = ux * (a.y - oy) - uy * (a.x - ox) + reach - wider * std::hypot(ux, uy);
            next.clear();
            for (size_t k = 0; k < region.size(); k++) {
                const P p = region[k], q = region[(k + 1) % region.size()];
                const double dp = ux * p.y - uy * p.x - limit, dq = ux * q.y - uy * q.x - limit;
                if (dp >= 0) next.push_back(p);
                if ((dp > 0 && dq < 0) || (dp < 0 && dq > 0)) {
                    const double t = dp / (dp - dq);
                    next.push_back({p.x + t * (q.x - p.x), p.y + t * (q.y - p.y)});
                }
            }
            region.swap(next);
        }
        };
        cut(slack > 0 ? 0.5 : 0);                         // half a step: what the rounding of the input can hide
        if (slack > 0 && !region.empty()) cut(std::max(slack, 1.0));
        Clipper2Lib::Path64 loop;
        loop.reserve(region.size());
        for (auto& p : region) {
            const Clipper2Lib::Point64 q(std::llround(p.x + ox), std::llround(p.y + oy));
            if (loop.empty() || !(loop.back() == q)) loop.push_back(q);
        }
        while (loop.size() > 1 && loop.front() == loop.back()) loop.pop_back();
        fit.clear();
        if (loop.size() >= 3 && Clipper2Lib::Area(loop) > 0) fit.push_back(std::move(loop));
        return true;
    }

    /// The positions at which B crosses the outline C, both scaled; `negB` is B[0] - B. Each convex piece of B is
    /// swept along each edge of C as one polygon. Sweeping the outlines takes |C| x |B| quads that overlap each other
    /// along a long edge, which is slow for parts with many vertices; it stays for a B that has no decomposition.
    Clipper2Lib::Paths64 edgeSweep(const Clipper2Lib::Path64& C, const NFP& B, const Clipper2Lib::Path64& negB) {
        std::vector<std::vector<int>> pieces;
        if (!convexdecomp::decompose(B.Points, pieces)) return Clipper2Lib::MinkowskiSum(C, negB, true);
        Clipper2Lib::Paths64 hulls, sweep;
        for (auto& piece : pieces) {
            Clipper2Lib::Path64 h;
            h.reserve(piece.size());
            for (int i : piece) h.push_back(negB[i]);
            h = convexdecomp::hull(std::move(h));
            if (h.size() >= 3) hulls.push_back(std::move(h));
        }
        sweep.reserve(C.size() * hulls.size());
        for (size_t i = 0; i < C.size(); i++) {
            const auto &a = C[i], &b = C[(i + 1) % C.size()];
            if (a == b) continue;
            for (auto& h : hulls) sweep.push_back(convexdecomp::minkowskiConvex({a, b}, h));
        }
        return sweep;
    }
    /// Inner-fit loops of B in the simple outline C: the positions of B's reference vertex B[0]
    /// for which B lies inside C. B + t is inside C exactly when one vertex of it is (t in C - b0)
    /// and the two OUTLINES do not cross, and the translations at which they cross are the boundary
    /// sweep of C with -B. So, in reference-point coordinates, IFP = C minus (sweep + B[0]).
    /// One Clipper sweep and one difference; replaces the Boost.Polygon convolution of a frame with
    /// C as its hole, which could crash on near-degenerate input (see tests).
    std::vector<std::shared_ptr<NFP>> clipperInnerFit(const NFP& C, const NFP& B, double slack = 0) {
        const double scale = 10000000;
        std::vector<std::shared_ptr<NFP>> out;
        if (C.length() < 3 || B.length() < 3) return out;
        Clipper2Lib::Path64 Cc = ClipperUtil::ScaleUpPaths(C, scale);
        Clipper2Lib::Path64 negB;
        negB.reserve(B.length());
        const int64_t b0x = std::llround(B[0].x * scale), b0y = std::llround(B[0].y * scale);
        // -B moved by +B[0]: the sweep then is in reference-point coordinates directly
        for (int i = 0; i < B.length(); i++)
            negB.emplace_back(b0x - std::llround(B[i].x * scale), b0y - std::llround(B[i].y * scale));
        Clipper2Lib::Paths64 fit;
        if (!convexInnerFit(Cc, negB, fit, slack * scale)) {
            const Clipper2Lib::Paths64 sweep = edgeSweep(Cc, B, negB);
            Clipper2Lib::Clipper64 c;
            c.AddSubject(Clipper2Lib::Paths64{Cc});
            c.AddClip(sweep);
            if (!c.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, fit)) return out;
        }
        for (auto& loop : fit) {
            if (loop.size() < 3) continue;
            auto n = std::make_shared<NFP>();
            n->Points.reserve(loop.size());
            for (auto& pt : loop) n->AddPoint(Point(pt.x / scale, pt.y / scale));
            out.push_back(n);
        }
        return out;
    }
    /// NestConfig::exactFit: the position (px, py) of `part`, taken from a sheet region widened by `slack`, is moved
    /// back so that every point of the part lies on the convex `sheet`. The move is at most a few times `slack`; a
    /// position that would need more is left alone, as is every position on a sheet that is not convex.
    void snapOntoSheet(const NFP& sheet, const NFP& part, double& px, double& py, double slack) {
        const int n = sheet.length(), m = part.length();
        if (n < 3 || m < 1 || !(slack > 0)) return;
        double area = 0, size = 0;
        for (int i = 0; i < n; i++) {
            const auto &a = sheet[i], &b = sheet[(i + 1) % n];
            area += a.x * b.y - b.x * a.y;
            size = std::max(size, std::hypot(b.x - a.x, b.y - a.y));
        }
        const double way = area < 0 ? -1.0 : 1.0;
        for (int i = 0; i < n; i++) {
            const auto &a = sheet[i], &b = sheet[(i + 1) % n], &c = sheet[(i + 2) % n];
            if (way * ((b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x)) < -1e-12 * size * size) return;
        }
        double x = px, y = py;
        for (int round = 0; round < 6; round++) {
            double worst = 0;
            for (int i = 0; i < n; i++) {
                const auto &a = sheet[i], &b = sheet[(i + 1) % n];
                const double len = std::hypot(b.x - a.x, b.y - a.y);
                if (!(len > 0)) continue;
                const double nx = -way * (b.y - a.y) / len, ny = way * (b.x - a.x) / len;   // into the sheet
                double depth = std::numeric_limits<double>::infinity();
                for (int k = 0; k < m; k++) depth = std::min(depth, nx * (part[k].x + x - a.x) + ny * (part[k].y + y - a.y));
                if (depth < 0) { x -= depth * nx; y -= depth * ny; worst = std::max(worst, -depth); }
            }
            if (worst <= 1e-13 * size) break;
        }
        if (std::hypot(x - px, y - py) <= 4 * slack) { px = x; py = y; }
    }
    /// Brunn-Minkowski plausibility of an OUTER pair NFP: A (+) (-B) of two connected shapes is one
    /// region of area >= (sqrt|A| + sqrt|B|)^2. The Boost convolution used for parts WITH holes
    /// (Process2) occasionally returns a degenerate sliver instead (measured: a 35-vertex plate with
    /// 11 slit/sliver holes @177.59 deg vs a small part @180 deg gave a 15-point blob far from A ->
    /// the engine placed the small part ON the plate, 110320 mm^2 overlap). Such a result must
    /// never be trusted.
    bool outerNfpPlausible(const std::vector<std::shared_ptr<NFP>>& nfp, const NFP& A, const NFP& B) {
        if (nfp.empty() || !nfp.front() || nfp.front()->length() < 3) return false;
        const double aA = std::fabs(GeometryUtil::polygonArea(A));
        const double aB = std::fabs(GeometryUtil::polygonArea(B));
        const double lb = (std::sqrt(aA) + std::sqrt(aB)) * (std::sqrt(aA) + std::sqrt(aB));
        return std::fabs(GeometryUtil::polygonArea(*nfp.front())) >= 0.98 * lb;
    }
} // anonymous namespace

// --- Static member initialization ---
std::atomic<long long> NfpWorker::ProfNs[8];
std::atomic<long long> NfpWorker::ProfCount[NfpWorker::kProfCounters];

void NfpWorker::profReset() {
    for (auto& t : ProfNs) t = 0;
    for (auto& c : ProfCount) c = 0;
}

void NfpWorker::profPrint() {
    auto ms = [](int i) { return ProfNs[i].load() / 1e6; };
    auto n = [](ProfCounter c) { return ProfCount[c].load(); };
    // Timers are summed over all threads: compare them with CPU time, not with wall time.
    std::fprintf(stderr, "[NFP_PROFILE] ms: pairLookup+shift=%.0f union=%.0f difference=%.0f convert+score=%.0f "
                         "(contact %.0f) innerFit=%.0f pairCompute=%.0f\n",
                 ms(0), ms(1), ms(6), ms(2), ms(3), ms(4), ms(5));
    std::fprintf(stderr, "[NFP_PROFILE] steps=%lld noPosition=%lld orientations=%lld emptyDifference=%lld seededUnions=%lld "
                         "unionPoints in=%lld out=%lld positions=%lld contactEvals=%lld noRoomSkips=%lld equivalentSkips=%lld\n",
                 n(kSteps), n(kStepsNoPosition), n(kRotationCands), n(kDiffEmpty), n(kUnionSeeded),
                 n(kUnionInPoints), n(kUnionOutPoints), n(kPositions), n(kContactEvals), n(kNoRoomSkips), n(kEquivalentSkips));
    std::fprintf(stderr, "[NFP_PROFILE] pairLookups=%lld transformed=%lld pairsComputed=%lld innerFitsComputed=%lld\n",
                 n(kPairLookups), n(kPairTransforms), n(kPairComputed), n(kInnerComputed));
}
bool NfpWorker::SymmetricNfp = false;
bool NfpWorker::LegacyNfp = false;
bool NfpWorker::ConvexNfp = true;
bool NfpWorker::SweepFill = true;
bool NfpWorker::EnableCaches = true;
bool NfpWorker::UseParallel = false;
std::atomic<bool> NfpWorker::Abort{false};
std::atomic<long long> NfpWorker::DeadlineSteadyMs{0};

int NfpWorker::maxThreads() {
    // One cap for every thread fan-out of the engine. NFP_THREADS (>0) limits it, e.g. on a shared
    // machine; the thread count never changes a result (see launchWorkersParallel).
    static const int cap = []() {
        int hw = static_cast<int>(std::thread::hardware_concurrency());
        if (hw < 1) hw = 1;
        if (const char* e = std::getenv("NFP_THREADS")) {
            int t = std::atoi(e);
            if (t > 0) hw = t;
        }
        return hw;
    }();
    return cap;
}

bool NfpWorker::aborted() {
    if (Abort.load(std::memory_order_relaxed)) return true;
    long long dl = DeadlineSteadyMs.load(std::memory_order_relaxed);
    if (dl == 0) return false;
    long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
    return now >= dl;
}

// =============================================================================
// Simple utility methods
// =============================================================================

std::shared_ptr<NFP> NfpWorker::clone(const NFP& nfp) {
    auto newnfp = std::make_shared<NFP>();
    newnfp->source = nfp.source;
    newnfp->forbiddenLobe = nfp.forbiddenLobe;
    newnfp->Points.reserve(nfp.length());
    for (int i = 0; i < nfp.length(); i++) {
        newnfp->AddPoint(Point(nfp[i].x, nfp[i].y));
    }
    if (!nfp.children.empty()) {
        newnfp->children.reserve(nfp.children.size());
        for (size_t i = 0; i < nfp.children.size(); i++) {
            auto& child = nfp.children[i];
            auto newchild = std::make_shared<NFP>();
            newchild->forbiddenLobe = child->forbiddenLobe;
            newchild->Points.reserve(child->length());
            for (int j = 0; j < child->length(); j++) {
                newchild->AddPoint(Point((*child)[j].x, (*child)[j].y));
            }
            newnfp->children.push_back(newchild);
        }
    }
    return newnfp;
}

std::vector<std::shared_ptr<NFP>> NfpWorker::cloneNfp(const std::vector<std::shared_ptr<NFP>>& nfp, bool inner) {
    // Empty = a "no NFP" cache doc (a pair whose Minkowski produced nothing, or one skipped by an
    // abort/deadline). front() on it was an access violation; an empty clone is the correct identity.
    if (nfp.empty()) return {};
    if (!inner) {
        return { clone(*nfp.front()) };
    }
    std::vector<std::shared_ptr<NFP>> newnfp;
    newnfp.reserve(nfp.size());
    for (size_t i = 0; i < nfp.size(); i++) {
        newnfp.push_back(clone(*nfp[i]));
    }
    return newnfp;
}

NFP NfpWorker::rotatePolygon(const NFP& polygon, float degrees) {
    NFP rotated;
    double angle = degrees * M_PI / 180.0;
    double cosA = std::cos(angle);
    double sinA = std::sin(angle);

    for (int i = 0; i < polygon.length(); i++) {
        double x = polygon[i].x;
        double y = polygon[i].y;
        double x1 = x * cosA - y * sinA;
        double y1 = x * sinA + y * cosA;
        rotated.AddPoint(Point(x1, y1));
    }

    if (!polygon.children.empty()) {
        for (size_t j = 0; j < polygon.children.size(); j++) {
            auto childRotated = std::make_shared<NFP>(rotatePolygon(*polygon.children[j], degrees));
            rotated.children.push_back(childRotated);
        }
    }
    return rotated;
}

std::shared_ptr<NFP> NfpWorker::getHull(const NFP& polygon) {
    std::vector<std::vector<double>> points(polygon.length());
    for (int i = 0; i < polygon.length(); i++) {
        points[i] = {polygon[i].x, polygon[i].y};
    }

    auto hullpoints = D3::polygonHull(points);
    if (hullpoints.empty()) {
        return std::make_shared<NFP>(polygon);
    }

    auto hull = std::make_shared<NFP>();
    for (size_t i = 0; i < hullpoints.size(); i++) {
        hull->AddPoint(Point(hullpoints[i][0], hullpoints[i][1]));
    }
    return hull;
}

// =============================================================================
// Smart rotations — per-part own orientations + candidate ordering
// =============================================================================

namespace {
    inline double circularDistDeg(double a, double b) {
        double d = std::fmod(std::fabs(a - b), 360.0);
        return d > 180.0 ? 360.0 - d : d;
    }
    // Append `a` unless an angle within 0.5 deg is already present.
    inline void addAngleDedup(std::vector<float>& list, float a) {
        for (float b : list)
            if (circularDistDeg(a, b) < 0.5) return;
        list.push_back(a);
    }
}

float NfpWorker::normalizeOwnAngle(double degrees) {
    // Snap to the 1/1024-degree lattice (exactly representable in float below 360, so sums and
    // differences of engine angles are exact and rotation-keyed caches see identical bits).
    double a = std::fmod(degrees, 360.0);
    if (a < 0) a += 360.0;
    a = std::round(a * 1024.0) / 1024.0;
    if (a >= 360.0) a -= 360.0;
    return static_cast<float>(a);
}

bool NfpWorker::latticeAngle(float degrees) {
    if (!(degrees >= 0.0f) || degrees >= 360.0f) return false;
    const float k = degrees * 1024.0f;       // exact (power-of-two scale)
    return k == std::floor(k);
}

std::vector<float> NfpWorker::computeOwnAngles(const NFP& polygon) {
    std::vector<float> out;
    const int n = polygon.length();
    if (n < 3) return out;

    // theta_mrr: rotating calipers. The min-area enclosing rectangle has a side collinear with a
    // hull edge; for every hull edge (direction phi) rotate the hull by -phi and measure its
    // axis-aligned bbox. Rotating the PART by -phi then aligns that rectangle with the sheet.
    double thetaMrr = 0;
    bool haveMrr = false;
    auto hull = getHull(polygon);
    const int hn = hull ? hull->length() : 0;
    if (hn >= 3) {
        double bestArea = std::numeric_limits<double>::infinity();
        for (int e = 0; e < hn; e++) {
            const Point& p0 = (*hull)[e];
            const Point& p1 = (*hull)[(e + 1) % hn];
            const double dx = p1.x - p0.x, dy = p1.y - p0.y;
            if (dx * dx + dy * dy < 1e-18) continue;
            const double phi = std::atan2(dy, dx);
            const double c = std::cos(-phi), s = std::sin(-phi);
            double mnx = std::numeric_limits<double>::infinity(), mny = mnx;
            double mxx = -mnx, mxy = -mnx;
            for (int k = 0; k < hn; k++) {
                const double x = (*hull)[k].x * c - (*hull)[k].y * s;
                const double y = (*hull)[k].x * s + (*hull)[k].y * c;
                mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                mny = std::min(mny, y); mxy = std::max(mxy, y);
            }
            const double area = (mxx - mnx) * (mxy - mny);
            if (area < bestArea * (1.0 - 1e-9)) {
                bestArea = area;
                thetaMrr = -phi * 180.0 / M_PI;
                haveMrr = true;
            }
        }
    }

    // theta_le: make the longest OUTLINE edge horizontal.
    double thetaLe = 0, bestLen2 = -1;
    for (int e = 0; e < n; e++) {
        const Point& p0 = polygon[e];
        const Point& p1 = polygon[(e + 1) % n];
        const double dx = p1.x - p0.x, dy = p1.y - p0.y;
        const double l2 = dx * dx + dy * dy;
        if (l2 > bestLen2) {
            bestLen2 = l2;
            thetaLe = -std::atan2(dy, dx) * 180.0 / M_PI;
        }
    }

    if (haveMrr)
        for (int j = 0; j < 4; j++) addAngleDedup(out, normalizeOwnAngle(thetaMrr + 90.0 * j));
    if (bestLen2 > 0)
        for (int j = 0; j < 4; j++) addAngleDedup(out, normalizeOwnAngle(thetaLe + 90.0 * j));
    return out;
}

std::vector<float> NfpWorker::smartCandidateAngles(float geneAngle, const std::vector<float>& own,
                                                   const NestConfig& config) {
    std::vector<float> list;
    list.push_back(geneAngle);
    for (float a : own) addAngleDedup(list, a);
    if (config.rotationTiltDeg > 0) {
        for (float a : own) {
            addAngleDedup(list, normalizeOwnAngle(static_cast<double>(a) - config.rotationTiltDeg));
            addAngleDedup(list, normalizeOwnAngle(static_cast<double>(a) + config.rotationTiltDeg));
        }
    }
    const int nSensible = static_cast<int>(list.size());   // gene + own + tilts (never trimmed)

    // Grid fill-ins, nearest the gene first. Same float expression as the GA's genes
    // (k * (360/N)) so grid angles hit the same cache keys the GA population uses.
    const int N = config.rotations > 0 ? config.rotations : 1;
    const float step = 360.0f / N;
    std::vector<std::pair<double, int>> grid;
    grid.reserve(N);
    for (int k = 0; k < N; k++)
        grid.push_back({circularDistDeg(static_cast<float>(k) * step, geneAngle), k});
    std::stable_sort(grid.begin(), grid.end(),
                     [](const std::pair<double, int>& a, const std::pair<double, int>& b) {
                         return a.first < b.first;
                     });

    int cap = std::max(8, (nSensible - 1) + 4);                       // max(8, |S|+4)
    cap = std::min(cap, std::max(config.rotationCandidateCap, nSensible));
    for (auto& g : grid) {
        if (static_cast<int>(list.size()) >= cap) break;
        addAngleDedup(list, static_cast<float>(g.second) * step);
    }
    return list;
}

// =============================================================================
// Fit-angle rescue — rotations at which a part's bounding box fits the sheet's
// =============================================================================

std::vector<float> NfpWorker::computeFitAngles(const NFP& part, const NFP& sheet, int maxAngles) {
    std::vector<float> out;
    if (part.length() < 3 || sheet.length() < 3 || maxAngles <= 0) return out;
    const auto sb = GeometryUtil::getPolygonBounds(sheet);
    const double W = sb.width, H = sb.height;
    if (!(W > 0 && H > 0)) return out;

    // The axis-aligned bbox of a rotated part equals that of its rotated convex hull.
    auto hull = getHull(part);
    const NFP& hp = (hull && hull->length() >= 3) ? *hull : part;
    const int hn = hp.length();
    const double tol = 1e-9 * std::max(W, H);

    // slack(theta) = max(bboxW - W, bboxH - H) of the part rotated by theta degrees (same
    // convention as rotatePolygon). slack < 0  <=>  the bbox fits strictly inside the sheet's.
    auto slack = [&](double deg) {
        const double a = deg * M_PI / 180.0, c = std::cos(a), s = std::sin(a);
        double mnx = std::numeric_limits<double>::infinity(), mny = mnx;
        double mxx = -mnx, mxy = -mnx;
        for (int k = 0; k < hn; k++) {
            const double x = hp[k].x * c - hp[k].y * s;
            const double y = hp[k].x * s + hp[k].y * c;
            mnx = std::min(mnx, x); mxx = std::max(mxx, x);
            mny = std::min(mny, y); mxy = std::max(mxy, y);
        }
        return std::max((mxx - mnx) - W, (mxy - mny) - H);
    };
    auto feasible = [&](double deg) { return slack(deg) < -tol; };

    // Coarse scan of [0,360) at 0.25 deg, then bisection-refine every interval boundary.
    const int N = 1440;
    const double step = 360.0 / N;
    std::vector<char> ok(N);
    std::vector<double> sl(N);
    int nOk = 0, kBest = 0;
    for (int k = 0; k < N; k++) {
        sl[k] = slack(k * step);
        ok[k] = sl[k] < -tol;
        nOk += ok[k];
        if (sl[k] < sl[kBest]) kBest = k;
    }
    if (nOk == N) return out;   // fits at every angle: the bbox cannot explain a failure

    if (nOk == 0) {
        // A window narrower than the scan step: golden-section minimise slack around the best
        // sample (slack is piecewise smooth, locally unimodal at this scale).
        double lo = (kBest - 1) * step, hi = (kBest + 1) * step;
        const double g = 0.5 * (std::sqrt(5.0) - 1.0);
        double x1 = hi - g * (hi - lo), x2 = lo + g * (hi - lo);
        double f1 = slack(x1), f2 = slack(x2);
        for (int it = 0; it < 80; it++) {
            if (f1 < f2) { hi = x2; x2 = x1; f2 = f1; x1 = hi - g * (hi - lo); f1 = slack(x1); }
            else         { lo = x1; x1 = x2; f1 = f2; x2 = lo + g * (hi - lo); f2 = slack(x2); }
        }
        const double xm = 0.5 * (lo + hi);
        if (slack(xm) < -tol) out.push_back(normalizeOwnAngle(xm));
        return out;
    }

    // Walk the circle from an infeasible sample so that every feasible run is closed.
    int k0 = 0;
    while (ok[k0]) k0++;
    auto refine = [&](double bad, double good) {   // boundary between an infeasible and a feasible angle
        for (int it = 0; it < 40; it++) {
            const double mid = 0.5 * (bad + good);
            if (feasible(mid)) good = mid; else bad = mid;
        }
        return good;
    };
    struct Run { double lo, hi; };
    std::vector<Run> runs;
    double runLo = 0;
    for (int t = 1; t <= N; t++) {
        const int prev = (k0 + t - 1) % N, cur = (k0 + t) % N;
        const double aPrev = (k0 + t - 1) * step, aCur = (k0 + t) * step;   // unwrapped
        if (ok[cur] && !ok[prev]) runLo = refine(aPrev, aCur);
        else if (!ok[cur] && ok[prev]) runs.push_back({runLo, refine(aCur, aPrev)});
    }
    std::stable_sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) {
        return (a.hi - a.lo) > (b.hi - b.lo);
    });
    for (const auto& r : runs) {
        if (static_cast<int>(out.size()) >= maxAngles) break;
        addAngleDedup(out, normalizeOwnAngle(0.5 * (r.lo + r.hi)));
    }
    return out;
}

std::vector<float> NfpWorker::computeFitSteps(const NFP& part, int steps, const std::vector<float>& tried,
                                              const NFP& sheet, const std::vector<std::pair<double, double>>& sheets,
                                              int maxAngles) {
    std::vector<float> out;
    if (part.length() < 3 || sheet.length() < 3 || steps < 1 || maxAngles < 1) return out;
    auto hull = getHull(part);
    const NFP& hp = (hull && hull->length() >= 3) ? *hull : part;
    auto fits = [&](double degrees, double W, double H) {
        const double a = degrees * M_PI / 180.0, c = std::cos(a), s = std::sin(a);
        double mnx = std::numeric_limits<double>::infinity(), mny = mnx, mxx = -mnx, mxy = -mnx;
        for (int k = 0; k < hp.length(); k++) {
            const double x = hp[k].x * c - hp[k].y * s, y = hp[k].x * s + hp[k].y * c;
            mnx = std::min(mnx, x); mxx = std::max(mxx, x);
            mny = std::min(mny, y); mxy = std::max(mxy, y);
        }
        const double tol = 1e-6 * std::max(W, H);
        return mxx - mnx <= W + tol && mxy - mny <= H + tol;
    };
    for (float angle : tried)
        for (const auto& size : sheets)
            if (fits(angle, size.first, size.second)) return out;

    const auto sb = GeometryUtil::getPolygonBounds(sheet);
    std::vector<int> fitting;
    for (int k = 0; k < steps; k++)
        if (fits(k * 360.0 / steps, sb.width, sb.height)) fitting.push_back(k);
    const int n = static_cast<int>(fitting.size()), count = std::min(n, maxAngles);
    for (int m = 0; m < count; m++)                  // the middle one of each of `count` equal ranges
        out.push_back(static_cast<float>(fitting[(2 * m + 1) * static_cast<long long>(n) / (2 * count)]) * (360.0f / steps));
    return out;
}

NFP NfpWorker::getFrame(const NFP& A) {
    auto bounds = GeometryUtil::getPolygonBounds(A);

    bounds.width *= 1.1;
    bounds.height *= 1.1;
    bounds.x -= 0.5 * (bounds.width - (bounds.width / 1.1));
    bounds.y -= 0.5 * (bounds.height - (bounds.height / 1.1));

    NFP frame;
    frame.push(Point(bounds.x, bounds.y));
    frame.push(Point(bounds.x + bounds.width, bounds.y));
    frame.push(Point(bounds.x + bounds.width, bounds.y + bounds.height));
    frame.push(Point(bounds.x, bounds.y + bounds.height));

    // C# does: frame.children = new List<NFP>() { (NFP)A };
    frame.children.push_back(std::make_shared<NFP>(A));
    frame.source = A.source;
    frame.Rotation = 0;

    return frame;
}

// =============================================================================
// Coordinate conversion
// =============================================================================

NFP NfpWorker::toNestCoordinates(const Clipper2Lib::Path64& polygon, double scale) {
    NFP result;
    for (size_t i = 0; i < polygon.size(); i++) {
        result.AddPoint(Point(
            static_cast<double>(polygon[i].x) / scale,
            static_cast<double>(polygon[i].y) / scale));
    }
    return result;
}

std::vector<Clipper2Lib::Path64> NfpWorker::nfpToClipperCoordinates(NFP& nfp, double clipperScale) {
    std::vector<Clipper2Lib::Path64> clipperNfp;

    // children first. Holes get hole-winding (positive SVGNest area); forbidden lobes
    // (extra disjoint regions of a multi-region NFP) get OUTER winding (negative), so
    // they survive the downstream NonZero union as forbidden area instead of cancelling.
    if (!nfp.children.empty()) {
        for (size_t j = 0; j < nfp.children.size(); j++) {
            double carea = GeometryUtil::polygonArea(*nfp.children[j]);
            if (nfp.children[j]->forbiddenLobe ? (carea > 0) : (carea < 0)) {
                nfp.children[j]->reverse();
            }
            auto childNfp = ClipperUtil::ScaleUpPaths(*nfp.children[j], clipperScale);
            clipperNfp.push_back(childNfp);
        }
    }

    if (GeometryUtil::polygonArea(nfp) > 0) {
        nfp.reverse();
    }

    auto outerNfp = ClipperUtil::ScaleUpPaths(nfp, clipperScale);
    clipperNfp.push_back(outerNfp);

    return clipperNfp;
}

std::vector<Clipper2Lib::Path64> NfpWorker::nfpToClipperWithShift(const NFP& nfp, double clipperScale, double dx, double dy) {
    std::vector<Clipper2Lib::Path64> clipperNfp;

    // children first: holes need positive winding, forbidden lobes (extra regions of a
    // multi-region NFP) need OUTER (negative) winding so the NonZero union keeps them
    // as forbidden area instead of cancelling them like holes.
    if (!nfp.children.empty()) {
        for (size_t j = 0; j < nfp.children.size(); j++) {
            auto& child = *nfp.children[j];
            double carea = GeometryUtil::polygonArea(child);
            bool needReverse = child.forbiddenLobe ? (carea > 0) : (carea < 0);
            if (needReverse) {
                // Reverse during conversion
                Clipper2Lib::Path64 childPath;
                childPath.reserve(child.Points.size());
                for (int k = static_cast<int>(child.Points.size()) - 1; k >= 0; k--) {
                    childPath.emplace_back(
                        std::llround((child.Points[k].x + dx) * clipperScale),
                        std::llround((child.Points[k].y + dy) * clipperScale));
                }
                clipperNfp.push_back(std::move(childPath));
            } else {
                clipperNfp.push_back(ClipperUtil::ScaleUpPathsShifted(child, clipperScale, dx, dy));
            }
        }
    }

    // outer path (needs negative winding)
    if (GeometryUtil::polygonArea(nfp) > 0) {
        // Need to reverse — do it during conversion
        Clipper2Lib::Path64 outerPath;
        outerPath.reserve(nfp.Points.size());
        for (int i = static_cast<int>(nfp.Points.size()) - 1; i >= 0; i--) {
            outerPath.emplace_back(
                std::llround((nfp.Points[i].x + dx) * clipperScale),
                std::llround((nfp.Points[i].y + dy) * clipperScale));
        }
        clipperNfp.push_back(std::move(outerPath));
    } else {
        clipperNfp.push_back(ClipperUtil::ScaleUpPathsShifted(nfp, clipperScale, dx, dy));
    }

    return clipperNfp;
}

std::vector<Clipper2Lib::Path64> NfpWorker::innerNfpToClipperCoordinates(std::vector<std::shared_ptr<NFP>>& nfp, const NestConfig& config) {
    std::vector<Clipper2Lib::Path64> clipperNfp;
    for (size_t i = 0; i < nfp.size(); i++) {
        auto clip = nfpToClipperCoordinates(*nfp[i], config.clipperScale);
        clipperNfp.insert(clipperNfp.end(), clip.begin(), clip.end());
    }
    return clipperNfp;
}

// =============================================================================
// NFP computation — Process2 (Boost.Polygon Minkowski via direct call)
// =============================================================================

std::vector<std::shared_ptr<NFP>> NfpWorker::Process2(NFP& A, NFP& B, int type) {
    uint64_t key = makeProcessKey(A.source.value_or(-1), B.source.value_or(-1), A.Rotation, B.Rotation);

    bool cacheAllow = type != 1;
    {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        if (cacheAllow && cacheProcess.count(key)) {
            return cacheProcess[key];
        }
    }

    // Flatten A points
    std::vector<double> aa;
    aa.reserve(A.Points.size() * 2);
    for (auto& pt : A.Points) {
        aa.push_back(pt.x);
        aa.push_back(pt.y);
    }

    // Flatten B points
    std::vector<double> bb;
    bb.reserve(B.Points.size() * 2);
    for (auto& pt : B.Points) {
        bb.push_back(pt.x);
        bb.push_back(pt.y);
    }

    // Flatten hole points
    std::vector<std::vector<double>> holes;
    holes.reserve(A.children.size());
    for (auto& child : A.children) {
        std::vector<double> holePts;
        holePts.reserve(child->Points.size() * 2);
        for (auto& pt : child->Points) {
            holePts.push_back(pt.x);
            holePts.push_back(pt.y);
        }
        holes.push_back(std::move(holePts));
    }

    // Compute Minkowski convolution using Clipper2-based implementation
    auto convResult = MinkowskiConvolution::compute(aa, holes, bb);

    callCounter++;

    // Convert result to NFP. The convolution can return SEVERAL outer loops (multi-region
    // concave NFP). The old code concatenated them into one self-intersecting ring; instead
    // keep the largest as the primary outer and the rest as forbiddenLobe children.
    auto ret = std::make_shared<NFP>();
    {
        std::vector<std::shared_ptr<NFP>> outers;
        outers.reserve(convResult.outerPaths.size());
        for (const auto& outerPath : convResult.outerPaths) {
            auto o = std::make_shared<NFP>();
            o->Points.reserve(outerPath.size() / 2);
            for (size_t i = 0; i + 1 < outerPath.size(); i += 2) {
                o->AddPoint(Point(outerPath[i], outerPath[i + 1]));
            }
            if (o->length() >= 3) outers.push_back(o);
        }
        size_t primary = 0;
        double bestArea = -1;
        for (size_t i = 0; i < outers.size(); i++) {
            double a = std::fabs(GeometryUtil::polygonArea(*outers[i]));
            if (a > bestArea) { bestArea = a; primary = i; }
        }
        if (!outers.empty()) {
            ret->Points = outers[primary]->Points;
            for (size_t i = 0; i < outers.size(); i++) {
                if (i == primary) continue;
                outers[i]->forbiddenLobe = true;
                ret->children.push_back(outers[i]);
            }
        }
    }

    // Parse holes into NFP children
    ret->children.reserve(ret->children.size() + convResult.holes.size());
    for (const auto& holePath : convResult.holes) {
        auto child = std::make_shared<NFP>();
        child->Points.reserve(holePath.size() / 2);
        for (size_t i = 0; i + 1 < holePath.size(); i += 2) {
            child->AddPoint(Point(holePath[i], holePath[i + 1]));
        }
        ret->children.push_back(child);
    }

    std::vector<std::shared_ptr<NFP>> res = {ret};
    if (cacheAllow) {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        cacheProcess[key] = res;
    }
    return res;
}


// =============================================================================
// getOuterNfp
// =============================================================================

std::shared_ptr<NFP> NfpWorker::getOuterNfp(NFP& A, NFP& B, int type, bool inside) {
    std::vector<std::shared_ptr<NFP>> nfp;
    profCount(kPairLookups);

    if (!inside) {
        bool handled = false;
        auto sym = symmetricOuterNfp(A, B, handled);
        if (handled) return sym;
    }

    DbCacheKey cacheKey;
    cacheKey.A = A.source;
    cacheKey.B = B.source;
    cacheKey.ARotation = A.Rotation;
    cacheKey.BRotation = B.Rotation;

    auto doc = window.db->find(cacheKey);
    if (!doc.empty()) {
        return doc.front();
    }

    // not found in cache
    auto fromPieces = !inside && SymmetricNfp ? pairNfp(A, B) : nullptr;
    bool useClipper = !fromPieces && !inside && A.children.empty();
    if (fromPieces) {
        nfp = {fromPieces};
    } else if (!inside && !A.children.empty() && !LegacyNfp) {
        // Part with holes: outline sweep + inner-fit of each hole, both with Clipper (the Boost
        // convolution with holes is kept for faithful mode only: it can crash or return slivers).
        auto exact = computeOuterNfp(A, B);
        if (exact) nfp = {exact};
    } else
    if (!useClipper) {
        nfp = Process2(A, B, type);
        // Part WITH holes: if the Boost convolution returned a degenerate outer loop, fall back to
        // the Clipper2 outer NFP below. It ignores A's holes (no part-in-part pocket for this pair)
        // which is conservative — never an overlap.
        if (!inside && !outerNfpPlausible(nfp, A, B)) {
            nfp.clear();
            useClipper = true;
        }
    }
    if (useClipper) {
        // Outer NFP (no holes) via Clipper2 Minkowski sum. This matches the C# engine's split
        // (Clipper for the no-holes path, Boost.Polygon only for the holes/inner path) and is the
        // correct, well-tested boundary selection for concave parts — routing this through the Boost
        // convolution with a largest-area loop pick produced wrong boundaries (overlaps) on curved parts.
        auto Ac = ClipperUtil::ScaleUpPaths(A, 10000000);
        auto Bc = ClipperUtil::ScaleUpPaths(B, 10000000);
        for (auto& pt : Bc) {
            pt.x *= -1;
            pt.y *= -1;
        }
        // MUST be MinkowskiSum(A, -B) (pattern=A, path=-B), matching the C# engine. Swapping the
        // arguments is commutative for convex parts but produces a WRONG loop decomposition for
        // CONCAVE parts (Clipper sweeps `pattern` along `path`), which caused overlapping placements.
        auto solution = minkowskiNfpLoops(Ac, Bc);

        // Keep ALL loops (multi-region concave NFP): primary = largest CCW loop, other
        // CCW loops = forbidden lobes, CW loops = holes/pockets. See process() — same fix.
        std::shared_ptr<NFP> clipperNfpResult;
        std::optional<double> largestAreaVal;
        int primaryIdx = -1;
        for (size_t i = 0; i < solution.size(); i++) {
            NFP n = toNestCoordinates(solution[i], 10000000);
            double sarea = GeometryUtil::polygonArea(n);
            if (!largestAreaVal.has_value() || *largestAreaVal > sarea) {
                clipperNfpResult = std::make_shared<NFP>(n);
                largestAreaVal = sarea;
                primaryIdx = static_cast<int>(i);
            }
        }
        if (!clipperNfpResult) return nullptr;
        for (size_t i = 0; i < solution.size(); i++) {
            if (static_cast<int>(i) == primaryIdx) continue;
            auto child = std::make_shared<NFP>(toNestCoordinates(solution[i], 10000000));
            if (child->length() < 3) continue;
            if (GeometryUtil::polygonArea(*child) < 0) {
                child->forbiddenLobe = true;   // extra forbidden region — always keep
            } else {
                // CW loop: keep only genuine pockets, drop deep-overlap artifacts
                // (see process() — identical reasoning).
                Clipper2Lib::Point64 ip;
                if (!interiorPointOf(solution[i], ip) || !isGenuineNfpHole(Ac, Bc, ip)) continue;
            }
            clipperNfpResult->children.push_back(child);
        }

        for (int i = 0; i < clipperNfpResult->length(); i++) {
            (*clipperNfpResult)[i].x += B[0].x;
            (*clipperNfpResult)[i].y += B[0].y;
        }
        for (auto& child : clipperNfpResult->children) {
            for (int j = 0; j < child->length(); j++) {
                (*child)[j].x += B[0].x;
                (*child)[j].y += B[0].y;
            }
        }

        auto wrapper = std::make_shared<NFP>();
        wrapper->Points = clipperNfpResult->Points;
        wrapper->children = clipperNfpResult->children;
        nfp = {wrapper};
    }

    if (nfp.empty()) return nullptr;

    auto nfps = nfp.front();
    if (!nfps || nfps->Length() == 0) return nullptr;

    if (!inside && A.source.has_value() && B.source.has_value()) {
        DbCacheKey doc2;
        doc2.A = A.source.value();
        doc2.B = B.source.value();
        doc2.ARotation = A.Rotation;
        doc2.BRotation = B.Rotation;
        doc2.nfp = nfp;
        window.db->insert(doc2);
    }

    return nfps;
}


// =============================================================================
// Symmetric pair-NFP cache (see NfpWorker.h)
// =============================================================================

void NfpWorker::registerSources(const std::vector<std::shared_ptr<NFP>>& unrotatedParts) {
    std::lock_guard<std::mutex> lock(*cacheMutex_);
    for (auto& p : unrotatedParts) {
        if (!p || !p->source.has_value()) continue;
        if (sourceGeom.count(*p->source)) continue;
        // Geometry only (points + hole children); a private copy, never mutated afterwards.
        auto g = std::make_shared<NFP>(rotatePolygon(*p, 0.0f));
        g->source = p->source;
        sourceGeom[*p->source] = g;
        auto pieces = std::make_shared<std::vector<std::vector<int>>>();
        if (ConvexNfp && convexdecomp::decompose(g->Points, *pieces)) sourcePieces[*p->source] = pieces;
    }
}

std::shared_ptr<NFP> NfpWorker::computeOuterNfp(NFP& A, NFP& B,
                                                const std::vector<std::vector<int>>* piecesA,
                                                const std::vector<std::vector<int>>* piecesB) {
    auto Ac = ClipperUtil::ScaleUpPaths(A, 10000000);
    auto Bc = ClipperUtil::ScaleUpPaths(B, 10000000);
    for (auto& pt : Bc) { pt.x *= -1; pt.y *= -1; }
    Clipper2Lib::Paths64 solution;
    bool fromPieces = false;
    if (piecesA && piecesB && !piecesA->empty() && !piecesB->empty()) {
        // Edge budget of the two constructions: every pair of pieces contributes |Pa| + |Qb| edges,
        // the sweep 4 edges per vertex pair.
        size_t va = 0, vb = 0;
        for (auto& pc : *piecesA) va += pc.size();
        for (auto& pc : *piecesB) vb += pc.size();
        const double pieceEdges = static_cast<double>(va) * piecesB->size() + static_cast<double>(vb) * piecesA->size();
        const double sweepEdges = 4.0 * Ac.size() * Bc.size();
        if (pieceEdges < 0.6 * sweepEdges) {
            std::vector<Clipper2Lib::Path64> ha, hb;
            ha.reserve(piecesA->size());
            hb.reserve(piecesB->size());
            for (auto& pc : *piecesA) {
                Clipper2Lib::Path64 q;
                q.reserve(pc.size());
                for (int idx : pc) q.push_back(Ac[idx]);
                q = convexdecomp::hull(std::move(q));
                if (q.size() >= 3) ha.push_back(std::move(q));
            }
            for (auto& pc : *piecesB) {
                Clipper2Lib::Path64 q;
                q.reserve(pc.size());
                for (int idx : pc) q.push_back(Bc[idx]);
                q = convexdecomp::hull(std::move(q));
                if (q.size() >= 3) hb.push_back(std::move(q));
            }
            // Union in two levels: one piece of A against all of B first (their sums overlap in a
            // chain, not all at once), then the per-piece results. A single union of all pair sums
            // has to resolve every mutual crossing, which is quadratic in the number of pairs.
            // Every group is a region with its own holes, so two groups are always merged as
            // subject and clip: as one flat path list a hole of one would cancel the other's fill.
            std::vector<Clipper2Lib::Paths64> groups;
            bool ok = !ha.empty() && !hb.empty();
            for (auto& pa : ha) {
                Clipper2Lib::Paths64 sums;
                sums.reserve(hb.size());
                for (auto& pb : hb) sums.push_back(convexdecomp::minkowskiConvex(pa, pb));
                if (hb.size() == 1) { groups.push_back(std::move(sums)); continue; }
                Clipper2Lib::Clipper64 c;
                c.AddSubject(sums);                 // convex, positive: a flat list is right here
                Clipper2Lib::Paths64 part;
                if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, part)) { ok = false; break; }
                groups.push_back(std::move(part));
            }
            // merge the per-piece results pairwise (a balanced tree keeps the operands small)
            while (ok && groups.size() > 1) {
                std::vector<Clipper2Lib::Paths64> next;
                for (size_t i = 0; i < groups.size(); i += 2) {
                    if (i + 1 == groups.size()) { next.push_back(std::move(groups[i])); break; }
                    Clipper2Lib::Clipper64 c;
                    c.AddSubject(groups[i]);
                    c.AddClip(groups[i + 1]);
                    Clipper2Lib::Paths64 out;
                    if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, out)) { ok = false; break; }
                    next.push_back(std::move(out));
                }
                groups.swap(next);
            }
            if (ok && groups.size() == 1) solution = std::move(groups[0]);
            fromPieces = ok && !solution.empty();
            if (fromPieces) addVertexSumsOnBoundary(solution, Ac, Bc);
        }
    }
    // MinkowskiSum(A, -B), pattern = A (see process()): boundary sweep of the two outlines.
    if (!fromPieces) solution = minkowskiNfpLoops(Ac, Bc);
    callCounter++;

    int primary = -1;
    double best = 0;
    for (size_t i = 0; i < solution.size(); i++) {
        double a = Clipper2Lib::Area(solution[i]);
        if (primary < 0 || a > best) { best = a; primary = static_cast<int>(i); }
    }
    if (primary < 0 || solution[primary].size() < 3) return nullptr;
    auto nfp = std::make_shared<NFP>(toNestCoordinates(solution[primary], 10000000));
    for (size_t i = 0; i < solution.size(); i++) {
        if (static_cast<int>(i) == primary || solution[i].size() < 3) continue;
        auto child = std::make_shared<NFP>(toNestCoordinates(solution[i], 10000000));
        if (Clipper2Lib::Area(solution[i]) > 0) {
            child->forbiddenLobe = true;              // another forbidden region: always kept
        } else {
            // negative loop: a pocket where B fits, or the deep-overlap artifact of the sweep
            Clipper2Lib::Point64 ip;
            if (!interiorPointOf(solution[i], ip) || !isGenuineNfpHole(Ac, Bc, ip)) continue;
        }
        nfp->children.push_back(child);
    }
    const double bx = B[0].x, by = B[0].y;
    for (auto& pt : nfp->Points) { pt.x += bx; pt.y += by; }
    for (auto& child : nfp->children)
        for (auto& pt : child->Points) { pt.x += bx; pt.y += by; }

    // Holes of A: B may also lie inside a hole (part-in-part). Positions = inner-fit polygon of
    // the hole, same construction thenIterate uses.
    if (!A.children.empty()) {
        static const NestConfig holeConfig;      // getInnerNfp reads it only for holes OF the hole
        auto bb = GeometryUtil::getPolygonBounds(B);
        for (auto& hole : A.children) {
            if (!hole || hole->length() < 3) continue;
            auto hb = GeometryUtil::getPolygonBounds(*hole);
            if (!(hb.width > bb.width && hb.height > bb.height)) continue;
            NFP h;
            h.Points = hole->Points;
            auto inner = getInnerNfp(h, B, 1, holeConfig);
            for (auto& c : inner) {
                if (!c || c->length() < 3) continue;
                c->forbiddenLobe = false;
                nfp->children.push_back(c);
            }
        }
    }
    return nfp;
}

std::shared_ptr<NFP> NfpWorker::pairNfp(NFP& A, NFP& B) {
    if (!A.source.has_value() || !B.source.has_value()) return nullptr;
    std::shared_ptr<std::vector<std::vector<int>>> pa, pb;
    {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        auto usable = [&](const NFP& part) -> std::shared_ptr<std::vector<std::vector<int>>> {
            auto geom = sourceGeom.find(*part.source);
            auto found = sourcePieces.find(*part.source);
            if (geom == sourceGeom.end() || found == sourcePieces.end() || geom->second->length() != part.length()) return nullptr;
            return found->second;
        };
        pa = usable(A);
        pb = usable(B);
    }
    if (!pa || !pb) return nullptr;
    return computeOuterNfp(A, B, pa.get(), pb.get());
}

std::shared_ptr<NFP> NfpWorker::baseOuterNfp(int sourceA, int sourceB, float relDegrees) {
    DbCacheKey key;
    key.A = sourceA;
    key.B = sourceB;
    key.ARotation = 0;
    key.BRotation = relDegrees;
    key.Type = 2;                                     // base entries: own key space
    auto hit = window.db->find(key);
    if (!hit.empty()) return hit.front();

    std::shared_ptr<NFP> ga, gb;
    std::shared_ptr<std::vector<std::vector<int>>> pa, pb;
    {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        auto ia = sourceGeom.find(sourceA), ib = sourceGeom.find(sourceB);
        if (ia == sourceGeom.end() || ib == sourceGeom.end()) return nullptr;
        ga = ia->second;
        gb = ib->second;
        auto ja = sourcePieces.find(sourceA), jb = sourcePieces.find(sourceB);
        if (ja != sourcePieces.end() && jb != sourcePieces.end()) { pa = ja->second; pb = jb->second; }
    }
    NFP A = rotatePolygon(*ga, 0.0f);
    NFP B = rotatePolygon(*gb, relDegrees);
    B.children.clear();
    std::shared_ptr<NFP> nfp;
    {
        ProfTimer pt(prof(5));
        profCount(kPairComputed);
        nfp = computeOuterNfp(A, B, pa.get(), pb.get());
    }
    if (!nfp) return nullptr;
    key.nfp = {nfp};
    window.db->insert(key);
    // return the cached instance (another thread may have inserted first: identical content)
    hit = window.db->find(key);
    return hit.empty() ? nfp : hit.front();
}

namespace {
    inline float rel360(float b, float a) {
        float r = b - a;                              // exact for lattice angles
        if (r < 0) r += 360.0f;
        if (r >= 360.0f) r -= 360.0f;
        return r;
    }
    // out = s * R(deg) * p + (ox, oy), s = -1 for the point reflection of a swapped pair.
    std::shared_ptr<NFP> transformNfp(const NFP& base, float deg, bool negate, double ox, double oy) {
        const double ang = deg * M_PI / 180.0;
        double c = std::cos(ang), sn = std::sin(ang);
        // quarter turns exactly (cos/sin of k*90 are not exact in floating point)
        if (deg == 0.0f) { c = 1; sn = 0; }
        else if (deg == 90.0f) { c = 0; sn = 1; }
        else if (deg == 180.0f) { c = -1; sn = 0; }
        else if (deg == 270.0f) { c = 0; sn = -1; }
        if (negate) { c = -c; sn = -sn; }
        auto apply = [&](const NFP& in, NFP& out) {
            out.Points.resize(in.Points.size());
            for (size_t i = 0; i < in.Points.size(); i++) {
                const double x = in.Points[i].x, y = in.Points[i].y;
                out.Points[i] = Point(x * c - y * sn + ox, x * sn + y * c + oy);
            }
            out.forbiddenLobe = in.forbiddenLobe;
        };
        auto out = std::make_shared<NFP>();
        apply(base, *out);
        out->children.reserve(base.children.size());
        for (auto& ch : base.children) {
            auto oc = std::make_shared<NFP>();
            apply(*ch, *oc);
            out->children.push_back(oc);
        }
        return out;
    }
}

std::shared_ptr<NFP> NfpWorker::symmetricOuterNfp(NFP& A, NFP& B, bool& handled) {
    handled = false;
    if (!SymmetricNfp || !A.source.has_value() || !B.source.has_value()) return nullptr;
    const float a = A.Rotation, b = B.Rotation;
    if (!latticeAngle(a) || !latticeAngle(b) || A.length() < 3 || B.length() < 3) return nullptr;
    const int sa = *A.source, sb = *B.source;
    const bool holeFree = A.children.empty() && B.children.empty();
    const float rel = rel360(b, a);
    const bool swap = holeFree && (sa > sb || (sa == sb && rel > 180.0f));
    std::shared_ptr<NFP> base = swap ? baseOuterNfp(sb, sa, rel360(a, b)) : baseOuterNfp(sa, sb, rel);
    if (!base) return nullptr;                        // sources not registered: legacy path
    handled = true;
    if (!swap && a == 0.0f) return base;
    profCount(kPairTransforms);
    if (!swap) return transformNfp(*base, a, false, 0, 0);
    // stored(B@b, A@a) = R(b) * base is the locus of A[0] around B; the locus of B[0] around A is
    // its point reflection moved by the two reference vertices.
    return transformNfp(*base, b, true, A[0].x + B[0].x, A[0].y + B[0].y);
}

void NfpWorker::prewarmSymmetric(const std::vector<PairRequest>& requests) {
    struct Base { int a, b; float rel; };
    std::vector<Base> todo;
    std::unordered_set<uint64_t> seen;
    for (auto& r : requests) {
        if (!latticeAngle(r.rotA) || !latticeAngle(r.rotB)) continue;
        const float rel = rel360(r.rotB, r.rotA);
        const bool swap = r.holeFree && (r.sourceA > r.sourceB || (r.sourceA == r.sourceB && rel > 180.0f));
        Base bs = swap ? Base{r.sourceB, r.sourceA, rel360(r.rotA, r.rotB)} : Base{r.sourceA, r.sourceB, rel};
        if (!seen.insert(makeProcessKey(bs.a, bs.b, 0.0f, bs.rel)).second) continue;
        DbCacheKey key;
        key.A = bs.a; key.B = bs.b; key.ARotation = 0; key.BRotation = bs.rel; key.Type = 2;
        if (window.db->has(key)) continue;
        todo.push_back(bs);
    }
    if (todo.empty()) return;
    std::atomic<int> next{0};
    const int n = static_cast<int>(todo.size());
    auto worker = [&]() {
        for (;;) {
            int i = next.fetch_add(1);
            if (i >= n || aborted()) break;
            baseOuterNfp(todo[i].a, todo[i].b, todo[i].rel);
        }
    };
    const int nthreads = std::max(1, std::min(maxThreads(), n));
    std::vector<std::thread> threads;
    for (int t = 1; t < nthreads; t++) threads.emplace_back(worker);
    worker();
    for (auto& t : threads) t.join();
}

// =============================================================================
// getInnerNfp
// =============================================================================

std::vector<std::shared_ptr<NFP>> NfpWorker::getInnerNfp(NFP& A, NFP& B, int type, const NestConfig& config) {
    const bool rememberEmpty = !LegacyNfp && !config.faithful && A.source.has_value() && B.source.has_value();
    auto none = [&]() -> std::vector<std::shared_ptr<NFP>> {
        if (rememberEmpty) {
            DbCacheKey doc;
            doc.A = A.source.value();
            doc.B = B.source.value();
            doc.ARotation = 0;
            doc.BRotation = B.Rotation;
            doc.Type = config.exactFit ? 5 : 3;
            window.db->insert(doc, true);
        }
        return {};
    };
    if (A.source.has_value() && B.source.has_value()) {
        DbCacheKey cacheKey;
        cacheKey.A = A.source.value();
        cacheKey.B = B.source.value();
        cacheKey.ARotation = 0;
        cacheKey.BRotation = B.Rotation;
        // Type=1 marks INNER-fit entries. Sheet and part `source` numbering both start
        // at 0, so without the Type tag the IFP key (sheet0, partJ, 0, rot) COLLIDES
        // with the outer pair-NFP key (part0@0°, partJ@rot) — whichever inserted first
        // poisoned the other (wrong feasible regions / lost placements).
        cacheKey.Type = config.exactFit ? 4 : 1;      // 4, 5: the widened regions of exactFit, kept apart

        auto res = window.db->find(cacheKey, true);
        if (!res.empty()) {
            // Return CLONES, not the cached objects: callers (nfpToClipperCoordinates) reverse the
            // winding in place. Sharing the cached object would corrupt it under concurrent placeParts
            // (parallel population) and is the contract the cache documents ("callers clone before
            // modifying"). The clone is cheap (a handful of inner NFPs per part).
            return cloneNfp(res, true);
        }
        // A part that does not fit the sheet at this angle has no inner-fit polygon. That answer is
        // remembered too (Type 3): it used to be computed again at every placement step, on every
        // sheet, for every candidate of the population.
        cacheKey.Type = config.exactFit ? 5 : 3;
        if (rememberEmpty && window.db->has(cacheKey)) return {};
    }

    // Use the frame approach (matching original Boost-based algorithm):
    // 1. Create a bounding rectangle with A as its hole
    // 2. Compute the Minkowski convolution via Process2 → MinkowskiConvolution
    // 3. The children (holes) of the result are the IFP paths
    std::shared_ptr<NFP> nfpResult;
    if (LegacyNfp || config.faithful) {
        NFP frame = getFrame(A);
        nfpResult = getOuterNfp(frame, B, type, true);
    } else {
        ProfTimer pt(prof(4));
        profCount(kInnerComputed);
        nfpResult = std::make_shared<NFP>();
        nfpResult->children = clipperInnerFit(A, B, config.exactFit ? 1.0 / config.clipperScale : 0.0);
    }
    if (!nfpResult || nfpResult->children.empty()) {
        return none();
    }

    // For each hole in A, compute the forbidden zone and subtract from the IFP.
    // The forbidden zone is the Minkowski sum H ⊕ (-B): the set of reference
    // positions where part B overlaps hole H.
    //
    // We compute this as the convex hull of all pairwise vertex sums
    // {h - b : h ∈ H, b ∈ B}. For convex shapes this is exact; for non-convex
    // shapes it's conservative (slightly larger forbidden zone), which is safe.
    //
    // The forbidden zone is inflated by spacing to compensate for the reference-
    // point displacement between offset-adjusted and original polygons. The
    // placement algorithm computes positions for adjusted (expanded) parts, but
    // the SVG renders original parts, creating a shift of up to spacing/2*sqrt(2)
    // at polygon corners.
    if (!A.children.empty()) {
        double scale = MinkowskiConvolution::kScale;

        // Scale B to int64
        Clipper2Lib::Path64 bPath;
        bPath.reserve(B.length());
        for (int j = 0; j < B.length(); j++) {
            bPath.push_back(Clipper2Lib::Point64(
                static_cast<int64_t>(std::round(scale * B[j].x)),
                static_cast<int64_t>(std::round(scale * B[j].y))));
        }

        // Convert IFP children to int64 paths for kScale-precision operations
        Clipper2Lib::Paths64 ifpPaths;
        for (auto& child : nfpResult->children) {
            if (child->forbiddenLobe) continue;   // extra outer regions are not IFP loops
            Clipper2Lib::Path64 p;
            p.reserve(child->length());
            for (int j = 0; j < child->length(); j++) {
                p.push_back(Clipper2Lib::Point64(
                    static_cast<int64_t>(std::round(scale * ((*child)[j].x - B[0].x))),
                    static_cast<int64_t>(std::round(scale * ((*child)[j].y - B[0].y)))));
            }
            ifpPaths.push_back(std::move(p));
        }

        for (size_t i = 0; i < A.children.size(); i++) {
            auto& holeChild = *A.children[i];

            // Scale hole to int64
            Clipper2Lib::Path64 holePath;
            holePath.reserve(holeChild.length());
            for (int j = 0; j < holeChild.length(); j++) {
                holePath.push_back(Clipper2Lib::Point64(
                    static_cast<int64_t>(std::round(scale * holeChild[j].x)),
                    static_cast<int64_t>(std::round(scale * holeChild[j].y))));
            }

            // Forbidden zone = the Minkowski sum H (+) (-B): the reference positions where B overlaps H.
            Clipper2Lib::Paths64 forbiddenZone;
            if (config.exactVoids) {
                // EXACT H (+) (-B) via Clipper2's Minkowski sum: correct for NON-CONVEX voids (stone
                // fractures) where the convex hull below over-excludes usable material. MinkowskiSum
                // sweeps holePath along -B and unions the quads internally (NonZero), so the result is
                // the true, possibly non-convex, filled forbidden region.
                Clipper2Lib::Path64 negB;
                negB.reserve(bPath.size());
                for (auto& b : bPath) negB.push_back(Clipper2Lib::Point64(-b.x, -b.y));
                Clipper2Lib::Paths64 mink = Clipper2Lib::MinkowskiSum(holePath, negB, true);
                // Keep only the OUTER (positive-area) loops. MinkowskiSum with opposite-winding
                // inputs can emit spurious interior holes (a CW loop punched into the sum); leaving
                // them in would open a gap in the forbidden zone and let a part drop into the void.
                // Filling every hole is conservative-safe (only ever over-excludes) and preserves the
                // non-convex outer boundary that hugs the void's concavities — the actual density win.
                for (auto& loop : mink)
                    if (Clipper2Lib::Area(loop) > 0) forbiddenZone.push_back(std::move(loop));
                if (forbiddenZone.empty()) continue;
            } else {
                // Convex-hull approximation of the pairwise vertex sums {h - b}: exact for convex
                // shapes, conservative (slightly larger) for concave ones. Fast default.
                std::vector<Clipper2Lib::Point64> pairwiseSums;
                pairwiseSums.reserve(holePath.size() * bPath.size());
                for (auto& h : holePath) {
                    for (auto& b : bPath) {
                        pairwiseSums.push_back(Clipper2Lib::Point64(h.x - b.x, h.y - b.y));
                    }
                }

                // Convex hull via Andrew's monotone chain
                auto cross64 = [](const Clipper2Lib::Point64& O,
                                  const Clipper2Lib::Point64& A,
                                  const Clipper2Lib::Point64& B) -> double {
                    return static_cast<double>(A.x - O.x) * static_cast<double>(B.y - O.y)
                         - static_cast<double>(A.y - O.y) * static_cast<double>(B.x - O.x);
                };

                std::sort(pairwiseSums.begin(), pairwiseSums.end(),
                    [](const Clipper2Lib::Point64& a, const Clipper2Lib::Point64& b) {
                        return a.x < b.x || (a.x == b.x && a.y < b.y);
                    });
                pairwiseSums.erase(
                    std::unique(pairwiseSums.begin(), pairwiseSums.end(),
                        [](const Clipper2Lib::Point64& a, const Clipper2Lib::Point64& b) {
                            return a.x == b.x && a.y == b.y;
                        }),
                    pairwiseSums.end());

                int n = static_cast<int>(pairwiseSums.size());
                if (n < 3) continue;

                std::vector<Clipper2Lib::Point64> hull(2 * n);
                int k = 0;
                for (int j = 0; j < n; j++) {
                    while (k >= 2 && cross64(hull[k-2], hull[k-1], pairwiseSums[j]) <= 0) k--;
                    hull[k++] = pairwiseSums[j];
                }
                int lower_size = k + 1;
                for (int j = n - 2; j >= 0; j--) {
                    while (k >= lower_size && cross64(hull[k-2], hull[k-1], pairwiseSums[j]) <= 0) k--;
                    hull[k++] = pairwiseSums[j];
                }
                hull.resize(k - 1);

                forbiddenZone = { Clipper2Lib::Path64(hull.begin(), hull.end()) };
            }

            // Inflate forbidden zone by spacing to compensate for the rendering
            // displacement between adjusted and original polygon reference points
            if (config.spacing > 0 && !forbiddenZone.empty() && !forbiddenZone[0].empty()) {
                double inflateDelta = config.spacing * scale;
                Clipper2Lib::ClipperOffset co;
                co.AddPaths(forbiddenZone, Clipper2Lib::JoinType::Miter, Clipper2Lib::EndType::Polygon);
                Clipper2Lib::Paths64 inflated;
                co.Execute(inflateDelta, inflated);
                if (!inflated.empty()) {
                    forbiddenZone = inflated;
                }
            }

            // Subtract from IFP
            if (!forbiddenZone.empty() && !forbiddenZone[0].empty()) {
                Clipper2Lib::Clipper64 diff;
                diff.AddSubject(ifpPaths);
                diff.AddClip(forbiddenZone);
                Clipper2Lib::Paths64 result;
                diff.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, result);
                ifpPaths = result;
            }
        }

        if (ifpPaths.empty()) {
            return none();
        }

        // Convert back to nest coordinates, shifted by B[0]
        std::vector<std::shared_ptr<NFP>> f;
        for (auto& path : ifpPaths) {
            auto nfp = std::make_shared<NFP>();
            for (auto& pt : path) {
                nfp->AddPoint(Point(
                    static_cast<double>(pt.x) / scale + B[0].x,
                    static_cast<double>(pt.y) / scale + B[0].y));
            }
            if (nfp->length() > 0) {
                f.push_back(nfp);
            }
        }

        if (f.empty()) return none();

        if (A.source.has_value() && B.source.has_value()) {
            DbCacheKey doc;
            doc.A = A.source.value();
            doc.B = B.source.value();
            doc.ARotation = 0;
            doc.BRotation = B.Rotation;
            doc.Type = config.exactFit ? 4 : 1;   // inner-fit entry (see find above — avoids outer-key collision)
            doc.nfp = f;
            window.db->insert(doc, true);
        }
        return f;
    }

    // No holes: IFP is just the children from the frame NFP result
#ifdef NFP_DEBUG
    {
        double mnx=1e18,mny=1e18,mxx=-1e18,mxy=-1e18;
        for (auto& ch : nfpResult->children) for (int q=0;q<ch->length();q++){auto&p=(*ch)[q];
            mnx=std::min(mnx,p.x);mny=std::min(mny,p.y);mxx=std::max(mxx,p.x);mxy=std::max(mxy,p.y);}
        double abx0=1e18,aby0=1e18,abx1=-1e18,aby1=-1e18;
        for(int q=0;q<A.length();q++){mnx=mnx;double x=A[q].x,y=A[q].y;abx0=std::min(abx0,x);aby0=std::min(aby0,y);abx1=std::max(abx1,x);aby1=std::max(aby1,y);}
        double bbx0=1e18,bby0=1e18,bbx1=-1e18,bby1=-1e18;
        for(int q=0;q<B.length();q++){double x=B[q].x,y=B[q].y;bbx0=std::min(bbx0,x);bby0=std::min(bby0,y);bbx1=std::max(bbx1,x);bby1=std::max(bby1,y);}
        fprintf(stderr,"[IFP] B.src=%d rot=%.0f B[0]=(%.1f,%.1f) Bbbox=[%.1f,%.1f]-[%.1f,%.1f] Abbox=[%.1f,%.1f]-[%.1f,%.1f] IFPbbox=[%.1f,%.1f]-[%.1f,%.1f]\n",
            B.source.value_or(-1),B.Rotation,B[0].x,B[0].y,bbx0,bby0,bbx1,bby1,abx0,aby0,abx1,aby1,mnx,mny,mxx,mxy);
    }
#endif
    // Drop forbiddenLobe children — extra outer regions of the frame NFP are not IFP loops.
    std::vector<std::shared_ptr<NFP>> ifpLoops;
    ifpLoops.reserve(nfpResult->children.size());
    for (auto& child : nfpResult->children) {
        if (!child->forbiddenLobe) ifpLoops.push_back(child);
    }
    if (ifpLoops.empty()) return none();

    if (A.source.has_value() && B.source.has_value()) {
        DbCacheKey doc;
        doc.A = A.source.value();
        doc.B = B.source.value();
        doc.ARotation = 0;
        doc.BRotation = B.Rotation;
        doc.Type = config.exactFit ? 4 : 1;   // inner-fit entry (see find above — avoids outer-key collision)
        doc.nfp = ifpLoops;
        window.db->insert(doc, true);
    }
    return ifpLoops;
}

// =============================================================================
// Rotational symmetry of a part (NestConfig::skipEquivalentRotations)
// =============================================================================

namespace {
    /// Ring `b` is ring `a` started at another vertex, every vertex within `tol`.
    bool sameRingShifted(const std::vector<Point>& a, const std::vector<Point>& b, double tol) {
        const size_t n = a.size();
        if (n != b.size() || n == 0) return false;
        for (size_t shift = 0; shift < n; shift++) {
            size_t i = 0;
            while (i < n && std::fabs(a[i].x - b[(i + shift) % n].x) <= tol &&
                   std::fabs(a[i].y - b[(i + shift) % n].y) <= tol) i++;
            if (i == n) return true;
        }
        return false;
    }

    std::vector<Point> turnedAbout(const std::vector<Point>& ring, const Point& centre, double radians) {
        const double c = std::cos(radians), s = std::sin(radians);
        std::vector<Point> out;
        out.reserve(ring.size());
        for (const Point& p : ring) {
            const double x = p.x - centre.x, y = p.y - centre.y;
            out.push_back(Point(centre.x + x * c - y * s, centre.y + x * s + y * c));
        }
        return out;
    }

    /// Angles a and b (degrees) differ by a multiple of 360/k.
    bool equivalentAngles(float a, float b, int k) {
        const double period = 360.0 / k;
        double d = std::fmod(std::fabs(static_cast<double>(a) - b), period);
        return d < 1e-3 || period - d < 1e-3;
    }
}

int NfpWorker::rotationalSymmetry(const NFP& part, double tolerance) {
    const int n = part.length();
    if (n < 3) return 1;
    Point centre(0, 0);
    for (const Point& p : part.Points) { centre.x += p.x; centre.y += p.y; }
    centre.x /= n;
    centre.y /= n;
    // A turn of 360/k permutes the vertices, so k divides their number. Largest k first.
    for (int k = n; k >= 2; k--) {
        if (n % k != 0) continue;
        const double angle = 2.0 * M_PI / k;
        if (!sameRingShifted(turnedAbout(part.Points, centre, angle), part.Points, tolerance)) continue;
        bool holesMatch = true;
        for (auto& hole : part.children) {
            const auto turned = turnedAbout(hole->Points, centre, angle);
            bool found = false;
            for (auto& other : part.children)
                if (sameRingShifted(turned, other->Points, tolerance)) { found = true; break; }
            if (!found) { holesMatch = false; break; }
        }
        if (holesMatch) return k;
    }
    return 1;
}

// =============================================================================
// placeParts — the core placement algorithm
// =============================================================================

// Same outline and holes, wherever the sheet lies.
static bool sameShape(const NFP& a, const NFP& b) {
    if (a.length() == 0 || a.children.size() != b.children.size()) return false;
    const Point oa = a[0], ob = b[0];
    const auto sameRing = [&](const NFP& p, const NFP& q) {
        if (p.length() != q.length()) return false;
        for (int k = 0; k < p.length(); k++)
            if (std::fabs((p[k].x - oa.x) - (q[k].x - ob.x)) > 1e-6 || std::fabs((p[k].y - oa.y) - (q[k].y - ob.y)) > 1e-6)
                return false;
        return true;
    };
    if (!sameRing(a, b)) return false;
    for (size_t c = 0; c < a.children.size(); c++) if (!sameRing(*a.children[c], *b.children[c])) return false;
    return true;
}

SheetPlacement NfpWorker::placeParts(std::vector<std::shared_ptr<NFP>> sheets, std::vector<std::shared_ptr<NFP>> parts, const NestConfig& config, int nestindex) {
    SheetPlacement nullResult;
    nullResult.fitness = std::nullopt;
    if (sheets.empty()) return nullResult;

    int i, j, k, m, n;
    double totalsheetarea = 0;

    // Smart-rotation and fit-angle candidates rotate from the UNROTATED part by an absolute angle
    // (keyed by instance Id, unique per GA individual), not cumulatively from the gene-rotated copy.
    std::unordered_map<int, std::shared_ptr<NFP>> unrotatedById;
    for (auto& p : parts) unrotatedById[p->Id] = p;
    if (SymmetricNfp && !config.faithful) registerSources(parts);

    // source -> k: the part maps onto itself after a turn of 360/k (see skipEquivalentRotations)
    std::unordered_map<int, int> symmetryOf;
    if (config.skipEquivalentRotations && !config.faithful) {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        for (auto& p : parts) {
            if (!p->source.has_value()) continue;
            auto it = sourceSymmetry.find(*p->source);
            if (it == sourceSymmetry.end())
                it = sourceSymmetry.emplace(*p->source, rotationalSymmetry(*p, 3.0 / config.clipperScale)).first;
            if (it->second > 1) symmetryOf[*p->source] = it->second;
        }
    }

    // rotate parts by given rotation
    std::vector<std::shared_ptr<NFP>> rotated;
    for (i = 0; i < static_cast<int>(parts.size()); i++) {
        // Per-part rotation override ENFORCEMENT: GA order-mutation swaps placements but
        // not the positional rotation genes, so a constrained part can inherit an angle
        // from another part's set. Snap the gene to this part's own N-orientation grid
        // before rotating — the constraint then holds for every evaluated candidate.
        float geneRot = parts[i]->Rotation;
        if (parts[i]->rotationCount > 0) {
            const float step = 360.0f / parts[i]->rotationCount;
            geneRot = std::floor(geneRot / step + 0.5f) * step;
            geneRot = std::fmod(geneRot, 360.0f);
            if (geneRot < 0) geneRot += 360.0f;
        }
        if (config.inputOrder) geneRot = canonicalAngle(geneRot, parts[i]->rotationCount);
        auto r = std::make_shared<NFP>(rotatePolygon(*parts[i], geneRot));
        r->Rotation = geneRot;
        r->source = parts[i]->source;
        r->Id = parts[i]->Id;
        r->rotationCount = parts[i]->rotationCount;
        r->ownAngles = parts[i]->ownAngles;
        r->rotationLocked = parts[i]->rotationLocked;
        r->placePolicy = parts[i]->placePolicy;
        rotated.push_back(r);
    }
    parts = rotated;

    std::vector<std::pair<double, double>> sheetSizes;   // of the whole job, for computeFitSteps
    for (const auto& sh : sheets) {
        const auto b = GeometryUtil::getPolygonBounds(*sh);
        if (std::find(sheetSizes.begin(), sheetSizes.end(), std::make_pair(b.width, b.height)) == sheetSizes.end())
            sheetSizes.push_back({b.width, b.height});
    }

    std::vector<SheetPlacementItem> allplacements;
    double fitness = 0;
    double sheetarea = -1;
    double skippedArea = 0, skippedCost = 0;   // of the empty sheets since the last one that took a part
    int totalPlaced = 0;

    while (!parts.empty()) {
        std::vector<std::shared_ptr<NFP>> placed;
        std::vector<PlacementItem> placements;

        // open a new sheet
        auto sheet = sheets.front();
        sheets.erase(sheets.begin());
        sheetarea = std::fabs(GeometryUtil::polygonArea(*sheet));
        const double sheetCost = config.faithful ? 1.0 : sheetarea;   // canonical C#: +1 per opened sheet

        std::unordered_map<uint64_t, ClipCacheItem> clipCache;
        Clipper2Lib::Paths64 combinedNfp;
        std::vector<Clipper2Lib::Path64> clipperSheetNfp;
        std::optional<double> minwidth;
        PlacementItem position;
        bool hasPosition = false;
        std::optional<double> minarea;

        // Reusable buffers — hoisted outside per-part loop to avoid re-allocation
        NFP allpoints;
        std::vector<NFP> finalNfpList;
        std::unordered_map<uint64_t, std::vector<Clipper2Lib::Path64>> sheetNfpClipperCache;
        PlacedEdges placedEdges;                  // contact scoring: grows with `placed`
        // (source, rotation) keys that have no free position on this sheet. Parts are only added to
        // a sheet, so the free region of an orientation only shrinks: once empty, it stays empty, and
        // further copies of that part need no union and no difference here.
        std::unordered_set<uint64_t> noRoom;

        // strictOrder: a part closed the sheet. / Area of the smallest part that found no room here in either way.
        bool sheetClosed = false;
        double refusedArea = std::numeric_limits<double>::infinity();
        // strictOrder: the parts of this sheet and parts[next] placed anew, largest first. True when all of them fit;
        // the new layout then replaces the old one.
        const auto placeTogether = [&](int next) {
            const auto areaOf = [](const std::shared_ptr<NFP>& p) {
                double area = std::fabs(GeometryUtil::polygonArea(*p));
                for (const auto& hole : p->children) area -= std::fabs(GeometryUtil::polygonArea(*hole));
                return area;
            };
            double total = areaOf(parts[next]);
            for (const auto& p : placed) total += areaOf(p);
            if (total > sheetarea) return false;
            std::vector<std::shared_ptr<NFP>> together;
            for (const auto& p : placed) together.push_back(unrotatedById.at(p->Id));
            together.push_back(unrotatedById.at(parts[next]->Id));
            const auto larger = [&](const auto& a, const auto& b) { return areaOf(a) > areaOf(b); };
            if (std::is_sorted(together.begin(), together.end(), larger)) return false;     // that is how they were tried
            std::stable_sort(together.begin(), together.end(), larger);
            NestConfig plain = config;
            plain.strictOrder = false;
            const SheetPlacement again = placeParts({sheet}, together, plain, nestindex);
            if (again.placements.empty() || again.placements[0].empty() ||
                again.placements[0][0].sheetplacements.size() != together.size()) return false;
            placed.clear();
            placements = again.placements[0][0].sheetplacements;
            for (const PlacementItem& at : placements) {
                const auto& drawn = unrotatedById.at(at.id);
                auto turned = std::make_shared<NFP>(rotatePolygon(*drawn, at.rotation));
                turned->Rotation = at.rotation;
                turned->source = drawn->source;
                turned->Id = drawn->Id;
                turned->rotationCount = drawn->rotationCount;
                turned->ownAngles = drawn->ownAngles;
                turned->rotationLocked = drawn->rotationLocked;
                turned->placePolicy = drawn->placePolicy;
                placed.push_back(turned);
                for (auto& p : parts) if (p->Id == turned->Id) p = turned;
            }
            placedEdges = PlacedEdges();
            for (size_t p = 0; p < placed.size(); p++) placedEdges.add(*placed[p], placements[p].x, placements[p].y);
            clipCache.clear();
            noRoom.clear();
            totalPlaced++;
            return true;
        };

        for (i = 0; i < static_cast<int>(parts.size()); i++) {
            if (aborted()) break;   // cooperative budget/cancel: return the partial placement
            auto part = parts[i];

            // === Phase A: Collect all valid rotation candidates ===
            std::vector<RotationCandidate> rotationCandidates;
            // The sheet, the list and the cache of the sheet's inner-fit regions are arguments because strictOrder
            // also asks whether a later sheet can take the part.
            using ClipperSheets = std::unordered_map<uint64_t, std::vector<Clipper2Lib::Path64>>;
            const auto collectCandidates = [&](const std::shared_ptr<NFP>& sheet, std::vector<RotationCandidate>& rotationCandidates,
                                               ClipperSheets& sheetNfpClipperCache) {
                auto trialPart = part; // don't modify part/parts[i] yet
                // Returns true when trialPart fits the sheet (and was added as a candidate).
                int symmetry = 1;
                if (!symmetryOf.empty() && part->source.has_value()) {
                    auto it = symmetryOf.find(*part->source);
                    if (it != symmetryOf.end()) symmetry = it->second;
                }
                auto tryCandidate = [&](const std::shared_ptr<NFP>& cand) -> bool {
                    // The same shape as an angle already taken: nothing new to find. Of such angles the
                    // smallest is the one evaluated, whatever the order they come in, so the reported
                    // angle does not depend on the gene (a locked gene, always first, keeps its own).
                    int sameShapeAs = -1;
                    if (symmetry > 1)
                        for (size_t t = 0; t < rotationCandidates.size(); t++)
                            if (equivalentAngles(rotationCandidates[t].rotatedPart->Rotation, cand->Rotation, symmetry)) {
                                sameShapeAs = static_cast<int>(t);
                                break;
                            }
                    if (sameShapeAs >= 0) {
                        profCount(kEquivalentSkips);
                        const bool keepTaken = (sameShapeAs == 0 && part->rotationLocked) ||
                                               !(cand->Rotation < rotationCandidates[sameShapeAs].rotatedPart->Rotation);
                        if (keepTaken) return false;
                    }
                    auto innerNfp = getInnerNfp(*sheet, *cand, 0, config);
                    if (innerNfp.empty()) return false;
                    if (innerNfp[0]->length() == 0) {
                        throw std::runtime_error("sheetNfp[0] has 0 points");
                    }
                    // Memoize the clipper conversion of the sheet IFP per (source,
                    // rotation) — it is recomputed identically for every duplicate
                    // part / repeated rotation otherwise. Populated HERE (serial
                    // Phase A) so the candidate threads only read the map.
                    uint64_t ck = makeClipKey(cand->source.value_or(-1), cand->Rotation);
                    if (!sheetNfpClipperCache.count(ck)) {
                        sheetNfpClipperCache[ck] = innerNfpToClipperCoordinates(innerNfp, config);
                    }
                    if (sameShapeAs >= 0) {
                        rotationCandidates[sameShapeAs] = {cand, innerNfp};
                        return false;                 // no further candidate
                    }
                    rotationCandidates.push_back({cand, innerNfp});
                    return true;
                };

                // SMART ROTATIONS (opt-in): the fixed sweep below steps 360/8 from the gene
                // angle, so a long plate that only fits within a few degrees of 0/180 is left
                // UNPLACED whenever the gene is off-grid of that window (rotations >= 12) —
                // and tilted parts are never tried. Instead try the part's OWN orientations
                // (min-area-rectangle / longest-edge alignment + quarter turns, optional tilts)
                // ahead of grid angles nearest the gene. Grain-constrained parts
                // (rotationCount > 0) keep the legacy path: they must stay on their N-grid.
                auto origIt = unrotatedById.end();
                if (config.smartRotations && part->rotationCount == 0 && !part->ownAngles.empty())
                    origIt = unrotatedById.find(part->Id);
                if (origIt != unrotatedById.end()) {
                    auto angles = smartCandidateAngles(part->Rotation, part->ownAngles, config);
                    if (config.inputOrder) for (float& a : angles) a = canonicalAngle(a, 0);
                    for (size_t ai = 0; ai < angles.size(); ai++) {
                        std::shared_ptr<NFP> cand = trialPart;   // ai == 0: the gene-rotated part
                        if (ai > 0) {
                            cand = std::make_shared<NFP>(rotatePolygon(*origIt->second, angles[ai]));
                            cand->Rotation = angles[ai];
                            cand->source = part->source;
                            cand->Id = part->Id;
                            cand->rotationCount = part->rotationCount;
                            cand->ownAngles = part->ownAngles;
                        }
                        if (tryCandidate(cand) && !config.tryAllRotations) break;
                    }
                }

                // SAFETY CAP (tryAllRotations only): with All-Rotations on we evaluate EVERY
                // orientation of EVERY part at EVERY placement, so cost/cache grow ~ rotations x parts^2.
                // A large "Rotations" value (e.g. 360/3600) then explodes the NFP cache -> OOM, which
                // shows up as "hung then died". Cap the number of orientations actually tried to 8 and
                // derive the angular STEP from the SAME capped count, so the 8 orientations stay evenly
                // spread over 360 (every 45). When tryAllRotations is OFF this is a no-op: effRotations
                // == config.rotations, the step is unchanged, and the loop still breaks at the first
                // valid rotation -> the fast path is byte-identical.
                // Per-part rotation override: a part with rotationCount > 0 is restricted
                // to ITS OWN N discrete orientations (e.g. grain-constrained rectangles
                // at 4 while freeform parts roam the global setting). 0 = global default.
                int effRotations = part->rotationCount > 0 ? part->rotationCount : config.rotations;
                if (config.tryAllRotations && effRotations > 8) effRotations = 8;
                if (origIt != unrotatedById.end()) effRotations = 0;   // smart path handled it
                const float rotStep = 360.0f / std::max(1, effRotations);
                // A limited part must stay on its own 360/N grid when the cap applies: 45 degree steps are not
                // multiples of 360/18 or 360/36. Take the grid angles nearest to the even spread instead.
                const int partRotations = part->rotationCount;
                const bool capOnGrid = partRotations > 8 && effRotations == 8;
                auto stepAfter = [&](int k) {
                    if (!capOnGrid) return rotStep;
                    auto gridIndex = [&](int m) { return (m * partRotations + effRotations / 2) / effRotations; };
                    return (gridIndex(k + 1) - gridIndex(k)) * (360.0f / partRotations);
                };
                for (j = 0; j < effRotations; j++) {
                    if (tryCandidate(trialPart) && !config.tryAllRotations) break;

                    // Rotate to next step
                    const float step = stepAfter(j);
                    auto r = std::make_shared<NFP>(rotatePolygon(*trialPart, step));
                    r->Rotation = trialPart->Rotation + step;
                    r->source = trialPart->source;
                    r->Id = trialPart->Id;
                    r->rotationCount = trialPart->rotationCount;
                    r->ownAngles = trialPart->ownAngles;
                    // >= so 360 normalizes to 0 — a float key of 360 is a DIFFERENT bit
                    // pattern than 0 and silently misses every rotation-keyed cache
                    // (DbCacheKey, clipCache).
                    if (r->Rotation >= 360.0f) {
                        r->Rotation = std::fmod(r->Rotation, 360.0f);
                    }
                    // From the unrotated part, not step by step: the caches shared by the threads are keyed
                    // by the angle, so the outline must depend on the angle only, not on the way to it.
                    if (config.inputOrder) r->Rotation = canonicalAngle(r->Rotation, part->rotationCount);
                    if (!config.faithful) {
                        const NFP fresh = rotatePolygon(*unrotatedById[part->Id], r->Rotation);
                        r->Points = fresh.Points;
                        r->children = fresh.children;
                    }
                    trialPart = r;
                }

                // FIT-ANGLE RESCUE: the part fits the empty sheet at NONE of its discrete
                // candidate angles (e.g. a 1250x100 plate on a 1200x800 sheet only fits in a
                // ~14 deg window around 27.5 deg, which a 45 deg grid never hits). Compute the
                // rotation intervals in which its convex hull's bounding box fits the sheet's
                // bounding rectangle and try the centres of the widest ones, for THIS part only.
                // The exact IFP in tryCandidate still decides containment (irregular sheets,
                // sheet holes). Costs nothing for parts that fit at a grid angle. Grain-
                // constrained parts (rotationCount > 0) are never rotated off their grid.
                // A limited part of which the cap above tried only 8 steps gets its other fitting steps.
                if (rotationCandidates.empty() && (part->rotationCount == 0 || capOnGrid)) {
                    auto it = unrotatedById.find(part->Id);
                    if (it != unrotatedById.end()) {
                        std::vector<float> angles;
                        if (capOnGrid) {
                            std::vector<float> tried;
                            float angle = part->Rotation;
                            for (int m = 0; m < effRotations; m++) { tried.push_back(angle); angle += stepAfter(m); }
                            // strictOrder asks for this very sheet: a step that fits another one does not help
                            const auto own = GeometryUtil::getPolygonBounds(*sheet);
                            angles = computeFitSteps(*it->second, partRotations, tried, *sheet,
                                                     config.strictOrder ? std::vector<std::pair<double, double>>{{own.width, own.height}} : sheetSizes);
                        } else {
                            angles = computeFitAngles(*it->second, *sheet);
                        }
                        for (float a : angles) {
                            if (config.inputOrder) a = canonicalAngle(a, part->rotationCount);
                            auto cand = std::make_shared<NFP>(rotatePolygon(*it->second, a));
                            cand->Rotation = a;
                            cand->source = part->source;
                            cand->Id = part->Id;
                            cand->rotationCount = part->rotationCount;
                            cand->ownAngles = part->ownAngles;
                            if (tryCandidate(cand) && !config.tryAllRotations) break;
                        }
                    }
                }
            };
            collectCandidates(sheet, rotationCandidates, sheetNfpClipperCache);

            // strictOrder: is there a later sheet that can take the part while it is empty?
            const auto fitsLaterSheet = [&]() {
                std::vector<const NFP*> refused;
                if (rotationCandidates.empty()) refused.push_back(sheet.get());
                for (const auto& later : sheets) {
                    if (!rotationCandidates.empty() && sameShape(*sheet, *later)) return true;
                    if (std::any_of(refused.begin(), refused.end(), [&](const NFP* s) { return sameShape(*s, *later); })) continue;
                    std::vector<RotationCandidate> there;
                    ClipperSheets unused;
                    collectCandidates(later, there, unused);
                    if (!there.empty()) return true;
                    refused.push_back(later.get());
                }
                return false;
            };

            // part unplaceable at any rotation: leave it unplaced (fitness penalty below)
            // and keep nesting the remaining parts.
            if (rotationCandidates.empty()) {
                if (config.strictOrder && !aborted() && fitsLaterSheet()) { sheetClosed = true; break; }
                continue;
            }

            // inputOrder: a locked gene uses the first candidate (its own angle, when the part fits
            // the sheet at it) and falls back to the others only where that one finds no position.
            const bool geneFirst = part->rotationLocked;
            const double partHeightWeight = (part->placePolicy >= 0 && !config.faithful)
                                                ? config.policyHeightWeight(part->placePolicy) : config.heightWeight;
            // exactFit: the first part of a sheet takes the angle of its gene too. Below, the candidate with the
            // smallest reference position wins, which is the same angle for a part whatever the search proposes;
            // a sheet that only fills with the first part turned was out of reach.
            if ((geneFirst || (config.exactFit)) && placed.empty())
                rotationCandidates.erase(rotationCandidates.begin() + 1, rotationCandidates.end());

            hasPosition = false;

            if (placed.empty()) {
                // first placement — top left corner across all rotation candidates
                for (auto& cand : rotationCandidates) {
                    auto& candPart = cand.rotatedPart;
                    auto& sheetNfp = cand.sheetNfp;
                    for (j = 0; j < static_cast<int>(sheetNfp.size()); j++) {
                        for (k = 0; k < sheetNfp[j]->length(); k++) {
                            if (!hasPosition ||
                                (((*sheetNfp[j])[k].x - (*candPart)[0].x) < position.x) ||
                                (GeometryUtil::_almostEqual((*sheetNfp[j])[k].x - (*candPart)[0].x, position.x)
                                 && (((*sheetNfp[j])[k].y - (*candPart)[0].y) < position.y))) {
                                position = PlacementItem();
                                position.x = (*sheetNfp[j])[k].x - (*candPart)[0].x;
                                position.y = (*sheetNfp[j])[k].y - (*candPart)[0].y;
                                position.id = candPart->Id;
                                position.rotation = candPart->Rotation;
                                position.source = candPart->source.value();
                                hasPosition = true;
                                part = candPart; // track winner
                            }
                        }
                    }
                }

                if (!hasPosition) {
                    throw std::runtime_error("position null");
                }
                if (std::getenv("NFP_VERIFY_PLACE") != nullptr) {
                    std::cerr << "[NFP_VERIFY_PLACE] first id=" << part->Id
                              << " src=" << part->source.value_or(-1)
                              << " rot=" << part->Rotation
                              << " pos=(" << position.x << "," << position.y << ")\n";
                }
                parts[i] = part;
                if (config.exactFit) snapOntoSheet(*sheet, *part, position.x, position.y, 1.0 / config.clipperScale);
                placements.push_back(position);
                placed.push_back(part);
                placedEdges.add(*part, position.x, position.y);
                totalPlaced++;
                continue;
            }

            // === Phase B: Score all rotation candidates, pick global best ===
            // Pre-compute allpoints for scoring (same for all rotations)
            allpoints.Points.clear();
            for (m = 0; m < static_cast<int>(placed.size()); m++) {
                for (n = 0; n < placed[m]->length(); n++) {
                    allpoints.AddPoint(Point(
                        (*placed[m])[n].x + placements[m].x,
                        (*placed[m])[n].y + placements[m].y));
                }
            }

            PolygonBounds allbounds;
            bool useHull = false;
            std::vector<HullPt> sortedAllPts;   // squeeze: layout hull, pre-sorted once per part
            if (config.placementType == PlacementTypeEnum::gravity || config.placementType == PlacementTypeEnum::box ||
                config.placementType == PlacementTypeEnum::bottomLeft) {
                allbounds = GeometryUtil::getPolygonBounds(allpoints);
            } else {
                auto hullResult = getHull(allpoints);
                allpoints = *hullResult;
                useHull = true;
                sortedAllPts.reserve(allpoints.length());
                for (n = 0; n < allpoints.length(); n++)
                    sortedAllPts.push_back({allpoints[n].x, allpoints[n].y});
                std::sort(sortedAllPts.begin(), sortedAllPts.end(), hullPtLess);
            }

            // Q4b: anchor the gravity pull at the SHEET ORIGIN, not the layout centroid
            // (non-faithful). Among candidates with equal bbox growth — e.g. every
            // position inside a hole island — the centroid pull scattered parts
            // mid-region and fragmented holes; an origin pull packs bottom-left both
            // globally and inside islands.
            double gravityCx = config.faithful ? (allbounds.x + allbounds.width / 2.0) : 0.0;
            double gravityCy = config.faithful ? (allbounds.y + allbounds.height / 2.0) : 0.0;

            minwidth = std::nullopt;
            minarea = std::nullopt;
            std::optional<double> minx;
            std::optional<double> miny;
            std::shared_ptr<NFP> winnerPart;
            Clipper2Lib::Paths64 winnerCombinedNfp;

            // Per-candidate result for parallel evaluation
            struct CandResult {
                bool valid = false;
                bool noRoom = false;      // the free region of this orientation is empty
                double bestArea = 0;
                double bestWidth = 0;
                double bestX = 0;
                double bestY = 0;
                PlacementItem position;
                std::shared_ptr<NFP> part;
                Clipper2Lib::Paths64 combinedNfp;
            };

            int numCands = static_cast<int>(rotationCandidates.size());
            std::vector<CandResult> candResults(numCands);

            auto evalCandidate = [&](int ci) {
                auto& cand = rotationCandidates[ci];
                auto& candPart = cand.rotatedPart;
                auto& sheetNfp = cand.sheetNfp;
                auto& result = candResults[ci];

                // Sheet IFP in clipper coordinates — memoized in Phase A (read-only here)
                const auto& candClipperSheetNfp =
                    sheetNfpClipperCache.at(makeClipKey(candPart->source.value_or(-1), candPart->Rotation));
                (void)sheetNfp;

                // Build outer NFP union — INCREMENTALLY (deepnest's clipCache scheme):
                // a cached entry for this (source, rotation) key holds the union over
                // placed[0..index]; seed the op with it and union only the parts placed
                // since. Re-unioning placed[index] is idempotent (deepnest exact
                // semantics). Cached unions are Execute outputs (already orientation-
                // normalized) — added as Subjects directly, NEVER re-passed through
                // nfpToClipperWithShift. clipCache is read here concurrently by the
                // rotation-candidate threads and written ONLY on the main thread after
                // join(), so the map is never mutated during the parallel section.
                Clipper2Lib::Clipper64 clipperOp;
                bool localError = false;
                int startIndex = 0;

                if (noRoom.count(makeClipKey(candPart->source.value_or(-1), candPart->Rotation))) {
                    profCount(kNoRoomSkips);
                    return;
                }
                profCount(kRotationCands);
                long long unionIn = 0;
                if (EnableCaches) {
                    auto itc = clipCache.find(makeClipKey(candPart->source.value_or(-1), candPart->Rotation));
                    if (itc != clipCache.end() && itc->second.index < static_cast<int>(placed.size())) {
                        clipperOp.AddSubject(itc->second.nfpp);
                        startIndex = itc->second.index;
                        profCount(kUnionSeeded);
                        if (profOn()) unionIn += pointCount(itc->second.nfpp);
                    }
                }

                for (int jj = startIndex; jj < static_cast<int>(placed.size()); jj++) {
                    ProfTimer ptNfp(prof(0));
                    auto nfpRaw = getOuterNfp(*placed[jj], *candPart, 0);
                    if (!nfpRaw) {
                        localError = true;
                        break;
                    }
                    auto clipperNfpPaths = nfpToClipperWithShift(*nfpRaw, config.clipperScale, placements[jj].x, placements[jj].y);
                    if (profOn()) unionIn += pointCount(clipperNfpPaths);
                    clipperOp.AddSubject(clipperNfpPaths);
                }

                if (localError) return;

                Clipper2Lib::Paths64 unionResult;
                {
                    ProfTimer ptU(prof(1));
                    if (!clipperOp.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, unionResult)) {
                        return;
                    }
                }
                if (profOn()) {
                    profCount(kUnionInPoints, unionIn);
                    profCount(kUnionOutPoints, pointCount(unionResult));
                }

                // Difference with sheet polygon
                Clipper2Lib::Paths64 _finalNfp;
                {
                    ProfTimer ptDiff(prof(6));
                    Clipper2Lib::Clipper64 clipper2;
                    clipper2.AddClip(unionResult);
                    Clipper2Lib::Paths64 sheetSubject(candClipperSheetNfp.begin(), candClipperSheetNfp.end());
                    clipper2.AddSubject(sheetSubject);
                    if (!clipper2.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::EvenOdd, _finalNfp)) {
                        return;
                    }
                }
                ProfTimer ptRest(prof(2));

                if (_finalNfp.empty()) {
                    profCount(kDiffEmpty);
                    result.noRoom = true;
                    return;
                }

                std::vector<NFP> localFinalNfpList;
                for (int jj = 0; jj < static_cast<int>(_finalNfp.size()); jj++) {
                    localFinalNfpList.push_back(toNestCoordinates(_finalNfp[jj], config.clipperScale));
                }

                if (config.edgeSamples > 0) {
                    for (auto& nf : localFinalNfpList)
                        nf = densifyPath(nf, config.edgeSamples);
                }

                // Compute part bounds for this rotation
                PolygonBounds partbounds;
                if (!useHull) {
                    NFP partpoints;
                    for (int mm = 0; mm < candPart->length(); mm++) {
                        partpoints.AddPoint(Point((*candPart)[mm].x, (*candPart)[mm].y));
                    }
                    partbounds = GeometryUtil::getPolygonBounds(partpoints);
                }

                // Score all candidate positions — find local best
                std::optional<double> localMinArea;
                std::optional<double> localMinX;
                std::optional<double> localMinY;

                const bool bboxScoring = (config.placementType == PlacementTypeEnum::gravity ||
                                          config.placementType == PlacementTypeEnum::box ||
                                          config.placementType == PlacementTypeEnum::bottomLeft);
                const bool bottomLeft = config.placementType == PlacementTypeEnum::bottomLeft;
                // Hoisted scalar bounds of the placed-parts layout (box/gravity scoring is
                // pure min/max arithmetic — no per-candidate polygon allocation).
                const double abMinX = allbounds.x, abMinY = allbounds.y;
                const double abMaxX = allbounds.x + allbounds.width;
                const double abMaxY = allbounds.y + allbounds.height;

                // Squeeze: part points sorted once per rotation candidate; per-position
                // hull = merge of the two pre-sorted sets (thread-local scratch).
                std::vector<HullPt> sortedPartPts, hullScratch;
                std::vector<int> upperScratch, lowerScratch;
                if (!bboxScoring) {
                    sortedPartPts.reserve(candPart->length());
                    for (int mm = 0; mm < candPart->length(); mm++)
                        sortedPartPts.push_back({(*candPart)[mm].x, (*candPart)[mm].y});
                    std::sort(sortedPartPts.begin(), sortedPartPts.end(), hullPtLess);
                }

                // Contact re-ranking (non-faithful, bbox modes): collect every candidate,
                // then among near-ties of the primary score pick the max contact length.
                struct CandPos { double sx, sy, area, width; };
                const bool useContact = bboxScoring && !config.faithful && !bottomLeft;
                std::vector<CandPos> contactCands;
                if (useContact) contactCands.reserve(256);

                for (int jj = 0; jj < static_cast<int>(localFinalNfpList.size()); jj++) {
                    auto& nf = localFinalNfpList[jj];
                    profCount(kPositions, nf.length());
                    for (int kk = 0; kk < nf.length(); kk++) {
                        const double sx = nf[kk].x - (*candPart)[0].x;
                        const double sy = nf[kk].y - (*candPart)[0].y;

                        double area = 0;
                        double rectWidth = 0;

                        if (bboxScoring) {
                            const double cminx = std::min(abMinX, partbounds.x + sx);
                            const double cminy = std::min(abMinY, partbounds.y + sy);
                            const double cmaxx = std::max(abMaxX, partbounds.x + partbounds.width + sx);
                            const double cmaxy = std::max(abMaxY, partbounds.y + partbounds.height + sy);
                            rectWidth = cmaxx - cminx;
                            const double rectHeight = cmaxy - cminy;

                            if (bottomLeft) {
                                area = partbounds.x + sx;          // left edge; ties: lowest (below)
                            } else if (config.placementType == PlacementTypeEnum::gravity) {
                                area = 2.0 * rectWidth + partHeightWeight * rectHeight;
                            } else {
                                area = rectWidth * rectHeight;
                            }

                            if (config.gravityWeight > 0 && !bottomLeft) {
                                double partCx = partbounds.x + partbounds.width / 2.0 + sx;
                                double partCy = partbounds.y + partbounds.height / 2.0 + sy;
                                double dist = std::sqrt((partCx - gravityCx) * (partCx - gravityCx) +
                                                        (partCy - gravityCy) * (partCy - gravityCy));
                                area += config.gravityWeight * dist;
                            }
                        } else {
                            area = hullAreaMergedSorted(sortedAllPts, sortedPartPts, sx, sy,
                                                        hullScratch, upperScratch, lowerScratch);
                        }

                        if (useContact) {
                            contactCands.push_back({sx, sy, area, rectWidth});
                            continue;
                        }

                        if (!localMinArea.has_value() ||
                            area < *localMinArea ||
                            (GeometryUtil::_almostEqual(*localMinArea, area) && (!localMinX.has_value() || sx < *localMinX)) ||
                            (GeometryUtil::_almostEqual(*localMinArea, area) && localMinX.has_value() && GeometryUtil::_almostEqual(sx, *localMinX) && sy < localMinY)) {
                            localMinArea = area;
                            result.bestArea = area;
                            result.bestWidth = bboxScoring ? rectWidth : 0;
                            result.bestX = sx;
                            result.bestY = sy;
                            result.valid = true;
                            if (!localMinX.has_value() || sx < *localMinX) {
                                localMinX = sx;
                            }
                            if (!localMinY.has_value() || sy < *localMinY) {
                                localMinY = sy;
                            }
                        }
                    }
                }

                if (useContact && !contactCands.empty()) {
                    // Primary score: min area. Near-ties (within 0.2%) re-ranked by
                    // touching perimeter; remaining ties by min x, then min y.
                    double minArea = contactCands[0].area;
                    for (auto& c : contactCands) minArea = std::min(minArea, c.area);
                    const double tieTol = 0.01 * std::max(1.0, std::fabs(minArea));

                    const std::array<double, 4> partBox = {partbounds.x, partbounds.y,
                                                           partbounds.x + partbounds.width, partbounds.y + partbounds.height};
                    std::array<double, 4> partExtent = {(*candPart)[0].x, (*candPart)[0].y, (*candPart)[0].x, (*candPart)[0].y};
                    for (const Point& pt : candPart->Points) {
                        partExtent[0] = std::min(partExtent[0], pt.x);
                        partExtent[1] = std::min(partExtent[1], pt.y);
                        partExtent[2] = std::max(partExtent[2], pt.x);
                        partExtent[3] = std::max(partExtent[3], pt.y);
                    }
                    std::vector<const PlacedEdges::Edge*> closeEdges;
                    std::vector<int> closeSheetEdges;
                    ProfTimer ptContact(prof(3));
                    const CandPos* best = nullptr;
                    double bestContact = -1;
                    int evals = 0;
                    for (auto& c : contactCands) {
                        if (c.area > minArea + tieTol) continue;
                        if (evals < 64) profCount(kContactEvals);
                        double ct = (evals++ < 64)
                                        ? contactLength(*candPart, c.sx, c.sy, placedEdges, *sheet, 1e-3,
                                                        partBox, partExtent, closeEdges, closeSheetEdges)
                                        : 0;   // cap: degenerate flush runs stay bounded
                        if (!best || ct > bestContact + 1e-9 ||
                            (std::fabs(ct - bestContact) <= 1e-9 &&
                             (c.sx < best->sx || (GeometryUtil::_almostEqual(c.sx, best->sx) && c.sy < best->sy)))) {
                            best = &c;
                            bestContact = ct;
                        }
                    }
                    result.bestArea = best->area;
                    result.bestWidth = best->width;
                    result.bestX = best->sx;
                    result.bestY = best->sy;
                    result.valid = true;
                }

                // Fill the winning PlacementItem + union copy ONCE after the scan (identical
                // outcome — previously rebuilt per improving candidate).
                if (result.valid) {
                    PlacementItem shiftvector;
                    shiftvector.id = candPart->Id;
                    shiftvector.x = result.bestX;
                    shiftvector.y = result.bestY;
                    shiftvector.source = candPart->source.value();
                    shiftvector.rotation = candPart->Rotation;
                    result.position = shiftvector;
                    result.part = candPart;
                    result.combinedNfp = std::move(unionResult);
                }
            };

            // Evaluate rotation candidates in parallel
            if (geneFirst) evalCandidate(0);
            if (geneFirst && candResults[0].valid) {}   // the locked angle works: no other is considered
            else
            if (UseParallel && numCands > 1) {
                int numThreads = std::min(maxThreads(), numCands);
                if (numThreads < 1) numThreads = 1;

                std::atomic<int> nextCand{0};
                auto candWorker = [&]() {
                    for (;;) {
                        int ci = nextCand.fetch_add(1);
                        if (ci >= numCands) break;
                        evalCandidate(ci);
                    }
                };
                std::vector<std::thread> threads;
                for (int t = 1; t < numThreads; t++) threads.emplace_back(candWorker);
                candWorker();
                for (auto& t : threads) t.join();
            } else {
                for (int ci = 0; ci < numCands; ci++) {
                    evalCandidate(ci);
                }
            }

            profCount(kSteps);
            // written here, after the candidate threads have joined (they only read the set)
            for (int ci = 0; ci < numCands; ci++) {
                if (!candResults[ci].noRoom) continue;
                const auto& full = rotationCandidates[ci].rotatedPart;
                noRoom.insert(makeClipKey(full->source.value_or(-1), full->Rotation));
            }
            // Pick global best from candidate results
            int winnerCi = -1;
            for (int ci = 0; ci < numCands; ci++) {
                auto& r = candResults[ci];
                if (!r.valid) continue;

                if (!minarea.has_value() ||
                    r.bestArea < *minarea ||
                    (GeometryUtil::_almostEqual(*minarea, r.bestArea) && (!minx.has_value() || r.bestX < *minx)) ||
                    (GeometryUtil::_almostEqual(*minarea, r.bestArea) && minx.has_value() && GeometryUtil::_almostEqual(r.bestX, *minx) && r.bestY < miny)) {
                    minarea = r.bestArea;
                    minwidth = r.bestWidth;
                    position = r.position;
                    hasPosition = true;
                    winnerPart = r.part;
                    winnerCi = ci;
                    if (!minx.has_value() || r.bestX < *minx) {
                        minx = r.bestX;
                    }
                    if (!miny.has_value() || r.bestY < *miny) {
                        miny = r.bestY;
                    }
                }
            }
            // end rotation candidates evaluation
            if (!hasPosition) profCount(kStepsNoPosition);

            if (hasPosition) {
                // Debug guard (env NFP_VERIFY_PLACE=1): the winning position's reference point
                // must lie ON the combined-NFP boundary (contact) or outside — strictly inside
                // means the part overlaps an already-placed part. Dumps the offending geometry.
                if (std::getenv("NFP_VERIFY_PLACE") != nullptr) {
                    winnerCombinedNfp = candResults[winnerCi].combinedNfp;
                    Clipper2Lib::Point64 refPt(
                        static_cast<int64_t>(std::llround(((*winnerPart)[0].x + position.x) * config.clipperScale)),
                        static_cast<int64_t>(std::llround(((*winnerPart)[0].y + position.y) * config.clipperScale)));
                    int winding = 0;
                    bool onBoundary = false;
                    for (auto& pth : winnerCombinedNfp) {
                        auto rIn = Clipper2Lib::PointInPolygon(refPt, pth);
                        if (rIn == Clipper2Lib::PointInPolygonResult::IsOn) { onBoundary = true; break; }
                        if (rIn == Clipper2Lib::PointInPolygonResult::IsInside)
                            winding += Clipper2Lib::Area(pth) > 0 ? 1 : -1;
                    }
                    std::cerr << "[NFP_VERIFY_PLACE] place id=" << winnerPart->Id
                              << " src=" << winnerPart->source.value_or(-1)
                              << " rot=" << winnerPart->Rotation
                              << " pos=(" << position.x << "," << position.y << ")"
                              << " placed_before=" << placed.size()
                              << " unionPaths=" << winnerCombinedNfp.size()
                              << " refPt=" << (onBoundary ? "ON" : (winding != 0 ? "INSIDE" : "OUT"))
                              << "\n";
                    if (!onBoundary && winding != 0) {
                        std::cerr << "[NFP_VERIFY_PLACE] BUG: part src=" << winnerPart->source.value_or(-1)
                                  << " rot=" << winnerPart->Rotation
                                  << " placed STRICTLY INSIDE combined NFP at (" << position.x
                                  << ", " << position.y << "), placed_count=" << placed.size()
                                  << ", union paths=" << winnerCombinedNfp.size() << "\n";
                        for (auto& pth : winnerCombinedNfp) {
                            std::cerr << "  union path area=" << (Clipper2Lib::Area(pth) /
                                         (config.clipperScale * config.clipperScale)) << ":";
                            for (auto& pt : pth)
                                std::cerr << " " << (pt.x / config.clipperScale) << ","
                                          << (pt.y / config.clipperScale);
                            std::cerr << "\n";
                        }
                        std::cerr << "  ref point: " << ((*winnerPart)[0].x + position.x) << ","
                                  << ((*winnerPart)[0].y + position.y) << "\n";
                    }
                }

                // Cache EVERY valid candidate's union (not just the winner): each union
                // covers placed[0..size-1] for its (source, rotation) key, so duplicate-
                // quantity parts and losing rotations of later parts seed from it and
                // union only the parts placed since (deepnest's incremental clipCache).
                // Written on the main thread strictly after the candidate threads joined.
                if (EnableCaches) {
                    for (auto& r : candResults) {
                        if (!r.valid) continue;
                        ClipCacheItem cacheItem;
                        cacheItem.index = static_cast<int>(placed.size()) - 1;
                        cacheItem.nfpp = std::move(r.combinedNfp);
                        clipCache[makeClipKey(r.part->source.value_or(-1), r.part->Rotation)] =
                            std::move(cacheItem);
                    }
                }

                part = winnerPart;
                parts[i] = winnerPart;
                placed.push_back(part);
                totalPlaced++;
                if (config.exactFit) snapOntoSheet(*sheet, *part, position.x, position.y, 1.0 / config.clipperScale);
                placements.push_back(position);
                placedEdges.add(*part, position.x, position.y);
            } else if (config.strictOrder && !aborted()) {
                const double area = std::fabs(GeometryUtil::polygonArea(*part));
                if (area < refusedArea && placeTogether(i)) continue;
                refusedArea = std::min(refusedArea, area);
                if (fitsLaterSheet()) { sheetClosed = true; break; }
            }
        }

        // Compaction: re-place each part into tighter positions
        if (!placed.empty() && config.compactionPasses > 0) {
            compactPlacements(placed, placements, *sheet, config);
        }

        // Debug guard (env NFP_VERIFY_OVERLAP=1): pairwise intersection area of the placed outlines.
        if (std::getenv("NFP_VERIFY_OVERLAP") != nullptr) {
            for (size_t a = 0; a < placed.size(); a++) {
                for (size_t b = a + 1; b < placed.size(); b++) {
                    Clipper2Lib::Paths64 pa{ClipperUtil::ScaleUpPathsShifted(*placed[a], 1e4, placements[a].x, placements[a].y)};
                    Clipper2Lib::Paths64 pb{ClipperUtil::ScaleUpPathsShifted(*placed[b], 1e4, placements[b].x, placements[b].y)};
                    double ia = 0;
                    for (auto& q : Clipper2Lib::Intersect(pa, pb, Clipper2Lib::FillRule::NonZero))
                        ia += std::fabs(Clipper2Lib::Area(q)) / 1e8;
                    if (ia > 1e-3) {
                        std::cerr << "[NFP_VERIFY_OVERLAP] area=" << ia << " A(order " << a << ") src=" << placed[a]->source.value_or(-1)
                                  << " rot=" << placed[a]->Rotation << " at (" << placements[a].x << "," << placements[a].y << ")"
                                  << "  B(order " << b << ") src=" << placed[b]->source.value_or(-1) << " rot=" << placed[b]->Rotation
                                  << " at (" << placements[b].x << "," << placements[b].y << ")\n";
                        auto nf = getOuterNfp(*placed[a], *placed[b], 0);
                        if (nf) {
                            std::cerr << "  nfp(A,B) outer:";
                            for (auto& pt : nf->Points) std::cerr << " " << pt.x << "," << pt.y;
                            std::cerr << "\n  children=" << nf->children.size() << "  B[0]=" << (*placed[b])[0].x << "," << (*placed[b])[0].y << "\n";
                            for (auto& ch : nf->children) {
                                std::cerr << "   child lobe=" << ch->forbiddenLobe << ":";
                                for (auto& pt : ch->Points) std::cerr << " " << pt.x << "," << pt.y;
                                std::cerr << "\n";
                            }
                        }
                        std::cerr << "  A:";
                        for (auto& pt : placed[a]->Points) std::cerr << " " << pt.x << "," << pt.y;
                        std::cerr << "\n  B:";
                        for (auto& pt : placed[b]->Points) std::cerr << " " << pt.x << "," << pt.y;
                        std::cerr << "\n";
                    }
                }
            }
        }

        // Recompute minwidth/minarea after compaction
        const bool ownFitnessWeight = !std::isnan(config.fitnessHeightWeight) && !config.faithful;
        if (!placed.empty() && (config.compactionPasses > 0 || ownFitnessWeight || (config.cleanFitness && !config.faithful) || config.strictOrder ||
                                config.placementType == PlacementTypeEnum::bottomLeft)) {
            // Recompute minwidth/minarea from compacted layout
            NFP allPtsFinal;
            for (i = 0; i < static_cast<int>(placed.size()); i++) {
                for (j = 0; j < placed[i]->length(); j++) {
                    allPtsFinal.AddPoint(Point(
                        (*placed[i])[j].x + placements[i].x,
                        (*placed[i])[j].y + placements[i].y));
                }
            }
            auto bounds = GeometryUtil::getPolygonBounds(allPtsFinal);
            minwidth = bounds.width;
            if (config.placementType == PlacementTypeEnum::gravity || config.placementType == PlacementTypeEnum::bottomLeft) {
                minarea = 2.0 * bounds.width + (ownFitnessWeight ? config.fitnessHeightWeight : config.heightWeight) * bounds.height;
            } else {
                minarea = bounds.width * bounds.height;
            }
        }

        // A sheet costs its area when it takes a part. One that takes none is skipped: it costs nothing when a later
        // sheet is used, and as before when the nest ends without one (parts are left over then).
        if (placements.empty()) {
            skippedArea += sheetarea;
            skippedCost += sheetCost;
        } else {
            skippedArea = skippedCost = 0;
            totalsheetarea += sheetarea;
            fitness += sheetCost;
        }

        if (!minwidth.has_value()) {
            // no placement
        } else {
            // canonical C#: only minwidth/sheetarea (minarea is the local position-selection metric)
            fitness += config.faithful ? (*minwidth / sheetarea) : ((*minwidth / sheetarea) + *minarea);
        }

        // Remove placed parts
        for (i = 0; i < static_cast<int>(placed.size()); i++) {
            for (j = 0; j < static_cast<int>(parts.size()); j++) {
                if (parts[j].get() == placed[i].get()) {
                    parts.erase(parts.begin() + j);
                    break;
                }
            }
        }

        if (!placements.empty()) {
            SheetPlacementItem item;
            item.sheetId = sheet->Id;
            item.sheetSource = sheet->source.value();
            item.sheetplacements = placements;
            allplacements.push_back(item);
        } else if (aborted()) {
            break;
        } else if (config.strictOrder) {
            if (!sheetClosed) break;       // no sheet from here on takes any of the parts left
        } else {
            // None of the parts left fits this sheet, so none will fit a later sheet of the same shape: those are
            // decided here, once. Sheets of another shape follow, they may be larger.
            sheets.erase(std::remove_if(sheets.begin(), sheets.end(),
                                        [&](const auto& later) { return sameShape(*sheet, *later); }), sheets.end());
        }

        if (sheets.empty()) break;
    }
    totalsheetarea += skippedArea;
    fitness += skippedCost;

    // Parts that couldn't be placed — penalty. Canonical C#: +2 per unplaced part.
    for (i = 0; i < static_cast<int>(parts.size()); i++) {
        fitness += config.faithful ? 2.0 : (100000000.0 * (std::fabs(GeometryUtil::polygonArea(*parts[i])) / totalsheetarea));
    }

    SheetPlacement result;
    result.placements = {allplacements};
    result.fitness = fitness;

    return result;
}

// =============================================================================
// Compaction — re-place parts into tighter positions using cached NFPs
// =============================================================================

void NfpWorker::compactPlacements(
    std::vector<std::shared_ptr<NFP>>& placed,
    std::vector<PlacementItem>& placements,
    NFP& sheet, const NestConfig& config)
{
    int numParts = static_cast<int>(placed.size());
    if (numParts <= 1) return;

    for (int pass = 0; pass < config.compactionPasses; pass++) {
        bool anyImproved = false;

        // Re-place last-placed parts first (they got worst positions)
        for (int ci = numParts - 1; ci >= 0; ci--) {
            if (aborted()) return;   // cooperative budget/cancel; placements stay valid as-is
            auto& part = placed[ci];

            // 1. Get inner NFP (sheet feasible region for this part)
            auto sheetNfp = getInnerNfp(sheet, *part, 0, config);
            if (sheetNfp.empty() || sheetNfp[0]->length() == 0) continue;

            auto clipperSheetNfp = innerNfpToClipperCoordinates(sheetNfp, config);

            // 2. Build union of outer NFPs for all OTHER placed parts
            Clipper2Lib::Clipper64 clipper;
            bool error = false;

            for (int oj = 0; oj < numParts; oj++) {
                if (oj == ci) continue;

                auto nfpResult = getOuterNfp(*placed[oj], *part, 0);
                if (!nfpResult) { error = true; break; }

                auto clipperNfpPaths = nfpToClipperWithShift(*nfpResult, config.clipperScale, placements[oj].x, placements[oj].y);
                clipper.AddSubject(clipperNfpPaths);
            }

            if (error) continue;

            // Union of all outer NFPs
            Clipper2Lib::Paths64 unionResult;
            if (!clipper.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, unionResult)) {
                continue;
            }

            // 3. Feasible region = sheetNfp - union(outerNfps)
            Clipper2Lib::Clipper64 clipper2;
            clipper2.AddClip(unionResult);
            Clipper2Lib::Paths64 sheetSubject(clipperSheetNfp.begin(), clipperSheetNfp.end());
            clipper2.AddSubject(sheetSubject);

            Clipper2Lib::Paths64 feasibleClip;
            if (!clipper2.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::EvenOdd, feasibleClip)) {
                continue;
            }
            if (feasibleClip.empty()) continue;

            // Convert to nest coordinates
            std::vector<NFP> feasibleList;
            for (int fi = 0; fi < static_cast<int>(feasibleClip.size()); fi++) {
                feasibleList.push_back(toNestCoordinates(feasibleClip[fi], config.clipperScale));
            }

            // Densify edges
            if (config.edgeSamples > 0) {
                for (auto& nf : feasibleList)
                    nf = densifyPath(nf, config.edgeSamples);
            }

            // 4. Score all candidates (same logic as main loop)
            // Build allpoints from all OTHER placed parts
            NFP allpoints;
            for (int oj = 0; oj < numParts; oj++) {
                if (oj == ci) continue;
                for (int m = 0; m < placed[oj]->length(); m++) {
                    allpoints.AddPoint(Point(
                        (*placed[oj])[m].x + placements[oj].x,
                        (*placed[oj])[m].y + placements[oj].y));
                }
            }

            PolygonBounds allbounds = GeometryUtil::getPolygonBounds(allpoints);
            NFP partpoints;
            for (int m = 0; m < part->length(); m++) {
                partpoints.AddPoint(Point((*part)[m].x, (*part)[m].y));
            }
            PolygonBounds partbounds = GeometryUtil::getPolygonBounds(partpoints);

            // Q4b: origin-anchored gravity (see placeParts) — same pull during compaction.
            double gravityCx = config.faithful ? (allbounds.x + allbounds.width / 2.0) : 0.0;
            double gravityCy = config.faithful ? (allbounds.y + allbounds.height / 2.0) : 0.0;

            std::optional<double> bestArea;
            std::optional<double> bestX, bestY;
            double bestSx = 0, bestSy = 0;
            bool foundBetter = false;

            const bool bboxScoring = (config.placementType == PlacementTypeEnum::gravity ||
                                      config.placementType == PlacementTypeEnum::box ||
                                      config.placementType == PlacementTypeEnum::bottomLeft);
            const bool bottomLeft = config.placementType == PlacementTypeEnum::bottomLeft;
            const double abMinX = allbounds.x, abMinY = allbounds.y;
            const double abMaxX = allbounds.x + allbounds.width;
            const double abMaxY = allbounds.y + allbounds.height;

            // Squeeze: pre-sort the other-parts points and this part's points once per ci.
            std::vector<HullPt> sortedAllPts, sortedPartPts, hullScratch;
            std::vector<int> upperScratch, lowerScratch;
            if (!bboxScoring) {
                sortedAllPts.reserve(allpoints.length());
                for (int m = 0; m < allpoints.length(); m++)
                    sortedAllPts.push_back({allpoints[m].x, allpoints[m].y});
                std::sort(sortedAllPts.begin(), sortedAllPts.end(), hullPtLess);
                sortedPartPts.reserve(part->length());
                for (int m = 0; m < part->length(); m++)
                    sortedPartPts.push_back({(*part)[m].x, (*part)[m].y});
                std::sort(sortedPartPts.begin(), sortedPartPts.end(), hullPtLess);
            }

            // Score one candidate shift (scalar min/max for box/gravity — identical math
            // to the old 8-point polygon + getPolygonBounds, no allocation).
            auto scoreShift = [&](double sx, double sy) -> double {
                double area;
                if (bboxScoring) {
                    const double cminx = std::min(abMinX, partbounds.x + sx);
                    const double cminy = std::min(abMinY, partbounds.y + sy);
                    const double cmaxx = std::max(abMaxX, partbounds.x + partbounds.width + sx);
                    const double cmaxy = std::max(abMaxY, partbounds.y + partbounds.height + sy);
                    const double rw = cmaxx - cminx, rh = cmaxy - cminy;
                    area = bottomLeft ? (partbounds.x + sx) + 1e-6 * (partbounds.y + sy)
                           : (config.placementType == PlacementTypeEnum::gravity)
                               ? 2.0 * rw + config.heightWeight * rh
                               : rw * rh;
                    if (config.gravityWeight > 0 && !bottomLeft) {
                        double partCx = partbounds.x + partbounds.width / 2.0 + sx;
                        double partCy = partbounds.y + partbounds.height / 2.0 + sy;
                        double dist = std::sqrt((partCx - gravityCx) * (partCx - gravityCx) +
                                                (partCy - gravityCy) * (partCy - gravityCy));
                        area += config.gravityWeight * dist;
                    }
                } else {
                    // Squeeze mode: hull-area scoring (rewards interlocking)
                    area = hullAreaMergedSorted(sortedAllPts, sortedPartPts, sx, sy,
                                                hullScratch, upperScratch, lowerScratch);
                }
                return area;
            };

            for (int fi = 0; fi < static_cast<int>(feasibleList.size()); fi++) {
                auto& nf = feasibleList[fi];
                for (int k = 0; k < nf.length(); k++) {
                    const double sx = nf[k].x - (*part)[0].x;
                    const double sy = nf[k].y - (*part)[0].y;
                    double area = scoreShift(sx, sy);

                    if (!bestArea.has_value() ||
                        area < *bestArea ||
                        (GeometryUtil::_almostEqual(*bestArea, area) && (!bestX.has_value() || sx < *bestX)) ||
                        (GeometryUtil::_almostEqual(*bestArea, area) && bestX.has_value() && GeometryUtil::_almostEqual(sx, *bestX) && sy < bestY)) {
                        bestArea = area;
                        bestSx = sx;
                        bestSy = sy;
                        foundBetter = true;
                        if (!bestX.has_value() || sx < *bestX) bestX = sx;
                        if (!bestY.has_value() || sy < *bestY) bestY = sy;
                    }
                }
            }

            // 5. Update if better position found
            if (foundBetter) {
                double curArea = scoreShift(placements[ci].x, placements[ci].y);
                if (*bestArea < curArea - 1e-6) {
                    PlacementItem bestPos;
                    bestPos.id = part->Id;
                    bestPos.x = bestSx;
                    bestPos.y = bestSy;
                    bestPos.source = part->source.value();
                    bestPos.rotation = part->Rotation;
                    if (config.exactFit) snapOntoSheet(sheet, *part, bestPos.x, bestPos.y, 1.0 / config.clipperScale);
                    placements[ci] = bestPos;
                    anyImproved = true;
                }
            }

            // 6. Sliding refinement (env NFP_SLIDE=1, non-faithful): from the current
            // position, slide continuously toward the origin along {left, down,
            // diagonal} to the first feasible-boundary hit, accepting the best-scoring
            // point along the ray. Vertex-replace can only reach feasible-region
            // VERTICES; the score optimum along a ray is usually mid-edge.
            // feasibleList depends only on the OTHER parts, so it stays valid while
            // this part slides.
            if (config.slideCompaction && !config.faithful) {
                static const double dirs[3][2] = {
                    {-1.0, 0.0}, {0.0, -1.0}, {-0.70710678118654752, -0.70710678118654752}};
                bool slid = true;
                for (int round = 0; slid && round < 4; round++) {
                    slid = false;
                    for (const auto& d : dirs) {
                        const double Rx = (*part)[0].x + placements[ci].x;
                        const double Ry = (*part)[0].y + placements[ci].y;
                        double tExit = rayFirstHit(feasibleList, Rx, Ry, d[0], d[1]);
                        if (tExit <= 1e-6) continue;
                        // the ray may start ON the boundary heading outside — verify
                        if (!regionContains(feasibleList,
                                            Rx + 0.5 * tExit * d[0], Ry + 0.5 * tExit * d[1]))
                            continue;

                        const double curScore = scoreShift(placements[ci].x, placements[ci].y);
                        // presample (handles non-convex box-mode score), then refine
                        double tBest = 0, sBest = curScore;
                        const int NS = 16;
                        for (int s = 1; s <= NS; s++) {
                            const double t = tExit * s / NS;
                            const double sc = scoreShift(placements[ci].x + t * d[0],
                                                         placements[ci].y + t * d[1]);
                            if (sc < sBest) { sBest = sc; tBest = t; }
                        }
                        // local ternary refinement around the best sample (gravity
                        // score is convex along the ray; box benefits too locally)
                        double lo = std::max(0.0, tBest - tExit / NS);
                        double hi = std::min(tExit, tBest + tExit / NS);
                        for (int it = 0; it < 24; it++) {
                            const double m1 = lo + (hi - lo) / 3.0;
                            const double m2 = hi - (hi - lo) / 3.0;
                            const double f1 = scoreShift(placements[ci].x + m1 * d[0],
                                                         placements[ci].y + m1 * d[1]);
                            const double f2 = scoreShift(placements[ci].x + m2 * d[0],
                                                         placements[ci].y + m2 * d[1]);
                            if (f1 <= f2) hi = m2; else lo = m1;
                        }
                        {
                            const double tm = 0.5 * (lo + hi);
                            const double sm = scoreShift(placements[ci].x + tm * d[0],
                                                         placements[ci].y + tm * d[1]);
                            if (sm < sBest) { sBest = sm; tBest = tm; }
                        }

                        if (tBest <= 1e-7 || sBest >= curScore - 1e-6) continue;
                        // landing feasibility insurance: halve on failure (rounding)
                        double tLand = tBest;
                        int halvings = 0;
                        while (halvings < 6 &&
                               !regionContains(feasibleList, Rx + tLand * d[0], Ry + tLand * d[1])) {
                            tLand *= 0.5;
                            halvings++;
                        }
                        if (halvings >= 6) continue;
                        if (scoreShift(placements[ci].x + tLand * d[0],
                                       placements[ci].y + tLand * d[1]) >= curScore - 1e-6)
                            continue;

                        placements[ci].x += tLand * d[0];
                        placements[ci].y += tLand * d[1];
                        anyImproved = true;
                        slid = true;
                    }
                }
            }
        }

        if (!anyImproved) break;
    }
}

// =============================================================================
// Worker coordination
// =============================================================================

void NfpWorker::sync() {
    auto start = std::chrono::high_resolution_clock::now();

    auto placement = placeParts(
        data.sheets,
        std::vector<std::shared_ptr<NFP>>(parts_vec.begin(), parts_vec.end()),
        data.config, index);

    auto end = std::chrono::high_resolution_clock::now();
    LastPlacePartTime = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    placement.index = data.index;
    if (ResponseAction) {
        ResponseAction(placement);
    }
}

void NfpWorker::BackgroundStart(DataInfo d) {
    this->data = d;
    index = d.index;
    auto& individual = d.individual;
    auto& parts = individual.placements;
    auto& rotations = individual.Rotation;
    auto& ids = d.ids;
    auto& sources = d.sources;
    auto& children = d.children;

    for (size_t i = 0; i < parts.size(); i++) {
        parts[i]->Rotation = rotations[i];
        parts[i]->rotationLocked = individual.rotationLocked[i] != 0;
        parts[i]->placePolicy = i < individual.partPolicy.size() ? individual.partPolicy[i] : -1;
        parts[i]->Id = ids[i];
        parts[i]->source = sources[i];
        if (!d.config.simplify) {
            parts[i]->children = children[i];
        }
    }

    for (size_t i = 0; i < d.sheets.size(); i++) {
        d.sheets[i]->Id = d.sheetids[i];
        d.sheets[i]->source = d.sheetsources[i];
        d.sheets[i]->children = d.sheetchildren[i];
    }

    // preprocess — O(1) dedup via key set (inpairs was a linear scan inside the pair loop)
    std::vector<NfpPair> pairs;
    std::unordered_set<uint64_t> pairKeys;

    for (size_t i = 0; i < parts.size(); i++) {
        auto& B = parts[i];
        for (size_t j = 0; j < i; j++) {
            auto& A = parts[j];
            NfpPair key;
            key.A = A.get();
            key.B = B.get();
            key.ARotation = A->Rotation;
            key.BRotation = B->Rotation;
            key.Asource = A->source.value();
            key.Bsource = B->source.value();

            DbCacheKey doc;
            doc.A = A->source.value();
            doc.B = B->source.value();
            doc.ARotation = A->Rotation;
            doc.BRotation = B->Rotation;

            // Symmetric cache: these pairs are served (and computed on demand) from base entries.
            if (SymmetricNfp && latticeAngle(key.ARotation) && latticeAngle(key.BRotation)) continue;
            uint64_t pk = makeProcessKey(key.Asource, key.Bsource, key.ARotation, key.BRotation);
            if (pairKeys.insert(pk).second && !window.db->has(doc)) {
                pairs.push_back(key);
            }
        }
    }

    this->parts_vec = std::vector<std::shared_ptr<NFP>>(parts.begin(), parts.end());

    if (!pairs.empty()) {
        auto ret1 = pmapDeepNest(pairs);
        thenDeepNest(ret1, parts);
    } else {
        sync();
    }
}

SheetPlacement NfpWorker::evaluateCandidate(DataInfo d) {
    // Same logic as BackgroundStart + sync, but on LOCAL transient state so it is safe to run
    // concurrently for many candidates on one worker (the caches it touches are mutex-protected).
    auto& individual = d.individual;
    auto& parts = individual.placements;   // deep-cloned by caller -> safe to mutate
    auto& rotations = individual.Rotation;
    auto& ids = d.ids;
    auto& sources = d.sources;
    auto& children = d.children;

    for (size_t i = 0; i < parts.size(); i++) {
        parts[i]->Rotation = rotations[i];
        parts[i]->rotationLocked = individual.rotationLocked[i] != 0;
        parts[i]->placePolicy = i < individual.partPolicy.size() ? individual.partPolicy[i] : -1;
        parts[i]->Id = ids[i];
        parts[i]->source = sources[i];
        if (!d.config.simplify) {
            parts[i]->children = children[i];  // caller supplies isolated (cloned) children
        }
    }
    // NOTE: d.sheets already have Id/source/children assigned by the caller (read-only here).

    // Build the set of part-pair NFPs this candidate needs that aren't already cached.
    // O(1) dedup via key set (inpairs was a linear scan inside the pair loop).
    std::vector<NfpPair> pairs;
    std::unordered_set<uint64_t> pairKeys;
    for (size_t i = 0; i < parts.size(); i++) {
        auto& B = parts[i];
        for (size_t j = 0; j < i; j++) {
            auto& A = parts[j];
            NfpPair key;
            key.A = A.get();
            key.B = B.get();
            key.ARotation = A->Rotation;
            key.BRotation = B->Rotation;
            key.Asource = A->source.value();
            key.Bsource = B->source.value();

            DbCacheKey doc;
            doc.A = A->source.value();
            doc.B = B->source.value();
            doc.ARotation = A->Rotation;
            doc.BRotation = B->Rotation;

            // Symmetric cache: these pairs are served (and computed on demand) from base entries.
            if (SymmetricNfp && latticeAngle(key.ARotation) && latticeAngle(key.BRotation)) continue;
            uint64_t pk = makeProcessKey(key.Asource, key.Bsource, key.ARotation, key.BRotation);
            if (pairKeys.insert(pk).second && !window.db->has(doc)) {
                pairs.push_back(key);
            }
        }
    }

    std::vector<std::shared_ptr<NFP>> localParts(parts.begin(), parts.end());

    if (!pairs.empty()) {
        auto ret1 = pmapDeepNest(pairs);
        // thenDeepNest, but WITHOUT the trailing sync() (we return the placement instead).
        for (size_t i = 0; i < ret1.size(); i++) {
            if (aborted()) break;
            thenIterate(ret1[i], localParts);
        }
    }

    auto placement = placeParts(d.sheets, localParts, d.config, d.index);
    placement.index = d.index;
    return placement;
}

std::shared_ptr<NFP> NfpWorker::getPart(int source, const std::vector<std::shared_ptr<NFP>>& parts) {
    for (size_t k = 0; k < parts.size(); k++) {
        if (parts[k]->source.has_value() && parts[k]->source.value() == source) {
            return parts[k];
        }
    }
    return nullptr;
}

void NfpWorker::thenIterate(NfpPair& processed, const std::vector<std::shared_ptr<NFP>>& parts) {
    // Entry skipped by an abort/deadline in pmapDeepNest (sources flagged -1): never cache it —
    // an empty doc under a real key would wrongly mark that pair "no NFP" for the rest of the solve.
    if (processed.Asource < 0 || processed.Bsource < 0) return;

    auto A = getPart(processed.Asource, parts);
    auto B = getPart(processed.Bsource, parts);

    std::vector<std::shared_ptr<NFP>> Achildren;
    if (A && !A->children.empty()) {
        for (size_t j = 0; j < A->children.size(); j++) {
            Achildren.push_back(std::make_shared<NFP>(rotatePolygon(*A->children[j], processed.ARotation)));
        }
    }

    if (!Achildren.empty()) {
        auto Brotated = std::make_shared<NFP>(rotatePolygon(*B, processed.BRotation));
        auto bbounds = GeometryUtil::getPolygonBounds(*Brotated);
        std::vector<std::shared_ptr<NFP>> cnfp;

        for (size_t j = 0; j < Achildren.size(); j++) {
            auto cbounds = GeometryUtil::getPolygonBounds(*Achildren[j]);
            if (cbounds.width > bbounds.width && cbounds.height > bbounds.height) {
                auto innerResult = getInnerNfp(*Achildren[j], *Brotated, 1, data.config);
                if (!innerResult.empty()) {
                    cnfp.insert(cnfp.end(), innerResult.begin(), innerResult.end());
                }
            }
        }

        if (processed.nfp) {
            // Replace pocket/hole children with the precise hole inner-NFPs, but KEEP
            // forbidden lobes — they are real exclusion regions of a multi-region NFP.
            processed.nfp->children.erase(
                std::remove_if(processed.nfp->children.begin(), processed.nfp->children.end(),
                               [](const std::shared_ptr<NFP>& c) { return !c->forbiddenLobe; }),
                processed.nfp->children.end());
            for (auto& c : cnfp) {
                processed.nfp->children.push_back(c);
            }
        }
    }

    DbCacheKey doc;
    doc.A = processed.Asource;
    doc.B = processed.Bsource;
    doc.ARotation = processed.ARotation;
    doc.BRotation = processed.BRotation;
    if (processed.nfp) {
        doc.nfp = {processed.nfp};
    }
    window.db->insert(doc);
}

void NfpWorker::thenDeepNest(std::vector<NfpPair>& processed, const std::vector<std::shared_ptr<NFP>>& parts) {
    if (UseParallel && processed.size() > 1) {
        int n = static_cast<int>(processed.size());
        int numThreads = std::min(maxThreads(), n);
        if (numThreads < 1) numThreads = 1;

        auto worker = [&](int threadId) {
            for (int i = threadId; i < n; i += numThreads) {
                if (aborted()) return;   // cooperative budget/cancel (hole inner-NFPs are heavy)
                thenIterate(processed[i], parts);
            }
        };

        std::vector<std::thread> threads;
        for (int t = 1; t < numThreads; t++) {
            threads.emplace_back(worker, t);
        }
        worker(0);
        for (auto& t : threads) t.join();
    } else {
        for (size_t i = 0; i < processed.size(); i++) {
            if (aborted()) break;
            thenIterate(processed[i], parts);
        }
    }
    sync();
}

std::vector<NfpPair> NfpWorker::pmapDeepNest(std::vector<NfpPair>& pairs) {
    std::vector<NfpPair> ret(pairs.size());

    // Cooperative abort/deadline (budget enforcement INSIDE a generation): skipped entries keep
    // their default state (null A/B/nfp, source 0) — the consumers below skip un-processed pairs
    // by checking `skipped`, so no bogus (0,0) cache doc is ever inserted for them.
    std::vector<char> done(pairs.size(), 0);

    if (UseParallel && pairs.size() > 1) {
        int n = static_cast<int>(pairs.size());
        int numThreads = std::min(maxThreads(), n);
        if (numThreads < 1) numThreads = 1;

        auto worker = [&](int threadId) {
            for (int i = threadId; i < n; i += numThreads) {
                if (aborted()) return;
                ret[i] = process(pairs[i]);
                done[i] = 1;
            }
        };

        std::vector<std::thread> threads;
        for (int t = 1; t < numThreads; t++) {
            threads.emplace_back(worker, t);
        }
        worker(0); // main thread does work too
        for (auto& t : threads) t.join();
    } else {
        for (size_t i = 0; i < pairs.size(); i++) {
            if (aborted()) break;
            ret[i] = process(pairs[i]);
            done[i] = 1;
        }
    }
    // Mark skipped entries so consumers don't cache them: flag = A==B==nullptr AND nfp==nullptr AND
    // sources both -1 (impossible for a processed pair, whose sources are always kept).
    for (size_t i = 0; i < ret.size(); i++)
        if (!done[i]) { ret[i].Asource = -1; ret[i].Bsource = -1; ret[i].nfp = nullptr; }
    return ret;
}

NfpPair NfpWorker::process(NfpPair pair) {
    auto A = rotatePolygon(*pair.A, pair.ARotation);
    auto B = rotatePolygon(*pair.B, pair.BRotation);
    if (SymmetricNfp) {
        A.source = pair.Asource;
        B.source = pair.Bsource;
        if (auto nfp = pairNfp(A, B)) {
            pair.A = nullptr;
            pair.B = nullptr;
            pair.nfp = nfp;
            return pair;
        }
    }

    auto Ac = ClipperUtil::ScaleUpPaths(A, 10000000);
    auto Bc = ClipperUtil::ScaleUpPaths(B, 10000000);
    for (auto& pt : Bc) {
        pt.x *= -1;
        pt.y *= -1;
    }

    // MinkowskiSum(A, -B) (pattern=A, path=-B), matching the C# engine (Background.process). The
    // swapped order (Bc, Ac) is only equivalent for convex parts; for CONCAVE parts it yields a wrong
    // NFP and overlapping placements. This is the pairwise NFP that pmapDeepNest caches for placeParts.
    auto solution = minkowskiNfpLoops(Ac, Bc);
    std::shared_ptr<NFP> clipperNfp;
    std::optional<double> largestArea;
    int primaryIndex = -1;

    // Primary outer = the largest CCW loop (most-negative SVGNest-signed area). A concave
    // NFP is often MULTI-REGION: keep EVERY other loop too — CCW loops are additional
    // forbidden lobes (forbiddenLobe=true), CW loops are holes/pockets where B fits.
    // The old "largest loop only" selection dropped real exclusion zones, letting parts
    // be placed inside a discarded lobe (exactly on top of an identical part).
    for (size_t i = 0; i < solution.size(); i++) {
        NFP n = toNestCoordinates(solution[i], 10000000);
        double sarea = -GeometryUtil::polygonArea(n);
        if (!largestArea.has_value() || *largestArea < sarea) {
            clipperNfp = std::make_shared<NFP>(n);
            largestArea = sarea;
            primaryIndex = static_cast<int>(i);
        }
    }
    if (!clipperNfp) {
        pair.A = nullptr;
        pair.B = nullptr;
        pair.nfp = nullptr;
        return pair;
    }
    for (size_t i = 0; i < solution.size(); i++) {
        if (static_cast<int>(i) == primaryIndex) continue;
        auto child = std::make_shared<NFP>(toNestCoordinates(solution[i], 10000000));
        if (child->length() < 3) continue;
        if (GeometryUtil::polygonArea(*child) < 0) {
            // CCW loop = additional forbidden region (multi-lobe NFP) — always keep.
            child->forbiddenLobe = true;
        } else {
            // CW loop = either a genuine NFP hole (pocket where B fits without overlap)
            // or the deep-overlap interior ARTIFACT of the quad-union sweep. Validate by
            // actually testing overlap; drop artifacts (their area stays covered by the
            // outer loop's fill, so dropping is exactly the old correct convex behavior).
            Clipper2Lib::Point64 ip;
            if (!interiorPointOf(solution[i], ip) || !isGenuineNfpHole(Ac, Bc, ip)) continue;
        }
        clipperNfp->children.push_back(child);
    }

    for (int i = 0; i < clipperNfp->length(); i++) {
        (*clipperNfp)[i].x += B[0].x;
        (*clipperNfp)[i].y += B[0].y;
    }
    for (auto& child : clipperNfp->children) {
        for (int i = 0; i < child->length(); i++) {
            (*child)[i].x += B[0].x;
            (*child)[i].y += B[0].y;
        }
    }

    pair.A = nullptr;
    pair.B = nullptr;
    pair.nfp = clipperNfp;

    if (std::getenv("NFP_DUMP_PAIR") != nullptr && clipperNfp) {
        std::cerr << "[NFP_DUMP_PAIR] (" << pair.Asource << "," << pair.Bsource
                  << "," << pair.ARotation << "," << pair.BRotation << ") "
                  << clipperNfp->length() << " pts, area="
                  << GeometryUtil::polygonArea(*clipperNfp) << ", loops_in_solution="
                  << solution.size() << ":";
        for (int i = 0; i < clipperNfp->length(); i++)
            std::cerr << " " << (*clipperNfp)[i].x << "," << (*clipperNfp)[i].y;
        std::cerr << "\n";
    }

    return pair;
}

// =============================================================================
// NfpCache / dbCache implementation
// =============================================================================

NfpCache::NfpCache() {
    db = std::make_unique<dbCache>(this);
}

NfpCache::NfpCache(NfpCache&& other) noexcept
    : nfpCache(std::move(other.nfpCache)), db(std::move(other.db)) {
    if (db) db->setWindow(this);
}

NfpCache& NfpCache::operator=(NfpCache&& other) noexcept {
    if (this != &other) {
        nfpCache = std::move(other.nfpCache);
        db = std::move(other.db);
        if (db) db->setWindow(this);
    }
    return *this;
}

uint64_t dbCache::getKey(const DbCacheKey& obj) const {
    uint64_t k = 0;
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.A.value_or(-1) + 1)));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.B.value_or(-1) + 1)));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(
        static_cast<int32_t>(std::round(obj.ARotation * 10000)))));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(
        static_cast<int32_t>(std::round(obj.BRotation * 10000)))));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(obj.Type)));
    return k;
}

bool dbCache::has(const DbCacheKey& obj) {
    std::shared_lock<std::shared_mutex> lock(lockobj);
    auto key = getKey(obj);
    return window->nfpCache.count(key) > 0;
}

void dbCache::insert(const DbCacheKey& obj, bool inner) {
    auto key = getKey(obj);
    std::unique_lock<std::shared_mutex> lock(lockobj);
    if (!window->nfpCache.count(key)) {
        window->nfpCache[key] = NfpWorker::cloneNfp(obj.nfp, inner);
    }
}

std::vector<std::shared_ptr<NFP>> dbCache::find(const DbCacheKey& obj, bool inner) {
    std::shared_lock<std::shared_mutex> lock(lockobj);
    auto key = getKey(obj);
    auto it = window->nfpCache.find(key);
    if (it != window->nfpCache.end()) {
        return it->second;  // Return cached shared_ptrs directly — callers clone before modifying
    }
    return {};
}

} // namespace nest
