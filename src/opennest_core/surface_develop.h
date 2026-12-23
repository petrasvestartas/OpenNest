#pragma once
#include <array>
#include <vector>

#include "nurbs_surface.h"

// Laying a curved surface flat without stretching it.
//
// A surface can be unrolled exactly when its Gaussian curvature K is zero everywhere: it is then a plane, a cylinder, a
// cone or the tangent surface of a curve, and through every point runs a straight line of the surface, the ruling.
//
// The flat picture is found with a moving frame. e1 = Su / |Su| and e2 = n x e1 are unit vectors in the tangent plane.
// In the flat pattern the frame appears turned by an angle theta. A flattening keeps all lengths in the surface, so the
// frame turns in the plane exactly as it turns inside the surface:
//
//     d(theta) = <d e1, e2>                       (needs the second derivatives of S)
//     d(flat)  = R(theta) * (<dS, e1>, <dS, e2>)
//
// The first form is closed (its integral does not depend on the way) exactly when K = 0. Both are integrated along a
// straight line in the parameter plane by Gauss collocation, which never evaluates the end points; so the tip of a cone,
// where an edge of the surface is one point, needs no special case. Planes, cylinders, cones and tangent surfaces are
// one case, and the rulings need not follow the parameter lines. Along the path the length is kept by construction; if
// K is not zero the result depends on the path, and that difference is what the caller reports as the error.
//
// A face may be folded along a knot line (a polyline pulled straight is such a surface). The line itself keeps its
// direction in the flat pattern, so theta jumps there by the change of the angle between the frame and the line.
//
// The surface moved by a distance d along its normal has the same normal and the same frame, hence the same theta;
// only dS becomes dS + d * dn. The middle surface of a plate comes from the same integration.
namespace on_core {

// How a surface bends at a point.
struct Bending {
    double gauss = 0;                           // K = (LN - M^2) / (EG - F^2)
    double large = 0, small = 0;                // principal curvatures, by absolute value; small is 0 on a developable surface
    double area = 0;                            // |Su x Sv|
};
Bending bending_at(const SurfacePoint& q);

// Direction (du, dv) of the ruling at a point: the direction in which the normal does not turn, II(d, .) = 0.
// False where the surface is flat (every direction is one) or the parametrisation breaks down.
bool ruling_at(const SurfacePoint& q, double size, double& du, double& dv);

struct Flat {
    double theta = 0, x = 0, y = 0;             // turn of the frame and place in the flat pattern
};

class FlatMap {
public:
    // offset: distance along the normal Su x Sv of the surface that is laid flat. tolerance: error allowed per path.
    FlatMap(const NurbsSurface& surface, double offset, double tolerance);

    // Carries `state` from (u0, v0) along the straight parameter line to (u1, v1). False when the integration does not
    // settle: a kink or a singular point on the way.
    bool advance(double u0, double v0, double u1, double v1, Flat& state) const;

    // The flat direction of the parameter direction (du, dv) at a point whose state is known. Not normalised.
    std::array<double, 2> direction(double u, double v, const Flat& state, double du, double dv) const;

    // The point of the offset surface.
    V3 point(double u, double v) const;

    // Length in space of the straight parameter line between two points, on the offset surface.
    double length(double u0, double v0, double u1, double v1) const;

private:
    struct Rate;
    struct Path;
    Rate rate(const Path& path, double t) const;
    Flat step(const Path& path, double t, double h, Flat state, bool& ok) const;
    bool refine(const Path& path, double t0, double t1, const Flat& start, const Flat& coarse, int depth, Flat& out) const;
    struct Crossing;
    std::vector<Crossing> knot_crossings(const Path& path) const;
    double turn_at_knot(const Path& path, const Crossing& crossing) const;

    const NurbsSurface& surface_;
    double offset_, tolerance_, size_;
};

// Numbers over the trimmed region of a face. Loops in (u, v): outer first, then holes, closed implicitly.
struct RegionMeasure {
    double area = 0;                            // of the offset surface
    double total_curvature = 0;                 // integral of |K| over the region: an angle in radians
    double ruling_bend = 0;                     // largest |small principal curvature| * size: turn along a ruling across the face
};
using ParameterLoop = std::vector<std::array<double, 2>>;
RegionMeasure measure_region(const NurbsSurface& surface, const std::vector<ParameterLoop>& loops, double offset);

} // namespace on_core
