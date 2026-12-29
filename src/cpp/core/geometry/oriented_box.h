#pragma once
#include <array>

namespace on_core {

using Vec3 = std::array<double, 3>;

/// A plane with its two directions and normal.
struct Plane3 {
    Vec3 origin;
    Vec3 x;
    Vec3 y;
    Vec3 z;
};

/// Smallest oriented box around n points (interleaved x,y,z). Points that lie on `plane` get the
/// minimum-area rectangle in it; anything else gets the least volume over boxes flush with a hull
/// face. plane_ok says whether the caller could fit the plane; without it the result is measured in
/// `plane` too. Corner i takes the far side on axis k when bit k of i is set.
std::array<Vec3, 8> oriented_box(
    int n,
    const double* xyz,
    const Plane3& plane,
    bool plane_ok
);

} // namespace on_core
