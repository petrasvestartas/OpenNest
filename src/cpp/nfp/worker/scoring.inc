// Part of NfpWorker.cpp (included there, inside namespace nest): what a position is scored by: hull
// area, edge samples, contact length with placed parts.

namespace {

/// Insert N evenly-spaced points along each polygon edge, preserving vertices.
NFP densifyPath(const NFP& path, int samplesPerEdge) {
    if (samplesPerEdge <= 0 || path.length() < 2)
        return path;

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

struct HullPt {
    double x;
    double y;
};

inline bool hullPtLess(const HullPt& a, const HullPt& b) {
    if (a.x != b.x)
        return a.x < b.x;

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
    auto Y = [&](int i) {
        if (flipY)
            return -pts[i].y;

        return pts[i].y;
    };

    for (int i = 2; i < n; ++i) {
        while (size > 1) {
            int a = out[size - 2];
            int b = out[size - 1];
            double cr =
                (pts[b].x - pts[a].x) * (Y(i) - Y(a)) - (Y(b) - Y(a)) * (pts[i].x - pts[a].x);

            if (cr <= 0)
                --size;
            else
                break;
        }

        if (size >= static_cast<int>(out.size()))
            out.resize(size + 1);

        out[size++] = i;
    }

    out.resize(size);
}

/// |convex hull area| of sortedA ∪ (sortedB + (dx,dy)). Equivalent to
/// fabs(polygonArea(*getHull(all points))) — same hull vertex sequence (D3 emits
/// upper hull right-to-left then lower hull left-to-right) and same shoelace order.
double hullAreaMergedSorted(
    const std::vector<HullPt>& A,
    const std::vector<HullPt>& B,
    double dx,
    double dy,
    std::vector<HullPt>& merged,
    std::vector<int>& upper,
    std::vector<int>& lower
) {
    merged.clear();
    merged.reserve(A.size() + B.size());
    size_t ia = 0;
    size_t ib = 0;

    while (ia < A.size() && ib < B.size()) {
        HullPt bb{B[ib].x + dx, B[ib].y + dy};

        if (hullPtLess(bb, A[ia])) {
            merged.push_back(bb);
            ++ib;
        } else {
            merged.push_back(A[ia]);
            ++ia;
        }
    }

    for (; ia < A.size(); ++ia)
        merged.push_back(A[ia]);

    for (; ib < B.size(); ++ib)
        merged.push_back({B[ib].x + dx, B[ib].y + dy});

    if (merged.size() < 3)
        return 0;

    upperHullIndexes(merged, false, upper);
    upperHullIndexes(merged, true, lower);
    bool skipLeft = lower[0] == upper[0];
    bool skipRight = lower.back() == upper.back();

    // Walk the hull sequence (no materialization) accumulating the same cyclic
    // shoelace sum as GeometryUtil::polygonArea (j = previous point).
    int lstart;

    if (skipLeft)
        lstart = 1;
    else
        lstart = 0;

    int lend = static_cast<int>(lower.size()) - (skipRight ? 1 : 0);
    int total = static_cast<int>(upper.size()) + (lend - lstart);
    auto hullAt = [&](int k) -> const HullPt& {
        int u = static_cast<int>(upper.size());

        if (k < u)
            return merged[upper[u - 1 - k]];

        return merged[lower[lstart + (k - u)]];
    };
    double area = 0;

    for (int i = 0, j = total - 1; i < total; j = i++) {
        const HullPt& pj = hullAt(j);
        const HullPt& pi = hullAt(i);
        area += (pj.x + pi.x) * (pj.y - pi.y);
    }

    return std::fabs(0.5 * area);
}

// ---- rays for the sliding compaction (Gomes & Oliveira-style) ----
// The first border of the feasible region in a direction. The other compaction reaches only its
// vertices.

/// First crossing t > eps of ray R + t*d with any edge of any region loop
/// (standard crossing test, half-open vertex rule; collinear edges pass through).
double rayFirstHit(
    const std::vector<NFP>& region,
    double Rx,
    double Ry,
    double dx,
    double dy
) {
    double tMin = std::numeric_limits<double>::infinity();

    for (const auto& loop : region) {
        const int n = loop.length();

        for (int i = 0, j = n - 1; i < n; j = i++) {
            const double ax = loop[j].x - Rx;
            const double ay = loop[j].y - Ry;
            const double bx = loop[i].x - Rx;
            const double by = loop[i].y - Ry;
            const double sa = dx * ay - dy * ax; // cross(d, a-R)
            const double sb = dx * by - dy * bx; // cross(d, b-R)

            if (!((sa < 0 && sb >= 0) || (sb < 0 && sa >= 0)))
                continue;

            const double ex = bx - ax;
            const double ey = by - ay;
            const double denom = dx * ey - dy * ex; // cross(d, b-a)

            if (denom == 0)
                continue; // collinear: slide along it

            const double t = (ax * ey - ay * ex) / denom; // cross(a-R, b-a)/denom

            if (t > 1e-7 && t < tMin)
                tMin = t;
        }
    }

    if (std::isfinite(tMin))
        return tMin;

    return 0.0;
}

/// Even-odd containment over all region loops. On-boundary (pointInPolygon
/// nullopt) counts as FEASIBLE — contact landings are valid placements.
bool regionContains(const std::vector<NFP>& region, double px, double py) {
    Point p(px, py);
    bool inside = false;

    for (const auto& loop : region) {
        auto r = GeometryUtil::pointInPolygon(p, loop);

        if (!r.has_value())
            return true; // on a boundary => feasible

        if (*r)
            inside = !inside; // even-odd across loops
    }

    return inside;
}

// ---- contact length (Burke et al. touching perimeter) ----
// How much of a part's outline lies on other parts or on the edge of the sheet. Decides between
// places of nearly equal score, where the box alone sees no difference.

/// Overlap length between segment (p1,p2) and segment (q1,q2) when collinear
/// within `tol` (perpendicular distance of both endpoints).
double segmentContact(
    const Point& p1,
    const Point& p2,
    const Point& q1,
    const Point& q2,
    double tol
) {
    const double dx = q2.x - q1.x;
    const double dy = q2.y - q1.y;
    const double len2 = dx * dx + dy * dy;

    if (len2 < tol * tol)
        return 0;

    const double invLen = 1.0 / std::sqrt(len2);
    const double d1 = std::fabs(((p1.x - q1.x) * dy - (p1.y - q1.y) * dx) * invLen);

    if (d1 > tol)
        return 0;

    const double d2 = std::fabs(((p2.x - q1.x) * dy - (p2.y - q1.y) * dx) * invLen);

    if (d2 > tol)
        return 0;

    double t1 = ((p1.x - q1.x) * dx + (p1.y - q1.y) * dy) / len2;
    double t2 = ((p2.x - q1.x) * dx + (p2.y - q1.y) * dy) / len2;

    if (t1 > t2)
        std::swap(t1, t2);

    const double o = std::min(t2, 1.0) - std::max(t1, 0.0);

    if (o > 0)
        return o * std::sqrt(len2);

    return 0;
}

/// The edges of the parts placed on one sheet, at their positions: what contactLength compares
/// a candidate with. One part is appended per placement, so the coordinates are added up once
/// per part and not once per candidate position.
struct PlacedEdges {
    struct Edge {
        Point from;
        Point to;
    };

    std::vector<Edge> edges;

    /// Part m owns edges [firstEdge[m], firstEdge[m + 1]).
    std::vector<size_t> firstEdge{0};
    std::vector<std::array<double, 4>> box; // {minx, miny, maxx, maxy} of part m

    /// Adds the edges of a placed part.
    void add(const NFP& part, double ox, double oy) {
        const int n = part.length();

        for (int j = 0, jp = n - 1; j < n; jp = j++)
            edges.push_back(
                {Point(part[jp].x + ox, part[jp].y + oy), Point(part[j].x + ox, part[j].y + oy)}
            );

        firstEdge.push_back(edges.size());
        const auto bb = GeometryUtil::getPolygonBounds(part);
        box.push_back(
            {bb.x + ox,
                bb.y + oy,
                bb.x + bb.width + ox,
                bb.y + bb.height + oy}
        );
    }
};

/// Contact length of `part` moved by (sx, sy). partBox: its box as scored; partExtent: {minx, miny,
/// maxx, maxy} from its points; both before the move. Edges whose box does not meet the part's are
/// left out first, the others keep their order.
double contactLength(
    const NFP& part,
    double sx,
    double sy,
    const PlacedEdges& scene,
    const NFP& sheet,
    double tol,
    const std::array<double, 4>& partBox,
    const std::array<double, 4>& partExtent,
    std::vector<const PlacedEdges::Edge*>& closeEdges,
    std::vector<int>& closeSheetEdges
) {
    closeEdges.clear();
    closeSheetEdges.clear();
    {
        // parts whose box is clear of the shifted part are skipped as a whole
        const double x0 = partBox[0] + sx - tol;
        const double y0 = partBox[1] + sy - tol;
        const double x1 = partBox[2] + sx + tol;
        const double y1 = partBox[3] + sy + tol;
        // an edge outside this box fails the per-edge box test below for every edge of the part
        const double ex0 = partExtent[0] + sx - tol;
        const double ey0 = partExtent[1] + sy - tol;
        const double ex1 = partExtent[2] + sx + tol;
        const double ey1 = partExtent[3] + sy + tol;

        for (size_t m = 0; m < scene.box.size(); m++) {
            const auto& b = scene.box[m];

            if (b[2] < x0 || b[0] > x1 || b[3] < y0 || b[1] > y1)
                continue;

            for (size_t e = scene.firstEdge[m]; e < scene.firstEdge[m + 1]; e++) {
                const auto& ed = scene.edges[e];

                if (std::max(ed.from.x, ed.to.x) < ex0 || std::min(ed.from.x, ed.to.x) > ex1 ||
                    std::max(ed.from.y, ed.to.y) < ey0 || std::min(ed.from.y, ed.to.y) > ey1)
                    continue;

                closeEdges.push_back(&ed);
            }
        }

        // Sheet edges had no box test: a shared length needs a point of the part within tol of
        // the edge, so twice tol is a safe margin against rounding.
        const double sx0 = ex0 - tol;
        const double sy0 = ey0 - tol;
        const double sx1 = ex1 + tol;
        const double sy1 = ey1 + tol;
        const int sn = sheet.length();

        for (int j = 0, jp = sn - 1; j < sn; jp = j++) {
            if (std::max(sheet[jp].x, sheet[j].x) < sx0 ||
                std::min(sheet[jp].x, sheet[j].x) > sx1 ||
                std::max(sheet[jp].y, sheet[j].y) < sy0 || std::min(sheet[jp].y, sheet[j].y) > sy1)
                continue;

            closeSheetEdges.push_back(j);
        }
    }

    if (closeEdges.empty() && closeSheetEdges.empty())
        return 0;

    double contact = 0;
    const int pn = part.length();
    const int sn = sheet.length();

    for (int i = 0, ip = pn - 1; i < pn; ip = i++) {
        Point a1(part[ip].x + sx, part[ip].y + sy);
        Point a2(part[i].x + sx, part[i].y + sy);
        const double aMinX = std::min(a1.x, a2.x) - tol;
        const double aMaxX = std::max(a1.x, a2.x) + tol;
        const double aMinY = std::min(a1.y, a2.y) - tol;
        const double aMaxY = std::max(a1.y, a2.y) + tol;

        for (const PlacedEdges::Edge* ed : closeEdges) {
            const Point& b1 = ed->from;
            const Point& b2 = ed->to;

            if (std::max(b1.x, b2.x) < aMinX || std::min(b1.x, b2.x) > aMaxX ||
                std::max(b1.y, b2.y) < aMinY || std::min(b1.y, b2.y) > aMaxY)
                continue;

            contact += segmentContact(
                a1,
                a2,
                b1,
                b2,
                tol
            );
        }

        for (int j : closeSheetEdges) {
            contact += segmentContact(
                a1,
                a2,
                sheet[j == 0 ? sn - 1 : j - 1],
                sheet[j],
                tol
            );
        }
    }

    return contact;
}

} // namespace
