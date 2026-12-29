// Tools for no-fit polygons: genuine holes, the region in which a part fits its sheet.
#pragma once
#include <memory>
#include <vector>

#include "NfpWorker.h"

namespace nest {

/// Find a strictly interior point of a loop (area-weighted centroid, falling back
/// to points between edge midpoints and the centroid). Returns false if none found.
bool interiorPointOf(const Clipper2Lib::Path64& loop, Clipper2Lib::Point64& out);

/// True when an inner loop of the Minkowski sum is a pocket where B fits, not a place deep inside
/// A. Tested with B at refPt, a point in the loop. negBc: B mirrored through its origin.
bool isGenuineNfpHole(
    const Clipper2Lib::Path64& Ac, const Clipper2Lib::Path64& negBc,
    const Clipper2Lib::Point64& refPt
);

/// The Minkowski sum of A and -B, both filled; loops with negative area are pockets where B fits.
/// Clipper2 sums the outlines only, so the places where one part lies wholly inside the other are
/// added.
Clipper2Lib::Paths64 minkowskiNfpLoops(
    const Clipper2Lib::Path64& Ac, const Clipper2Lib::Path64& negBc
);

/// Inner-fit loops of B in the simple outline C: the positions of B's reference vertex B[0]
/// for which B lies inside C. B + t is inside C exactly when one vertex of it is (t in C - b0)
/// and the two OUTLINES do not cross, and the translations at which they cross are the boundary
/// sweep of C with -B. So, in reference-point coordinates, IFP = C minus (sweep + B[0]).
/// One Clipper sweep and one difference.
std::vector<std::shared_ptr<NFP>> clipperInnerFit(const NFP& C, const NFP& B, double slack = 0);

/// Moves a part back so that it lies exactly on the sheet, after convexInnerFit with `slack`. A
/// place that needs more than a few times `slack` is left alone.
void snapOntoSheet(
    const NFP& sheet,
    const NFP& part,
    double& px,
    double& py,
    double slack
);

} // namespace nest
