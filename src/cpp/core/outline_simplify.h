#pragma once
#include <vector>

#include "ring_math.h"

namespace on_core {

/// Drops vertices from an outline without letting any vertex of the original end up outside the
/// result, so that parts nested with it cannot overlap: Douglas-Peucker by `amount`, then an
/// outward offset by the largest escape found. offset_used receives that distance. amount <= 0 only
/// cleans the outline (self-intersections, coincident and collinear vertices). The result is
/// counter-clockwise.
std::vector<double> simplify_outline(RingView outline, double amount, double& offset_used);

} // namespace on_core
