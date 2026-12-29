#pragma once
#include <cmath>
#include <vector>

// A rational B-spline surface with its first and second derivatives: all that unrolling needs of a
// geometry kernel.
namespace on_core {

/// A vector in space.
struct V3 {
    double x = 0;
    double y = 0;
    double z = 0;
};

inline V3 operator+(const V3& a, const V3& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline V3 operator-(const V3& a, const V3& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline V3 operator*(const V3& a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}

inline double dot(const V3& a, const V3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline V3 cross(const V3& a, const V3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline double norm(const V3& a) {
    return std::sqrt(dot(a, a));
}

/// Position and derivatives at one parameter pair.
struct SurfacePoint {
    V3 s;
    V3 su;
    V3 sv;
    V3 suu;
    V3 suv;
    V3 svv;
};

/// A NURBS surface with its control points and knots.
struct NurbsSurface {
    int degree_u = 0;
    int degree_v = 0;
    int count_u = 0; // control points in u and in v
    int count_v = 0;
    std::vector<double> knots_u; // count + degree + 1 each, never decreasing; need not be clamped
    std::vector<double> knots_v;
    std::vector<double> points; // x, y, z, w per control point, index = i * count_v + j; x, y, z is
                                // the position itself, not multiplied by the weight w

    /// True when counts, knots and weights fit together.
    bool valid() const;

    double u0() const {
        return knots_u[degree_u];
    }

    double u1() const {
        return knots_u[count_u];
    }

    double v0() const {
        return knots_v[degree_v];
    }

    double v1() const {
        return knots_v[count_v];
    }

    /// On a knot line the derivatives are those of the side behind it, or of the side before it
    /// when asked for.
    SurfacePoint at(
        double u,
        double v,
        bool u_from_below = false,
        bool v_from_below = false
    ) const;

    /// Diagonal of the box around the control points: the size all relative tolerances refer to.
    double size() const;

    /// Parameters of the point of the surface nearest to p. Returns the distance.
    double closest(const V3& p, double& u, double& v) const;
};

/// The search for the nearest point with its grid of starting points kept: for many points on one
/// surface.
class NearestOnSurface {
public:
    explicit NearestOnSurface(const NurbsSurface& surface);

    /// The nearest point on the whole surface: returns the distance, writes u and v.
    double find(const V3& p, double& u, double& v) const;
    double from(const V3& p, double& u, double& v) const; // near the given u, v
private:
    double u_of(int i) const {
        return surface_->u0() + (surface_->u1() - surface_->u0()) * i / nu_;
    }

    double v_of(int j) const {
        return surface_->v0() + (surface_->v1() - surface_->v0()) * j / nv_;
    }

    const NurbsSurface* surface_;

    const V3& grid(int i, int j) const {
        return grid_[static_cast<size_t>(i) * (nv_ + 1) + j];
    }

    int nu_;
    int nv_;
    int first_u_;
    int last_u_;
    int first_v_;
    int last_v_;
    std::vector<V3> grid_;
};

/// The plane patch origin + u * x + v * y for u in [u0, u1], v in [v0, v1]; x and y are unit
/// vectors at a right angle.
NurbsSurface plane_patch(
    const V3& origin,
    const V3& x,
    const V3& y,
    double u0,
    double u1,
    double v0,
    double v1
);

} // namespace on_core
