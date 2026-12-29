// How much a part shares with the layout, and hulls of layouts.
#pragma once
#include <array>
#include <memory>
#include <vector>

#include "NfpWorker.h"

namespace nest {

struct RotationCandidate {
    std::shared_ptr<NFP> rotatedPart;
    std::vector<std::shared_ptr<NFP>> sheetNfp;
};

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

/// Insert N evenly-spaced points along each polygon edge, preserving vertices.
NFP densifyPath(const NFP& path, int samplesPerEdge);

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
);

/// First crossing t > eps of ray R + t*d with any edge of any region loop
/// (standard crossing test, half-open vertex rule; collinear edges pass through).
double rayFirstHit(
    const std::vector<NFP>& region,
    double Rx,
    double Ry,
    double dx,
    double dy
);

/// Even-odd containment over all region loops. On-boundary (pointInPolygon
/// nullopt) counts as FEASIBLE — contact landings are valid placements.
bool regionContains(const std::vector<NFP>& region, double px, double py);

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
);

} // namespace nest
