#pragma once
#include <vector>

#include "ring_math.h"

namespace on_core {

// How far a clearance outline may lie outside the exact offset, as a share of the offset.
constexpr double CLEARANCE_SHARE = 0.02;

/// The outline the solvers use for a part that keeps `distance` around it: outward, or inward
/// (shrink) for a hole. No point of it is closer to the ring than `distance`, and none further than
/// `distance` + `excess` (0 or less: CLEARANCE_SHARE of the distance). "No closer" holds up to a
/// millionth of the distance, without which parts that fill a sheet exactly would not fit. Rounded
/// corners become a few edges that touch the arc from outside, and runs of short edges become fewer
/// ones; straight edges stay at `distance`. Returns the largest loop in the winding of the input,
/// or nothing when the ring is consumed.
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
