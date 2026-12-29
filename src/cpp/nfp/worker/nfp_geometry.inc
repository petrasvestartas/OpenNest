// Part of NfpWorker.cpp (included there, inside namespace nest): geometry behind the no-fit and
// inner-fit polygons that Clipper does not give directly.

namespace {

/// Find a strictly interior point of a loop (area-weighted centroid, falling back
/// to points between edge midpoints and the centroid). Returns false if none found.
bool interiorPointOf(const Clipper2Lib::Path64& loop, Clipper2Lib::Point64& out) {
    if (loop.size() < 3)
        return false;

    double cx = 0;
    double cy = 0;
    double a2 = 0;

    for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
        double cr =
            static_cast<double>(loop[j].x) * loop[i].y - static_cast<double>(loop[i].x) * loop[j].y;
        a2 += cr;
        cx += (static_cast<double>(loop[j].x) + loop[i].x) * cr;
        cy += (static_cast<double>(loop[j].y) + loop[i].y) * cr;
    }

    if (a2 != 0) {
        Clipper2Lib::Point64 c(
            static_cast<int64_t>(cx / (3.0 * a2)), static_cast<int64_t>(cy / (3.0 * a2))
        );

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
bool isGenuineNfpHole(
    const Clipper2Lib::Path64& Ac, const Clipper2Lib::Path64& negBc,
    const Clipper2Lib::Point64& refPt
) {
    Clipper2Lib::Path64 bAt;
    bAt.reserve(negBc.size());

    // original B vertex = -negB; B placed with its reference (origin) at refPt
    for (auto& p : negBc)
        bAt.emplace_back(refPt.x - p.x, refPt.y - p.y);

    Clipper2Lib::Paths64 inter = Clipper2Lib::Intersect(
        Clipper2Lib::Paths64{Ac}, Clipper2Lib::Paths64{bAt}, Clipper2Lib::FillRule::NonZero
    );
    double interArea = 0;

    for (auto& p : inter)
        interArea += std::fabs(Clipper2Lib::Area(p));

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
Clipper2Lib::Paths64 minkowskiNfpLoops(
    const Clipper2Lib::Path64& Ac, const Clipper2Lib::Path64& negBc
) {
    Clipper2Lib::Paths64 sum; // from few edges; below, one quad per pair of edges

    if (NfpWorker::SweepFill && NfpWorker::ConvolutionNfp &&
        clipfast::minkowskiFilled(Ac, negBc, sum))
        return sum;

    Clipper2Lib::Paths64 sweep = Clipper2Lib::MinkowskiSum(Ac, negBc, true);

    if (Ac.size() < 3 || negBc.size() < 3 || !NfpWorker::SweepFill)
        return sweep;

    Clipper2Lib::Path64 fillA;
    Clipper2Lib::Path64 fillB;
    fillA.reserve(Ac.size());
    fillB.reserve(negBc.size());

    for (auto& p : Ac)
        fillA.emplace_back(p.x + negBc[0].x, p.y + negBc[0].y);

    for (auto& p : negBc)
        fillB.emplace_back(p.x + Ac[0].x, p.y + Ac[0].y);

    if (Clipper2Lib::Area(fillA) < 0)
        std::reverse(fillA.begin(), fillA.end());

    if (Clipper2Lib::Area(fillB) < 0)
        std::reverse(fillB.begin(), fillB.end());

    Clipper2Lib::Clipper64 c;
    c.AddSubject(sweep);
    c.AddSubject(Clipper2Lib::Paths64{fillA, fillB});
    Clipper2Lib::Paths64 out;

    if (!c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, out))
        return sweep;

    return out;
}

/// Inner fit of B in a CONVEX outline C, both scaled: a position is valid when it lies inside every
/// edge of C moved inwards by the reach of B, so the result is an intersection of half-planes.
/// `negB` is B[0] - B. Returns false when C is not convex; otherwise `fit` holds one
/// counter-clockwise loop or nothing.
/// With `slack` > 0 (NestConfig::exactFit) a part that fits is given the region widened by `slack`
/// on every side, so a region of zero width (the part is exactly as wide as the sheet) and
/// positions on its very edge keep an area through the integer steps that follow; snapOntoSheet
/// then brings the chosen position back onto the sheet.
bool convexInnerFit(
    Clipper2Lib::Path64 C,
    const Clipper2Lib::Path64& negB,
    Clipper2Lib::Paths64& fit,
    double slack = 0
) {
    struct P {
        double x;
        double y;
    };

    C.erase(std::unique(C.begin(), C.end()), C.end());

    while (C.size() > 1 && C.front() == C.back())
        C.pop_back();

    const size_t n = C.size();

    if (n < 3)
        return false;

    if (Clipper2Lib::Area(C) < 0)
        std::reverse(C.begin(), C.end());

    double turned = 0;

    for (size_t i = 0; i < n; i++) {
        const auto& a = C[i];
        const auto& b = C[(i + 1) % n];
        const auto& c = C[(i + 2) % n];
        const double ux = double(b.x - a.x);
        const double uy = double(b.y - a.y);
        const double vx = double(c.x - b.x);
        const double vy = double(c.y - b.y);
        const double cross = ux * vy - uy * vx;
        const double dot = ux * vx + uy * vy;

        if (cross < 0 || (cross == 0 && dot < 0))
            return false;

        turned += std::atan2(cross, dot);
    }

    if (turned > 3 * PI)
        return false; // winds round more than once

    const double ox = double(C[0].x);
    const double oy = double(C[0].y); // small numbers for the products
    double x0 = 0;
    double y0 = 0;
    double x1 = 0;
    double y1 = 0;
    double nx0 = 0;
    double ny0 = 0;
    double nx1 = 0;
    double ny1 = 0;

    for (auto& p : C) {
        x0 = std::min(x0, p.x - ox);
        x1 = std::max(x1, p.x - ox);
        y0 = std::min(y0, p.y - oy);
        y1 = std::max(y1, p.y - oy);
    }

    for (auto& p : negB) {
        nx0 = std::min(nx0, double(p.x));
        nx1 = std::max(nx1, double(p.x));
        ny0 = std::min(ny0, double(p.y));
        ny1 = std::max(ny1, double(p.y));
    }

    std::vector<P> region;
    std::vector<P> next;
    auto cut = [&](double wider) {
        region = {{x0 + nx0 - wider, y0 + ny0 - wider}, {x1 + nx1 + wider, y0 + ny0 - wider},
            {x1 + nx1 + wider, y1 + ny1 + wider}, {x0 + nx0 - wider, y1 + ny1 + wider}};

        for (size_t i = 0; i < n && !region.empty(); i++) {
            const auto& a = C[i];
            const auto& b = C[(i + 1) % n];
            const double ux = double(b.x - a.x);
            const double uy = double(b.y - a.y);
            double reach = -std::numeric_limits<double>::infinity();

            for (auto& p : negB)
                reach = std::max(reach, ux * p.y - uy * p.x);

            const double limit =
                ux * (a.y - oy) - uy * (a.x - ox) + reach - wider * std::hypot(ux, uy);
            next.clear();

            for (size_t k = 0; k < region.size(); k++) {
                const P p = region[k];
                const P q = region[(k + 1) % region.size()];
                const double dp = ux * p.y - uy * p.x - limit;
                const double dq = ux * q.y - uy * q.x - limit;

                if (dp >= 0)
                    next.push_back(p);

                if ((dp > 0 && dq < 0) || (dp < 0 && dq > 0)) {
                    const double t = dp / (dp - dq);
                    next.push_back({p.x + t * (q.x - p.x), p.y + t * (q.y - p.y)});
                }
            }

            region.swap(next);
        }
    };
    cut(slack > 0 ? 0.5 : 0); // half a step: what the rounding of the input can hide

    if (slack > 0 && !region.empty())
        cut(std::max(slack, 1.0));

    Clipper2Lib::Path64 loop;
    loop.reserve(region.size());

    for (auto& p : region) {
        const Clipper2Lib::Point64 q(std::llround(p.x + ox), std::llround(p.y + oy));

        if (loop.empty() || !(loop.back() == q))
            loop.push_back(q);
    }

    while (loop.size() > 1 && loop.front() == loop.back())
        loop.pop_back();

    fit.clear();

    if (loop.size() >= 3 && Clipper2Lib::Area(loop) > 0)
        fit.push_back(std::move(loop));

    return true;
}

/// The positions at which B crosses the outline C, both scaled; `negB` is B[0] - B. Each convex
/// piece of B is swept along each edge of C as one polygon. Sweeping the outlines takes |C| x |B|
/// quads that overlap each other along a long edge, which is slow for parts with many vertices; it
/// stays for a B that has no decomposition.
Clipper2Lib::Paths64 edgeSweep(
    const Clipper2Lib::Path64& C, const NFP& B, const Clipper2Lib::Path64& negB
) {
    std::vector<std::vector<int>> pieces;

    if (!convexdecomp::decompose(B.Points, pieces))
        return Clipper2Lib::MinkowskiSum(C, negB, true);

    Clipper2Lib::Paths64 hulls;
    Clipper2Lib::Paths64 sweep;

    for (auto& piece : pieces) {
        Clipper2Lib::Path64 h;
        h.reserve(piece.size());

        for (int i : piece)
            h.push_back(negB[i]);

        h = convexdecomp::hull(std::move(h));

        if (h.size() >= 3)
            hulls.push_back(std::move(h));
    }

    sweep.reserve(C.size() * hulls.size());

    for (size_t i = 0; i < C.size(); i++) {
        const auto& a = C[i];
        const auto& b = C[(i + 1) % C.size()];

        if (a == b)
            continue;

        for (auto& h : hulls)
            sweep.push_back(convexdecomp::minkowskiConvex({a, b}, h));
    }

    return sweep;
}

/// The outline C, scaled, with every edge moved outwards by `distance`, so that a part that fits
/// without play keeps a region with an area (NestConfig::exactFit).
Clipper2Lib::Path64 grownOutline(Clipper2Lib::Path64 C, double distance) {
    if (Clipper2Lib::Area(C) < 0)
        std::reverse(C.begin(), C.end());

    const Clipper2Lib::Paths64 grown = Clipper2Lib::InflatePaths(
        {C},
        distance,
        Clipper2Lib::JoinType::Miter,
        Clipper2Lib::EndType::Polygon
    );

    if (grown.size() == 1)
        return grown[0];

    return C;
}

/// Inner-fit loops of B in the simple outline C: the positions of B's reference vertex B[0]
/// for which B lies inside C. B + t is inside C exactly when one vertex of it is (t in C - b0)
/// and the two OUTLINES do not cross, and the translations at which they cross are the boundary
/// sweep of C with -B. So, in reference-point coordinates, IFP = C minus (sweep + B[0]).
/// One Clipper sweep and one difference.
std::vector<std::shared_ptr<NFP>> clipperInnerFit(const NFP& C, const NFP& B, double slack = 0) {
    const double scale = 10000000;
    std::vector<std::shared_ptr<NFP>> out;

    if (C.length() < 3 || B.length() < 3)
        return out;

    Clipper2Lib::Path64 Cc = ClipperUtil::ScaleUpPaths(C, scale);
    Clipper2Lib::Path64 negB;
    negB.reserve(B.length());
    const int64_t b0x = std::llround(B[0].x * scale);
    const int64_t b0y = std::llround(B[0].y * scale);

    // -B moved by +B[0]: the sweep then is in reference-point coordinates directly
    for (int i = 0; i < B.length(); i++)
        negB.emplace_back(b0x - std::llround(B[i].x * scale), b0y - std::llround(B[i].y * scale));

    Clipper2Lib::Paths64 fit;

    if (!convexInnerFit(
            Cc,
            negB,
            fit,
            slack * scale
        )) {
        // Two steps: rounding two slanted outlines can take one of them away.
        if (slack > 0)
            Cc = grownOutline(std::move(Cc), 2 * std::max(slack * scale, 1.0));

        if (!clipfast::minkowskiInside(Cc, negB, fit)) {
            const Clipper2Lib::Paths64 sweep = edgeSweep(Cc, B, negB);
            Clipper2Lib::Clipper64 c;
            c.AddSubject(Clipper2Lib::Paths64{Cc});
            c.AddClip(sweep);

            if (!c.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, fit))
                return out;
        }
    }

    for (auto& loop : fit) {
        if (loop.size() < 3)
            continue;

        auto n = std::make_shared<NFP>();
        n->Points.reserve(loop.size());

        for (auto& pt : loop)
            n->AddPoint(Point(pt.x / scale, pt.y / scale));

        out.push_back(n);
    }

    return out;
}

/// How far, and in which direction, `ring` has to move so that its deepest corner comes back over
/// the edges of `edges`. `side`: 1 when the ring has to stay on the inner side of the edges, -1
/// outside. Corners further off than `most` are not meant.
struct Way {
    double x = 0;
    double y = 0;
    double length = 0;
};

/// The shortest way for a point back to the allowed side of the edges.
Way wayBack(
    const NFP& ring,
    double x,
    double y,
    const NFP& edges,
    double side,
    double most
) {
    Way way;
    const int n = edges.length();
    const double turn = side * (GeometryUtil::polygonArea(edges) < 0
                                       ? 1.0
                                       : -1.0); // polygonArea: negative when anticlockwise

    for (int i = 0; i < n; i++) {
        const auto& z = edges[(i + n - 1) % n];
        const auto& a = edges[i];
        const auto& b = edges[(i + 1) % n];
        const auto& c = edges[(i + 2) % n];
        const double ux = b.x - a.x;
        const double uy = b.y - a.y;
        const double len = std::hypot(ux, uy);

        if (!(len > 0))
            continue;

        // Past a corner the line of the edge is a border only where the outline turns to the
        // allowed side.
        double before;

        if (turn * ((a.x - z.x) * uy - (a.y - z.y) * ux) > 0)
            before = most;
        else
            before = 0.0;

        double after;

        if (turn * (ux * (c.y - b.y) - uy * (c.x - b.x)) > 0)
            after = most;
        else
            after = 0.0;

        for (int k = 0; k < ring.length(); k++) {
            const double px = ring[k].x + x - a.x;
            const double py = ring[k].y + y - a.y;
            const double along = (px * ux + py * uy) / len;
            const double out = -turn * (ux * py - uy * px) / len;

            if (out > way.length && out < most && along > -before && along < len + after)
                way = {-turn * uy / len * out, turn * ux / len * out, out};
        }
    }

    return way;
}

/// NestConfig::exactFit: the position (px, py) of `part`, taken from a sheet region widened by
/// `slack`, is moved
/// back so that the part lies on `sheet`: its corners inside the edges of the sheet and outside its
/// holes, the inner corners of the
/// sheet and the corners of its holes outside the part. The move is at most a few times `slack`; a
/// position that would need more is left alone.
void snapOntoSheet(
    const NFP& sheet,
    const NFP& part,
    double& px,
    double& py,
    double slack
) {
    const int n = sheet.length();
    const int m = part.length();

    if (n < 3 || m < 1 || !(slack > 0))
        return;

    double area = 0;
    double size = 0;

    for (int i = 0; i < n; i++) {
        const auto& a = sheet[i];
        const auto& b = sheet[(i + 1) % n];
        area += a.x * b.y - b.x * a.y;
        size = std::max(size, std::hypot(b.x - a.x, b.y - a.y));
    }

    double way;

    if (area < 0)
        way = -1.0;
    else
        way = 1.0;

    bool convex = sheet.children.empty();

    for (int i = 0; i < n && convex; i++) {
        const auto& a = sheet[i];
        const auto& b = sheet[(i + 1) % n];
        const auto& c = sheet[(i + 2) % n];
        convex =
            way * ((b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x)) >= -1e-12 * size * size;
    }

    double x = px;
    double y = py;

    for (int round = 0; round < 6; round++) {
        double worst = 0;

        if (!convex) {
            const Way in = wayBack(
                part,
                x,
                y,
                sheet,
                1,
                8 * slack
            );
            x += in.x;
            y += in.y;
            const Way off = wayBack(
                sheet,
                -x,
                -y,
                part,
                -1,
                8 * slack
            );
            x -= off.x;
            y -= off.y;
            worst = std::max(in.length, off.length);

            for (const auto& hole : sheet.children) {
                const Way out = wayBack(
                    part,
                    x,
                    y,
                    *hole,
                    -1,
                    8 * slack
                );
                x += out.x;
                y += out.y;
                const Way beside = wayBack(
                    *hole,
                    -x,
                    -y,
                    part,
                    -1,
                    8 * slack
                );
                x -= beside.x;
                y -= beside.y;
                worst = std::max({worst, out.length, beside.length});
            }
        } else
            for (int i = 0; i < n; i++) {
                const auto& a = sheet[i];
                const auto& b = sheet[(i + 1) % n];
                const double len = std::hypot(b.x - a.x, b.y - a.y);

                if (!(len > 0))
                    continue;

                const double nx = -way * (b.y - a.y) / len;
                const double ny = way * (b.x - a.x) / len; // into the sheet
                double depth = std::numeric_limits<double>::infinity();

                for (int k = 0; k < m; k++)
                    depth =
                        std::min(depth, nx * (part[k].x + x - a.x) + ny * (part[k].y + y - a.y));

                if (depth < 0) {
                    x -= depth * nx;
                    y -= depth * ny;
                    worst = std::max(worst, -depth);
                }
            }

        if (worst <= 1e-13 * size)
            break;
    }

    if (std::hypot(x - px, y - py) <= (convex ? 4 : 8) * slack) {
        px = x;
        py = y;
    }
}

} // namespace
