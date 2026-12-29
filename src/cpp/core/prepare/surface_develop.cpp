#include "surface_develop.h"

#include <algorithm>
#include <cmath>

namespace on_core {
namespace {

using Pair = std::array<double, 2>;

// ---- Gauss rules --------------------------------------------------------------------------------

// Gauss-Legendre with 5 points on [-1, 1], exact for polynomials up to degree 9.
constexpr double G5_NODE[5] = {-0.9061798459386640,
    -0.5384693101056831,
    0.0,
    0.5384693101056831,
    0.9061798459386640};
constexpr double G5_WEIGHT[5] = {0.2369268850561891,
    0.4786286704993665,
    0.5688888888888889,
    0.4786286704993665,
    0.2369268850561891};

/// Integral from a to b with five points.
template <class F>
Pair gauss5(const F& f, double a, double b) {
    const double half = 0.5 * (b - a);
    const double mid = 0.5 * (a + b);
    Pair sum{0, 0};

    for (int k = 0; k < 5; k++) {
        const Pair value = f(mid + half * G5_NODE[k]);
        sum[0] += G5_WEIGHT[k] * value[0];
        sum[1] += G5_WEIGHT[k] * value[1];
    }

    return {sum[0] * half, sum[1] * half};
}

/// Halves the interval until the two halves agree with the whole in the first value. The second
/// value is carried along on the same points: it may be rough (an absolute value), and must not
/// drive the halving.
template <class F>
Pair adaptive(
    const F& f,
    double a,
    double b,
    const Pair& whole,
    double agree,
    int depth
) {
    const double mid = 0.5 * (a + b);
    const Pair left = gauss5(f, a, mid);
    const Pair right = gauss5(f, mid, b);
    const Pair sum{left[0] + right[0], left[1] + right[1]};
    const int MAX_DEPTH = 12; // 4096 pieces: a smooth integrand agrees long before

    if (depth >= MAX_DEPTH || std::fabs(sum[0] - whole[0]) <= agree * std::fabs(sum[0]))
        return sum;

    const Pair l = adaptive(
        f,
        a,
        mid,
        left,
        agree,
        depth + 1
    );
    const Pair r = adaptive(
        f,
        mid,
        b,
        right,
        agree,
        depth + 1
    );

    return {l[0] + r[0], l[1] + r[1]};
}

/// Integral from a to b, halved until two results agree.
template <class F>
Pair integrate(
    const F& f,
    double a,
    double b,
    double agree
) {
    if (b > a)
        return adaptive(
            f,
            a,
            b,
            gauss5(f, a, b),
            agree,
            0
        );

    return Pair{0, 0};
}

/// Integral over [a, b] in pieces between the knots, where the integrand is smooth.
template <class F>
Pair integrate_between_knots(
    const F& f,
    double a,
    double b,
    const std::vector<double>& knots,
    double agree
) {
    Pair sum{0, 0};
    double from = a;
    const auto add = [&](double to) {
        const Pair part = integrate(
            f,
            from,
            to,
            agree
        );
        sum = {sum[0] + part[0], sum[1] + part[1]};
        from = to;
    };

    for (auto k = std::upper_bound(knots.begin(), knots.end(), a); k != knots.end() && *k < b; ++k)
        add(*k);

    add(b);

    return sum;
}

/// Gauss collocation with 4 stages on [0, 1] (order 8): nodes, weights, and A[i][j] = integral of
/// the j-th Lagrange polynomial of the nodes from 0 to node i, which gives the state at the stages.
struct Collocation {
    double node[4];
    double weight[4];
    double a[4][4];

    Collocation() {
        const double x[4] = {-0.8611363115940526,
            -0.3399810435848563,
            0.3399810435848563,
            0.8611363115940526};
        const double w[4] = {0.3478548451374538,
            0.6521451548625461,
            0.6521451548625461,
            0.3478548451374538};

        for (int i = 0; i < 4; i++) {
            node[i] = 0.5 * (x[i] + 1.0);
            weight[i] = 0.5 * w[i];
        }

        const auto lagrange = [&](int j, double t) {
            double value = 1.0;

            for (int k = 0; k < 4; k++)
                if (k != j)
                    value *= (t - node[k]) / (node[j] - node[k]);

            return value;
        };

        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                a[i][j] = 0.0; // the same 4 points on [0, node i] integrate a cubic exactly

                for (int k = 0; k < 4; k++)
                    a[i][j] += weight[k] * node[i] * lagrange(j, node[k] * node[i]);
            }
    }
};

const Collocation& collocation() {
    static const Collocation table;
    return table;
}

// ---- the surface at a point ---------------------------------------------------------------------

struct Fundamental {
    double E; // first and second fundamental form, det = EG - F^2
    double F;
    double G;
    double L;
    double M;
    double N;
    double det;
    bool regular;
};

/// The first and second fundamental form at a point of the surface.
Fundamental fundamental(const SurfacePoint& q) {
    Fundamental f{};
    const V3 normal = cross(q.su, q.sv);
    const double length = norm(normal);
    f.E = dot(q.su, q.su);
    f.F = dot(q.su, q.sv);
    f.G = dot(q.sv, q.sv);
    f.det = f.E * f.G - f.F * f.F;
    f.regular = length > 0 && f.det > 0;

    if (!f.regular)
        return f;

    const V3 n = normal * (1.0 / length);
    f.L = dot(q.suu, n);
    f.M = dot(q.suv, n);
    f.N = dot(q.svv, n);

    return f;
}

std::vector<double> inner_knots(const std::vector<double>& knots, double low, double high) {
    std::vector<double> out;

    for (double k : knots)
        if (k > low && k < high && (out.empty() || k > out.back()))
            out.push_back(k);

    return out;
}

} // namespace

Bending bending_at(const SurfacePoint& q) {
    Bending b;
    const Fundamental f = fundamental(q);

    if (!f.regular)
        return b;

    b.area = std::sqrt(f.det);
    b.gauss = (f.L * f.N - f.M * f.M) / f.det;
    const double mean = (f.E * f.N - 2 * f.F * f.M + f.G * f.L) / (2 * f.det);
    const double root = std::sqrt(std::max(mean * mean - b.gauss, 0.0));

    if (mean >= 0)
        b.large = mean + root;
    else
        b.large = mean - root;

    // the product of the two is K: no cancellation for the small one
    if (b.large != 0)
        b.small = b.gauss / b.large;
    else
        b.small = 0.0;

    return b;
}

bool ruling_at(
    const SurfacePoint& q,
    double size,
    double& du,
    double& dv
) {
    const Fundamental f = fundamental(q);

    if (!f.regular)
        return false;

    const double FLAT = 1e-9; // a turn of the normal below this over the whole face is no bend

    if (std::fabs(bending_at(q).large) * size < FLAT)
        return false;

    // II(d, .) = 0 reads L du + M dv = 0 and M du + N dv = 0; on a developable surface the rows are
    // parallel. Take the row that gives the longer vector in space: the other one may vanish.
    const V3 a = q.su * (-f.M) + q.sv * f.L;
    const V3 b = q.su * (-f.N) + q.sv * f.M;
    const bool first = dot(a, a) >= dot(b, b);

    if (first)
        du = -f.M;
    else
        du = -f.N;

    if (first)
        dv = f.L;
    else
        dv = f.M;

    return du != 0 || dv != 0;
}

// ---- the flat map -------------------------------------------------------------------------------

struct FlatMap::Path {
    double u; // (u, v) + t * (du, dv), t from 0 to 1
    double v;
    double du;
    double dv;
};

/// Per unit of t: turn of the frame, and the step in space along e1 and e2.
struct FlatMap::Rate {
    double turn = 0;
    double along = 0;
    double across = 0;
    bool ok = false;
};

FlatMap::FlatMap(const NurbsSurface& surface, double tolerance, double min_sine)
    : surface_(surface), tolerance_(tolerance), min_sine_(min_sine), size_(surface.size()) {
}

FlatMap::Rate FlatMap::rate(const Path& path, double t) const {
    Rate r;
    const SurfacePoint q = surface_.at(path.u + t * path.du, path.v + t * path.dv);
    const V3 normal = cross(q.su, q.sv);
    const double length = norm(q.su);
    const double area = norm(normal);

    if (!(area > 0) || !(length > 0) || area < min_sine_ * length * norm(q.sv))
        return r;

    const V3 e1 = q.su * (1.0 / length);
    const V3 e2 = cross(normal * (1.0 / area), e1);
    // d e1 = (d Su - e1 <e1, d Su>) / |Su|, and e2 is at a right angle to e1
    r.turn = (dot(q.suu, e2) * path.du + dot(q.suv, e2) * path.dv) / length;
    const V3 step = q.su * path.du + q.sv * path.dv;
    r.along = dot(step, e1);
    r.across = dot(step, e2);
    r.ok = std::isfinite(r.turn + r.along + r.across);

    return r;
}

// One collocation step. theta does not depend on the place, so its stage values are plain sums and
// nothing has to be solved.
Flat FlatMap::step(
    const Path& path,
    double t,
    double h,
    Flat state,
    bool& ok
) const {
    const Collocation& c = collocation();
    Rate r[4];

    for (int j = 0; j < 4; j++) {
        r[j] = rate(path, t + c.node[j] * h);
        ok = ok && r[j].ok;
    }

    if (!ok)
        return state;

    Flat out = state;

    for (int i = 0; i < 4; i++) {
        double theta = state.theta;

        for (int j = 0; j < 4; j++)
            theta += h * c.a[i][j] * r[j].turn;

        const double cs = std::cos(theta);
        const double sn = std::sin(theta);
        out.x += h * c.weight[i] * (r[i].along * cs - r[i].across * sn);
        out.y += h * c.weight[i] * (r[i].along * sn + r[i].across * cs);
        out.theta += h * c.weight[i] * r[i].turn;
    }

    return out;
}

// Two half steps against one whole step; halved again while they differ by more than this piece's
// share of the tolerance. A difference in theta counts with the size of the face as its lever.
bool FlatMap::refine(
    const Path& path,
    double t0,
    double t1,
    const Flat& start,
    const Flat& coarse,
    int depth,
    Flat& out
) const {
    const double mid = 0.5 * (t0 + t1);
    bool ok = true;
    const Flat left = step(
        path,
        t0,
        mid - t0,
        start,
        ok
    );
    const Flat fine = step(
        path,
        mid,
        t1 - mid,
        left,
        ok
    );

    if (!ok)
        return false;

    const double differ = std::fabs(fine.x - coarse.x) + std::fabs(fine.y - coarse.y) +
                          size_ * std::fabs(fine.theta - coarse.theta);
    const double ROUNDING =
        1e-13; // of the size: below this, differences are rounding and halving cannot help

    if (differ <= std::max(tolerance_ * (t1 - t0), ROUNDING * size_)) {
        out = fine;
        return true;
    }

    const int MAX_DEPTH =
        24; // 16 million steps per path: only a kink or a singular point gets here

    if (depth >= MAX_DEPTH)
        return false;

    Flat half;

    if (!refine(
            path,
            t0,
            mid,
            start,
            left,
            depth + 1,
            half
        ))
        return false;

    const Flat right = step(
        path,
        mid,
        t1 - mid,
        half,
        ok
    );

    return ok && refine(
                     path,
                     mid,
                     t1,
                     half,
                     right,
                     depth + 1,
                     out
                 );
}

/// A place where the path crosses a knot line; the surface is less smooth there, so the steps end
/// at it.
struct FlatMap::Crossing {
    double t;
    bool u_line; // a line u = knot (else v = knot)
    double knot;
};

std::vector<FlatMap::Crossing> FlatMap::knot_crossings(const Path& path) const {
    std::vector<Crossing> out;
    const auto add = [&](const std::vector<double>& knots,
                         double from,
                         double delta,
                         bool u_line) {
        if (delta == 0)
            return;

        for (double k :
            inner_knots(knots, std::min(from, from + delta), std::max(from, from + delta)))
            out.push_back({(k - from) / delta, u_line, k});
    };
    add(surface_.knots_u,
        path.u,
        path.du,
        true);
    add(surface_.knots_v,
        path.v,
        path.dv,
        false);
    std::sort(out.begin(), out.end(), [](const Crossing& a, const Crossing& b) {
        return a.t < b.t;
    });

    return out;
}

/// Angle from e1 = Su / |Su| to the tangent t, about the normal.
static double angle_in_frame(const SurfacePoint& q, const V3& t) {
    const V3 e1 = q.su * (1.0 / norm(q.su));
    const V3 normal = cross(q.su, q.sv);

    return std::atan2(dot(t, cross(normal, e1)) / norm(normal), dot(t, e1));
}

// The jump of theta across a knot line. The line is a curve of the surface with one tangent seen
// from both sides; its flat direction theta + angle must be the same before and behind. Zero where
// the surface is smooth.
double FlatMap::turn_at_knot(const Path& path, const Crossing& crossing) const {
    // exactly on the knot: the side asked for decides which span is evaluated
    double u;

    if (crossing.u_line)
        u = crossing.knot;
    else
        u = path.u + crossing.t * path.du;

    double v;

    if (crossing.u_line)
        v = path.v + crossing.t * path.dv;
    else
        v = crossing.knot;

    const bool rising = (crossing.u_line ? path.du : path.dv) > 0;
    const SurfacePoint before = surface_.at(
        u,
        v,
        crossing.u_line && rising,
        !crossing.u_line && rising
    );
    const SurfacePoint behind = surface_.at(
        u,
        v,
        crossing.u_line && !rising,
        !crossing.u_line && !rising
    );
    V3 along_before;

    if (crossing.u_line)
        along_before = before.sv;
    else
        along_before = before.su;

    V3 along_behind;

    if (crossing.u_line)
        along_behind = behind.sv;
    else
        along_behind = behind.su;

    const double turn = angle_in_frame(before, along_before) - angle_in_frame(behind, along_behind);

    if (std::isfinite(turn))
        return turn;

    return 0.0;
}

bool FlatMap::advance(
    double u0,
    double v0,
    double u1,
    double v1,
    Flat& state
) const {
    const Path path{u0,
        v0,
        u1 - u0,
        v1 - v0};

    if (path.du == 0 && path.dv == 0)
        return true;

    const auto run = [&](double from, double to) {
        if (!(to > from))
            return true;

        bool ok = true;
        const Flat coarse = step(
            path,
            from,
            to - from,
            state,
            ok
        );

        return ok && refine(
                         path,
                         from,
                         to,
                         state,
                         coarse,
                         0,
                         state
                     );
    };
    double from = 0.0;

    for (const Crossing& crossing : knot_crossings(path)) {
        if (!run(from, crossing.t))
            return false;

        state.theta += turn_at_knot(path, crossing);
        from = crossing.t;
    }

    return run(from, 1.0);
}

std::array<double, 2> FlatMap::direction(
    double u,
    double v,
    const Flat& state,
    double du,
    double dv
) const {
    const Rate r = rate(
        Path{u,
            v,
            du,
            dv},
        0.0
    );
    const double cs = std::cos(state.theta);
    const double sn = std::sin(state.theta);

    return {r.along * cs - r.across * sn, r.along * sn + r.across * cs};
}

double FlatMap::length(
    double u0,
    double v0,
    double u1,
    double v1
) const {
    const Path path{u0,
        v0,
        u1 - u0,
        v1 - v0};
    const auto speed = [&](double t) {
        const SurfacePoint q = surface_.at(path.u + t * path.du, path.v + t * path.dv);
        return Pair{norm(q.su * path.du + q.sv * path.dv), 0.0};
    };
    const double AGREE = 1e-12; // relative: lengths are compared to about 1e-9
    double sum = 0.0;
    double from = 0.0;

    for (const Crossing& crossing : knot_crossings(path)) {
        sum += integrate(
            speed,
            from,
            crossing.t,
            AGREE
        )[0];
        from = crossing.t;
    }

    sum += integrate(
        speed,
        from,
        1.0,
        AGREE
    )[0];

    return sum;
}

// ---- numbers over a trimmed region --------------------------------------------------------------

namespace {

/// An edge of a loop in the parameter plane.
struct Edge {
    double u0; // v0 < v1
    double v0;
    double u1;
    double v1;

    double u_at(double v) const {
        return u0 + (u1 - u0) * (v - v0) / (v1 - v0);
    }
};

/// The edges of all loops, directed upwards.
std::vector<Edge> rising_edges(const std::vector<ParameterLoop>& loops) {
    std::vector<Edge> edges;

    for (const ParameterLoop& loop : loops)
        for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
            const std::array<double, 2>& a = loop[j];
            const std::array<double, 2>& b = loop[i];

            if (a[1] < b[1])
                edges.push_back(
                    {a[0],
                        a[1],
                        b[0],
                        b[1]}
                );

            if (b[1] < a[1])
                edges.push_back(
                    {b[0],
                        b[1],
                        a[0],
                        a[1]}
                );
        }

    return edges;
}

/// The v of every loop point and every knot line: between two of them the region is a row of
/// four-sided cells with smooth sides.
std::vector<double> band_limits(const std::vector<Edge>& edges, const std::vector<double>& knots) {
    std::vector<double> vs;

    for (const Edge& e : edges) {
        vs.push_back(e.v0);
        vs.push_back(e.v1);
    }

    std::sort(vs.begin(), vs.end());
    vs.erase(std::unique(vs.begin(), vs.end()), vs.end());

    if (vs.empty())
        return vs;

    const std::vector<double> inner = inner_knots(knots, vs.front(), vs.back());
    std::vector<double> all(vs.size() + inner.size());
    std::merge(
        vs.begin(),
        vs.end(),
        inner.begin(),
        inner.end(),
        all.begin()
    );
    all.erase(std::unique(all.begin(), all.end()), all.end());

    return all;
}

} // namespace

RegionMeasure measure_region(const NurbsSurface& surface, const std::vector<ParameterLoop>& loops) {
    RegionMeasure m;
    const double size = surface.size();
    const std::vector<Edge> edges = rising_edges(loops);
    const std::vector<double> limits = band_limits(edges, surface.knots_v);
    const std::vector<double> knots_u = inner_knots(surface.knots_u, surface.u0(), surface.u1());
    const double AGREE_INNER = 1e-12;
    const double AGREE_OUTER = 1e-10; // relative; the outer one sees the rounding of the inner one
    double v = 0.0;
    const auto at = [&](double u) {
        const SurfacePoint q = surface.at(u, v);
        const Bending b = bending_at(q);
        m.ruling_bend = std::max(m.ruling_bend, std::fabs(b.small) * size);

        return Pair{norm(cross(q.su, q.sv)), std::fabs(b.gauss) * b.area};
    };

    for (size_t k = 0; k + 1 < limits.size(); k++) {
        const double low = limits[k];
        const double high = limits[k + 1];
        std::vector<const Edge*> across;

        for (const Edge& e : edges)
            if (e.v0 <= low && e.v1 >= high)
                across.push_back(&e);

        const auto row = [&](double at_v) {
            v = at_v;
            std::vector<double> us;

            for (const Edge* e : across)
                us.push_back(e->u_at(v));

            std::sort(us.begin(), us.end());
            Pair sum{0, 0};

            for (size_t i = 0; i + 1 < us.size();
                i += 2) { // inside between crossing 0 and 1, 2 and 3, ...
                const Pair part = integrate_between_knots(
                    at,
                    us[i],
                    us[i + 1],
                    knots_u,
                    AGREE_INNER
                );
                sum = {sum[0] + part[0], sum[1] + part[1]};
            }

            return sum;
        };
        // A trim curve given by many points makes as many bands. Across a narrow one the rows
        // hardly change, and one rule of five points is as good as the halving that would triple
        // the work.
        const double NARROW = 1.0 / 64; // of the height of the surface in v
        const bool narrow = high - low < NARROW * (surface.v1() - surface.v0());
        Pair band;

        if (narrow)
            band = gauss5(row, low, high);
        else
            band = integrate(
                row,
                low,
                high,
                AGREE_OUTER
            );

        m.area += band[0];
        m.total_curvature += band[1];
    }

    return m;
}

} // namespace on_core
