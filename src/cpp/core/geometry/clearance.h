#pragma once
#include <vector>

#include "ring_math.h"

namespace on_core {

// How far a clearance outline may lie outside the exact offset, as a share of the offset.
constexpr double CLEARANCE_SHARE = 0.02;

/// The outline that keeps `distance` around a part, outward, or inward for a hole. It is nowhere
/// closer than `distance` and nowhere further than `distance` + `excess` (0 or less:
/// CLEARANCE_SHARE of the distance). Empty when nothing of the ring is left.
std::vector<double> clearance_ring(
    RingView ring,
    double distance,
    bool shrink,
    double excess = 0.0
);

/// Fewer vertices for an outline that must not get smaller (a hole: not larger): no point of the
/// result lies on the wrong side of the ring, and none further than `allowance` from it. Same
/// winding.
std::vector<double> reduce_ring(RingView ring, double allowance, bool hole);

/// The NFP engine has tolerances meant for millimetres. Sheets below 100 units, drawn in metres or
/// inches, are nested this many times larger. sheet_xy: every sheet in its own corner, so that the
/// largest number is the largest side.
double nfp_enlargement(const std::vector<double>& sheet_xy);

} // namespace on_core
