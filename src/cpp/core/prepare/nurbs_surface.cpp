#include "nurbs_surface.h"

#include <algorithm>
#include <array>
#include <limits>

namespace on_core {
namespace {

// ---- basis functions ----------------------------------------------------------------------------

/// The knot span that holds t: the last one that is not empty for t at or behind the end of the
/// domain. On a knot it is the span behind it, or the one before it when `from_below` is set: the
/// two differ where the surface has a kink.
int find_span(
    const std::vector<double>& knots,
    int degree,
    int count,
    double t,
    bool from_below
) {
    const auto first = knots.begin() + degree;
    const auto last = knots.begin() + count;
    int span =
        static_cast<int>(
            (from_below ? std::lower_bound(first, last, t) : std::upper_bound(first, last, t)) -
            knots.begin()
        ) -
        1;
    span = std::clamp(span, degree, count - 1);

    while (span > degree && knots[span] >= knots[span + 1])
        span--;

    return span;
}

/// Values of the basis functions of one span. Up to degree 11, the most Rhino makes, without asking
/// for memory.
class Row {
public:
    void reset(int count) {
        count_ = count;

        if (count > FEW)
            many_.assign(count, 0.0);
        else
            std::fill(few_, few_ + count, 0.0);
    }

    int size() const {
        return count_;
    }

    double& operator[](int i) {
        if (count_ > FEW)
            return many_[i];

        return few_[i];
    }

    double operator[](int i) const {
        if (count_ > FEW)
            return many_[i];

        return few_[i];
    }

private:
    static constexpr int FEW = 12;
    int count_ = 0;
    double few_[FEW];
    std::vector<double> many_;
};

/// The degree + 1 functions of `degree` that are not zero in the span (Cox - de Boor); out[r]
/// belongs to control point span - degree + r.
void basis(
    const std::vector<double>& knots,
    int span,
    int degree,
    double t,
    Row& out
) {
    out.reset(degree + 1);
    Row left;
    Row right;
    left.reset(degree + 1);
    right.reset(degree + 1);
    out[0] = 1.0;

    for (int j = 1; j <= degree; j++) {
        left[j] = t - knots[span + 1 - j];
        right[j] = knots[span + j] - t;
        double saved = 0.0;

        for (int r = 0; r < j; r++) {
            const double part = out[r] / (right[r + 1] + left[j - r]);
            out[r] = saved + right[r + 1] * part;
            saved = left[j - r] * part;
        }

        out[j] = saved;
    }
}

/// Value, first and second derivative of the functions of one direction.
struct Basis {
    int first = 0; // control point of entry 0
    Row d[3];
};

/// A lower degree function by the index of its control point, 0 outside the span.
double lower(const Row& values, int first, int index) {
    const int r = index - first;

    if (r >= 0 && r < values.size())
        return values[r];

    return 0.0;
}

/// value / (knots[to] - knots[from]), 0 over an empty knot interval: the two terms of the
/// derivative rule N'(i, p) = p * (N(i, p-1) / (k[i+p] - k[i]) - N(i+1, p-1) / (k[i+p+1] -
/// k[i+1])).
double over(
    double value,
    const std::vector<double>& knots,
    int from,
    int to
) {
    const double width = knots[to] - knots[from];

    if (width > 0)
        return value / width;

    return 0.0;
}

/// The basis functions at t and their first two derivatives.
Basis basis_with_derivatives(
    const std::vector<double>& knots,
    int degree,
    int count,
    double t,
    bool from_below
) {
    const int span = find_span(
        knots,
        degree,
        count,
        t,
        from_below
    );
    Basis b;
    b.first = span - degree;
    basis(
        knots,
        span,
        degree,
        t,
        b.d[0]
    );
    b.d[1].reset(degree + 1);
    b.d[2].reset(degree + 1);
    Row one;
    Row two; // the functions one and two degrees lower
    basis(
        knots,
        span,
        degree - 1,
        t,
        one
    );
    const int first_one = span - degree + 1;
    const int first_two = span - degree + 2;

    if (degree >= 2)
        basis(
            knots,
            span,
            degree - 2,
            t,
            two
        );

    // first derivative of the function of degree - 1 at control point i
    const auto slope_one = [&](int i) {
        if (degree < 2)
            return 0.0;

        return (degree - 1) * (over(
                                   lower(two, first_two, i),
                                   knots,
                                   i,
                                   i + degree - 1
                               ) -
                                  over(
                                      lower(two, first_two, i + 1),
                                      knots,
                                      i + 1,
                                      i + degree
                                  ));
    };

    for (int r = 0; r <= degree; r++) {
        const int i = b.first + r;
        b.d[1][r] = degree * (over(
                                  lower(one, first_one, i),
                                  knots,
                                  i,
                                  i + degree
                              ) -
                                 over(
                                     lower(one, first_one, i + 1),
                                     knots,
                                     i + 1,
                                     i + degree + 1
                                 ));
        b.d[2][r] = degree * (over(
                                  slope_one(i),
                                  knots,
                                  i,
                                  i + degree
                              ) -
                                 over(
                                     slope_one(i + 1),
                                     knots,
                                     i + 1,
                                     i + degree + 1
                                 ));
    }

    return b;
}

// ---- closest point ------------------------------------------------------------------------------

struct Seed {
    double distance;
    double u;
    double v;
};

/// Moves the seed along (-du, -dv), kept inside the domain, by the largest of the shares 1, 1/2,
/// 1/4, ... that brings it nearer to p. A full step may overshoot where the surface bends or its
/// parametrisation has a kink. A full step that keeps the distance is taken too: next to the
/// nearest point the distance no longer shows the last digits.
bool step_nearer(
    const NurbsSurface& surface,
    const V3& p,
    double du,
    double dv,
    Seed& seed
) {
    const int HALVINGS = 12; // down to 1/4096 of the step: below that the direction is no descent
    double share = 1.0;

    for (int k = 0; k < HALVINGS; k++, share *= 0.5) {
        const double u = std::clamp(seed.u - share * du, surface.u0(), surface.u1());
        const double v = std::clamp(seed.v - share * dv, surface.v0(), surface.v1());
        const double distance = norm(surface.at(u, v).s - p);

        if (distance < seed.distance ||
            (k == 0 && distance == seed.distance && (u != seed.u || v != seed.v))) {
            seed = {distance, u, v};
            return true;
        }
    }

    return false;
}

/// Of half the squared distance from p to a point of the surface.
struct Slopes {
    Slopes(const SurfacePoint& q, const V3& p) {
        const V3 r = q.s - p;
        u = dot(r, q.su);
        v = dot(r, q.sv);
        a = dot(q.su, q.su);
        b = dot(q.su, q.sv);
        c = dot(q.sv, q.sv);
        an = a + dot(r, q.suu);
        bn = b + dot(r, q.suv);
        cn = c + dot(r, q.svv);
    }

    double u;
    double v;
    double a; // second derivatives without the curvature terms
    double b;
    double c;
    double an; // and with them
    double bn;
    double cn;
};

/// One step of Newton along the border of the domain.
bool step_along_border(
    const NurbsSurface& surface,
    const V3& p,
    const Slopes& f,
    bool stay_u,
    bool stay_v,
    Seed& seed
) {
    if (stay_u && stay_v)
        return false;

    double du = 0;
    double dv = 0;

    if (!stay_u)
        du = f.u / (f.an > 0 ? f.an : f.a);

    if (!stay_v)
        dv = f.v / (f.cn > 0 ? f.cn : f.c);

    return step_nearer(
        surface,
        p,
        du,
        dv,
        seed
    );
}

/// One step of Newton inside the domain, with Gauss-Newton where that fails.
bool step_inside(
    const NurbsSurface& surface,
    const V3& p,
    const SurfacePoint& q,
    const Slopes& f,
    Seed& seed
) {
    const double newton = f.an * f.cn - f.bn * f.bn;
    const double gauss = f.a * f.c - f.b * f.b;

    if (newton > 0 && f.an > 0) {
        const double du = (f.cn * f.u - f.bn * f.v) / newton;
        const double dv = (f.an * f.v - f.bn * f.u) / newton;

        // a step below the last digits of the coordinates: p is reached
        if (norm(q.su * du + q.sv * dv) <= 1e-15 * (norm(q.s) + norm(p)))
            return false;

        if (step_nearer(
                surface,
                p,
                du,
                dv,
                seed
            ))
            return true;
    }

    return gauss > 0 && step_nearer(
                            surface,
                            p, (f.c * f.u - f.b * f.v) / gauss, (f.a * f.v - f.b * f.u) / gauss,
                            seed
                        );
}

/// Newton steps on (S - p) . Su = 0 and (S - p) . Sv = 0. Where the full second derivative is no
/// minimum, or its step does not come nearer, the step without the curvature terms (Gauss-Newton),
/// which always points downhill.
Seed polish(const NurbsSurface& surface, const V3& p, Seed seed) {
    // Newton doubles the digits per step; the rest is for damped steps far away
    const int MAX_STEPS = 60;

    for (int step = 0; step < MAX_STEPS; step++) {
        const SurfacePoint q = surface.at(seed.u, seed.v);
        const Slopes f(q, p);
        // On the border with the way down leading out of the surface: along the border only.
        const bool stay_u =
            (seed.u <= surface.u0() && f.u > 0) || (seed.u >= surface.u1() && f.u < 0) || f.a == 0;
        const bool stay_v =
            (seed.v <= surface.v0() && f.v > 0) || (seed.v >= surface.v1() && f.v < 0) || f.c == 0;
        bool nearer;

        if (stay_u || stay_v)
            nearer = step_along_border(
                surface,
                p,
                f,
                stay_u,
                stay_v,
                seed
            );
        else
            nearer = step_inside(
                surface,
                p,
                q,
                f,
                seed
            );

        if (!nearer)
            break;
    }

    return seed;
}

} // namespace

bool NurbsSurface::valid() const {
    if (degree_u < 1 || degree_v < 1 || count_u <= degree_u || count_v <= degree_v)
        return false;

    if (static_cast<int>(knots_u.size()) != count_u + degree_u + 1 ||
        static_cast<int>(knots_v.size()) != count_v + degree_v + 1)
        return false;

    if (points.size() != static_cast<size_t>(count_u) * count_v * 4)
        return false;

    if (!std::is_sorted(knots_u.begin(), knots_u.end()) ||
        !std::is_sorted(knots_v.begin(), knots_v.end()))
        return false;

    if (!(u1() > u0()) || !(v1() > v0()))
        return false;

    for (size_t i = 0; i < points.size(); i++)
        if (!std::isfinite(points[i]) || (i % 4 == 3 && !(points[i] > 0)))
            return false;

    return std::isfinite(knots_u.front() + knots_u.back() + knots_v.front() + knots_v.back());
}

// Homogeneous sums A(a, b) of the derivatives a in u and b in v, then the quotient rule for S = A /
// w (Piegl and Tiller, The NURBS Book, equation 4.20).
SurfacePoint NurbsSurface::at(
    double u,
    double v,
    bool u_from_below,
    bool v_from_below
) const {
    const Basis bu = basis_with_derivatives(
        knots_u,
        degree_u,
        count_u,
        u,
        u_from_below
    );
    const Basis bv = basis_with_derivatives(
        knots_v,
        degree_v,
        count_v,
        v,
        v_from_below
    );
    static const int ORDERS[6][2] = {{0, 0}, {1, 0}, {0, 1}, {2, 0}, {1, 1}, {0, 2}};
    V3 a[6];
    double w[6] = {0,
        0,
        0,
        0,
        0,
        0};

    for (int i = 0; i <= degree_u; i++)
        for (int j = 0; j <= degree_v; j++) {
            const double* p =
                &points[(static_cast<size_t>(bu.first + i) * count_v + bv.first + j) * 4];
            const V3 weighted{p[0] * p[3], p[1] * p[3], p[2] * p[3]};

            for (int k = 0; k < 6; k++) {
                const double f = bu.d[ORDERS[k][0]][i] * bv.d[ORDERS[k][1]][j];
                a[k] = a[k] + weighted * f;
                w[k] += p[3] * f;
            }
        }

    SurfacePoint q;
    const double inv = 1.0 / w[0];
    q.s = a[0] * inv;
    q.su = (a[1] - q.s * w[1]) * inv;
    q.sv = (a[2] - q.s * w[2]) * inv;
    q.suu = (a[3] - q.su * (2 * w[1]) - q.s * w[3]) * inv;
    q.suv = (a[4] - q.sv * w[1] - q.su * w[2] - q.s * w[4]) * inv;
    q.svv = (a[5] - q.sv * (2 * w[2]) - q.s * w[5]) * inv;

    return q;
}

double NurbsSurface::size() const {
    double low[3];
    double high[3];
    std::fill(low, low + 3, std::numeric_limits<double>::max());
    std::fill(high, high + 3, std::numeric_limits<double>::lowest());

    for (size_t i = 0; i < points.size(); i += 4)
        for (int k = 0; k < 3; k++) {
            low[k] = std::min(low[k], points[i + k]);
            high[k] = std::max(high[k], points[i + k]);
        }

    return norm({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
}

NearestOnSurface::NearestOnSurface(const NurbsSurface& surface) : surface_(&surface) {
    // Starting points: a grid fine enough to have a sample near every hump of the control net,
    // bounded for speed.
    nu_ = std::clamp(2 * surface.count_u, 8, 48);
    nv_ = std::clamp(2 * surface.count_v, 8, 48);

    for (int i = 0; i <= nu_; i++)
        for (int j = 0; j <= nv_; j++)
            grid_.push_back(surface.at(u_of(i), v_of(j)).s);

    // A border drawn together to a point, like the tip of a cone: all its places are equally near
    // and say nothing about the direction.
    const auto point = [&](int i0,
                           int j0,
                           int di,
                           int dj,
                           int count) {
        for (int k = 1; k <= count; k++)
            if (norm(grid(i0 + k * di, j0 + k * dj) - grid(i0, j0)) > 1e-9 * surface.size())
                return false;

        return true;
    };

    if (point(
            0,
            0,
            0,
            1,
            nv_
        ))
        first_u_ = 1;
    else
        first_u_ = 0;

    if (point(
            nu_,
            0,
            0,
            1,
            nv_
        ))
        last_u_ = nu_ - 1;
    else
        last_u_ = nu_;

    if (point(
            0,
            0,
            1,
            0,
            nu_
        ))
        first_v_ = 1;
    else
        first_v_ = 0;

    if (point(
            0,
            nv_,
            1,
            0,
            nu_
        ))
        last_v_ = nv_ - 1;
    else
        last_v_ = nv_;
}

double NearestOnSurface::find(const V3& p, double& u, double& v) const {
    const int KEEP = 3; // the nearest grid points: the very nearest may lead to a side minimum
    std::array<Seed, KEEP> best;
    best.fill({std::numeric_limits<double>::max(), surface_->u0(), surface_->v0()});

    for (int i = first_u_; i <= last_u_; i++)
        for (int j = first_v_; j <= last_v_; j++) {
            Seed s{norm(grid(i, j) - p), u_of(i), v_of(j)};

            for (int k = 0; k < KEEP; k++)
                if (s.distance < best[k].distance)
                    std::swap(s, best[k]);
        }

    Seed result = best[0];

    for (const Seed& seed : best) {
        const Seed polished = polish(*surface_, p, seed);

        if (polished.distance < result.distance)
            result = polished;
    }

    u = result.u;
    v = result.v;

    return result.distance;
}

double NearestOnSurface::from(const V3& p, double& u, double& v) const {
    u = std::clamp(u, surface_->u0(), surface_->u1());
    v = std::clamp(v, surface_->v0(), surface_->v1());
    const Seed result = polish(*surface_, p, {norm(surface_->at(u, v).s - p), u, v});
    u = result.u;
    v = result.v;

    return result.distance;
}

double NurbsSurface::closest(const V3& p, double& u, double& v) const {
    return NearestOnSurface(*this).find(p, u, v);
}

NurbsSurface plane_patch(
    const V3& origin,
    const V3& x,
    const V3& y,
    double u0,
    double u1,
    double v0,
    double v1
) {
    NurbsSurface s;
    s.degree_u = s.degree_v = 1;
    s.count_u = s.count_v = 2;
    s.knots_u = {u0,
        u0,
        u1,
        u1};
    s.knots_v = {v0,
        v0,
        v1,
        v1};

    for (double u : {u0, u1})
        for (double v : {v0, v1}) {
            const V3 p = origin + x * u + y * v;
            s.points.insert(
                s.points.end(), {p.x,
                                    p.y,
                                    p.z,
                                    1.0}
            );
        }

    return s;
}

} // namespace on_core
