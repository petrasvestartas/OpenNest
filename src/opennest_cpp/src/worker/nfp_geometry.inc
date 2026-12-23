// Part of NfpWorker.cpp (included there, inside namespace nest): geometry behind the no-fit and inner-fit polygons that Clipper does not give directly.

namespace {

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

} // namespace
