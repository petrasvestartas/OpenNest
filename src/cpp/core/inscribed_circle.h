#pragma once
#include <vector>

namespace on_core {

/// A circle in the plane.
struct Circle2 {
    double x;
    double y;
    double r;
};

/// Pole of inaccessibility: the point inside the first ring, outside the others, furthest from all
/// of them. Rings are interleaved x,y without a closing duplicate. Stops when no better point can
/// improve the radius by more than `precision`. False when the first ring has no width.
bool pole_of_inaccessibility(
    const std::vector<std::vector<double>>& rings, double precision, Circle2& out
);

/// Largest circle in a set of closed outlines (interleaved x,y,z, first point repeated at the end).
/// The outline with the largest bounding box is the container, the rest are holes.
bool inscribed_circle(const std::vector<std::vector<double>>& outlines, double scale, Circle2& out);

} // namespace on_core
