#include "oriented_box.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "quick_hull3.h"

namespace on_core {
namespace {

constexpr double BIG = std::numeric_limits<double>::max();

struct Vec2 {
    double x;
    double y;
};

/// A rectangle by its centre, direction and half sizes.
struct Rect {
    double cx = 0;
    double cy = 0;
    double ux = 1;
    double uy = 0;
    double hu = 0;
    double hv = 0;
};

Vec3 operator+(const Vec3& a, const Vec3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

Vec3 operator-(const Vec3& a, const Vec3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Vec3 operator*(double s, const Vec3& a) {
    return {a[0] * s, a[1] * s, a[2] * s};
}

double dot(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

/// Gives a vector the length 1; false when it has none.
bool unitize(Vec3& a) {
    const double l = std::sqrt(dot(a, a));

    if (!(l > 0))
        return false;

    for (double& v : a)
        v /= l;

    return true;
}

double turn(const Vec2& o, const Vec2& a, const Vec2& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

/// Counter-clockwise hull, no repeated point (monotone chain).
std::vector<Vec2> hull2(std::vector<Vec2> p) {
    std::stable_sort(p.begin(), p.end(), [](const Vec2& a, const Vec2& b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    p.erase(
        std::unique(
            p.begin(), p.end(),
            [](const Vec2& a, const Vec2& b) {
                return a.x == b.x && a.y == b.y;
            }
        ),
        p.end()
    );

    if (p.size() < 3)
        return p;

    std::vector<Vec2> h;
    const auto add = [&](const Vec2& q, size_t keep) {
        while (h.size() >= keep && turn(h[h.size() - 2], h.back(), q) <= 0)
            h.pop_back();

        h.push_back(q);
    };

    for (const Vec2& q : p)
        add(q, 2);

    const size_t lower = h.size() + 1;

    for (size_t i = p.size() - 1; i-- > 0;)
        add(p[i], lower);

    h.pop_back();

    return h;
}

/// The rectangle without width around a segment.
Rect rectangle_of_line(const Vec2& p, const Vec2& q) {
    Rect r;
    const double dx = q.x - p.x;
    const double dy = q.y - p.y;
    const double l = std::sqrt(dx * dx + dy * dy);

    if (l > 1e-15) {
        r.ux = dx / l;
        r.uy = dy / l;
    }

    r.cx = (p.x + q.x) * 0.5;
    r.cy = (p.y + q.y) * 0.5;
    r.hu = l * 0.5;

    return r;
}

/// Around the points, with one side in the direction ax, ay.
Rect rectangle_along(const std::vector<Vec2>& points, double ax, double ay) {
    const double bx = -ay;
    const double by = ax;
    double amin = BIG;
    double amax = -BIG;
    double bmin = BIG;
    double bmax = -BIG;

    for (const Vec2& p : points) {
        const double a = p.x * ax + p.y * ay;
        const double b = p.x * bx + p.y * by;
        amin = std::min(amin, a);
        amax = std::max(amax, a);
        bmin = std::min(bmin, b);
        bmax = std::max(bmax, b);
    }

    const double ca = (amin + amax) * 0.5;
    const double cb = (bmin + bmax) * 0.5;

    return {ca * ax + cb * bx,
        ca * ay + cb * by,
        ax,
        ay, (amax - amin) * 0.5, (bmax - bmin) * 0.5};
}

/// Minimum-area rectangle; one side lies on a hull edge. Points and lines give zero extents.
Rect min_area_rectangle(const std::vector<Vec2>& points) {
    const std::vector<Vec2> h = hull2(points);
    Rect r;

    if (h.empty())
        return r;

    if (h.size() == 1) {
        r.cx = h[0].x;
        r.cy = h[0].y;

        return r;
    }

    if (h.size() == 2)
        return rectangle_of_line(h[0], h[1]);

    double best = BIG;

    for (size_t i = 0; i < h.size(); i++) {
        const Vec2& q = h[(i + 1) % h.size()];
        const double ex = q.x - h[i].x;
        const double ey = q.y - h[i].y;
        const double l = std::sqrt(ex * ex + ey * ey);

        if (l < 1e-15)
            continue;

        const Rect own = rectangle_along(h, ex / l, ey / l);
        const double area = (2 * own.hu) * (2 * own.hv);

        if (area < best) {
            best = area;
            r = own;
        }
    }

    return r;
}

/// A box by its centre, directions and half sizes.
struct Box {
    Vec3 center;
    Vec3 u;
    Vec3 v;
    Vec3 n;
    double hu;
    double hv;
    double hn;
};

std::array<Vec3, 8> corners(const Box& b) {
    std::array<Vec3, 8> out;

    for (int i = 0; i < 8; i++)
        out[i] = b.center + (i & 1 ? b.hu : -b.hu) * b.u + (i & 2 ? b.hv : -b.hv) * b.v +
                 (i & 4 ? b.hn : -b.hn) * b.n;

    return out;
}

/// The box of least volume that has a side on a face of the hull.
bool least_volume_box(int n, const double* xyz, Box& best) {
    Hull3 hull;

    if (!quick_hull3(
            n,
            xyz,
            1e-10,
            hull
        ) ||
        hull.points.size() < 4)
        return false;

    const auto at = [&](int i) {
        return Vec3{xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]};
    };

    double best_volume = BIG;
    std::vector<Vec3> seen;
    std::vector<Vec2> flat(hull.points.size());

    for (const std::array<int, 3>& f : hull.faces) {
        Vec3 nrm = cross(at(f[1]) - at(f[0]), at(f[2]) - at(f[0]));

        if (!unitize(nrm))
            continue;

        if (std::any_of(seen.begin(), seen.end(), [&](const Vec3& s) {
                return std::abs(std::abs(dot(s, nrm)) - 1.0) < 1e-6;
            }))
            continue;

        seen.push_back(nrm);

        Vec3 u = cross(nrm, std::abs(nrm[0]) < 0.9 ? Vec3{1, 0, 0} : Vec3{0, 1, 0});
        unitize(u);
        const Vec3 v = cross(nrm, u);
        double lo = BIG;
        double hi = -BIG;

        for (size_t k = 0; k < flat.size(); k++) {
            const Vec3 p = at(hull.points[k]);
            const double h = dot(p, nrm);
            flat[k] = {dot(p, u), dot(p, v)};
            lo = std::min(lo, h);
            hi = std::max(hi, h);
        }

        const Rect r = min_area_rectangle(flat);
        const double height = hi - lo;
        const double volume = 4.0 * r.hu * r.hv * height;

        if (volume < best_volume && volume > 0) {
            best_volume = volume;
            best = {r.cx * u + r.cy * v + ((lo + hi) * 0.5) * nrm,
                r.ux * u + r.uy * v,
                -r.uy * u + r.ux * v,
                nrm,
                r.hu,
                r.hv,
                height * 0.5};
        }
    }

    return best_volume < BIG;
}

} // namespace

std::array<Vec3, 8> oriented_box(
    int n,
    const double* xyz,
    const Plane3& plane,
    bool plane_ok
) {
    const auto at = [&](int i) {
        return Vec3{xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]};
    };

    if (n == 1)
        return corners(
            {at(0), {1, 0, 0}, {0, 1, 0}, {0, 0, 1},
                0,
                0,
                0}
        );

    Vec3 lo = at(0);
    Vec3 hi = at(0);
    double off_plane = 0.0;
    double zmin = BIG;
    double zmax = -BIG;
    std::vector<Vec2> flat(n);

    for (int i = 0; i < n; i++) {
        const Vec3 p = at(i);
        const Vec3 d = p - plane.origin;

        for (int k = 0; k < 3; k++) {
            lo[k] = std::min(lo[k], p[k]);
            hi[k] = std::max(hi[k], p[k]);
        }

        const double z = dot(d, plane.z);
        flat[i] = {dot(d, plane.x), dot(d, plane.y)};
        zmin = std::min(zmin, z);
        zmax = std::max(zmax, z);
        off_plane = std::max(off_plane, std::abs(z));
    }

    const Vec3 diagonal = hi - lo;
    const double flat_tolerance =
        std::max(std::ldexp(1.0, -32), 1e-6 * std::sqrt(dot(diagonal, diagonal)));
    Box box;

    if (plane_ok && n >= 4 && off_plane > flat_tolerance && least_volume_box(n, xyz, box))
        return corners(box);

    const Rect r = min_area_rectangle(flat);

    return corners(
        {plane.origin + r.cx * plane.x + r.cy * plane.y + ((zmin + zmax) * 0.5) * plane.z,
            r.ux * plane.x + r.uy * plane.y,
            -r.uy * plane.x + r.ux * plane.y,
            plane.z,
            r.hu,
            r.hv, (zmax - zmin) * 0.5}
    );
}

} // namespace on_core
