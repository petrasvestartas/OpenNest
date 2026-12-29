#pragma once
#include <array>
#include <vector>

#include "nurbs_surface.h"

// Laying a curved surface flat without stretching it.
//
// That is possible exactly when its Gaussian curvature K is zero everywhere: a plane, a cylinder, a
// cone, or the tangent surface of a curve.
//
// A frame moves over the surface: e1 = Su / |Su| and e2 = n x e1, unit vectors in the tangent
// plane. In the flat pattern it is turned by the angle theta, and lengths stay the same:
//
//     d(theta) = <d e1, e2>                       (needs the second derivatives of S)
//     d(flat)  = R(theta) * (<dS, e1>, <dS, e2>)
//
// Both are integrated along a straight line in the parameter plane by Gauss collocation, which
// never evaluates the ends, so the tip of a cone needs no special case. When K is not zero the
// result depends on the way; that difference is reported as the error.
//
// A face may be folded along a knot line. The line keeps its direction in the flat pattern, so
// theta jumps there by the change of the angle between frame and line.
namespace on_core {

/// How a surface bends at a point.
struct Bending {
    double gauss = 0; // K = (LN - M^2) / (EG - F^2)
    /// Principal curvatures, by absolute value; small is 0 on a developable surface.
    double large = 0;
    double small = 0;
    double area = 0; // |Su x Sv|
};

/// How the surface bends at a point.
Bending bending_at(const SurfacePoint& q);

/// Direction (du, dv) of the ruling at a point: the direction in which the normal does not turn,
/// II(d, .) = 0. False where the surface is flat (every direction is one) or the parametrisation
/// breaks down.
bool ruling_at(
    const SurfacePoint& q,
    double size,
    double& du,
    double& dv
);

/// A place in the flat pattern, with the turn of the frame.
struct Flat {
    double theta = 0; // turn of the frame and place in the flat pattern
    double x = 0;
    double y = 0;
};

/// Finds the place of surface points in the flat pattern by following a path.
class FlatMap {
public:
    /// tolerance: error allowed per path. min_sine: a path ends as failed where the sine of the
    /// angle between Su and Sv falls below it. Along a line on which they are parallel (the edge of
    /// regression of a tangent surface) the normal is not known well enough to follow that line; a
    /// path that only ends there does not need it.
    FlatMap(const NurbsSurface& surface, double tolerance, double min_sine = 0.0);

    /// Carries `state` from (u0, v0) along the straight parameter line to (u1, v1). False when the
    /// integration does not settle: a kink or a singular point on the way.
    bool advance(
        double u0,
        double v0,
        double u1,
        double v1,
        Flat& state
    ) const;

    /// The flat direction of the parameter direction (du, dv) at a point whose state is known. Not
    /// normalised.
    std::array<double, 2> direction(
        double u,
        double v,
        const Flat& state,
        double du,
        double dv
    ) const;

    /// Length in space of the straight parameter line between two points.
    double length(
        double u0,
        double v0,
        double u1,
        double v1
    ) const;

private:
    struct Rate;
    struct Path;

    /// How fast the frame turns and moves at t of the path.
    Rate rate(const Path& path, double t) const;
    Flat step(
        const Path& path,
        double t,
        double h,
        Flat state,
        bool& ok
    ) const;
    bool refine(
        const Path& path,
        double t0,
        double t1,
        const Flat& start,
        const Flat& coarse,
        int depth,
        Flat& out
    ) const;
    struct Crossing;

    /// Where the path crosses the knots of the surface.
    std::vector<Crossing> knot_crossings(const Path& path) const;
    double turn_at_knot(const Path& path, const Crossing& crossing) const;

    const NurbsSurface& surface_;
    double tolerance_;
    double min_sine_;
    double size_;
};

/// Numbers over the trimmed region of a face. Loops in (u, v): outer first, then holes, closed
/// implicitly.
struct RegionMeasure {
    double area = 0;            // of the region in space
    double total_curvature = 0; // integral of |K| over the region: an angle in radians
    /// Largest |small principal curvature| * size: turn along a ruling across the face.
    double ruling_bend = 0;
};

using ParameterLoop = std::vector<std::array<double, 2>>;

/// Area and curvature of the region inside the loops.
RegionMeasure measure_region(const NurbsSurface& surface, const std::vector<ParameterLoop>& loops);

} // namespace on_core
