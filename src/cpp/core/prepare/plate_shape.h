// What the readers of plates and bodies share (read_plate.h, read_body.h): the plate they make, and
// outlines in its plane.
#pragma once

#include "plates.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <vector>

#include "clipper2/clipper.h"

namespace on_core::plate_reading {

using Clipper2Lib::Path64;

using Clipper2Lib::Paths64;

using Clipper2Lib::Point64;

using Pt = std::array<double, 2>;
using Ring = std::vector<Pt>;
using Rings = std::vector<Ring>;

inline constexpr double BIG = std::numeric_limits<double>::max(), PI = 3.14159265358979323846;

/// Gives a vector the length 1; false when it has none.
inline bool unitize(Point3a& a) {
    const double l = std::sqrt(dot(a, a));

    if (!(l > 0) || !std::isfinite(l))
        return false;

    for (double& v : a)
        v /= l;

    return true;
}

inline double signed_area(const Ring& r) {
    double a = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        a += (r[j][0] - r[0][0]) * (r[i][1] - r[0][1]) - (r[i][0] - r[0][0]) * (r[j][1] - r[0][1]);

    return 0.5 * a;
}

inline double length(const Ring& r) {
    double l = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        l += std::hypot(r[i][0] - r[j][0], r[i][1] - r[j][1]);

    return l;
}

inline double open_length(const std::vector<Pt>& line) {
    if (line.empty())
        return 0;

    return length(line) - std::hypot(line[0][0] - line.back()[0], line[0][1] - line.back()[1]);
}

/// Centroid of the area of all rings with their signs.
inline Pt centroid(const Rings& rings) {
    double a = 0;
    double x = 0;
    double y = 0;

    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const double c = r[j][0] * r[i][1] - r[i][0] * r[j][1];
            a += c;
            x += c * (r[j][0] + r[i][0]);
            y += c * (r[j][1] + r[i][1]);
        }

    if (a != 0)
        return Pt{x / (3 * a), y / (3 * a)};

    return (rings.empty() || rings[0].empty() ? Pt{0, 0} : rings[0][0]);
}

// ---- one solid in the plane of its main face ----------------------------------------------------

struct Shape {
    int state = PLATE_NO_FACES;
    double thickness = 0;

    /// Frame on the front, z to the outside.
    Point3a origin{};
    Point3a x{};
    Point3a y{};
    Point3a z{};
    Rings rings[3]; // outline; front and back too when the edges are slanted. Around 0,0
    std::vector<std::array<int, 2>> source; // face and loop of every ring of the outline
    int slanted_planar = 0;
    int slanted_curved = 0;

    /// Only for bodies, see read_body. z is 0 on the front and -thickness on the back. bow: see
    /// bows.
    struct Line {
        int edge;
        std::vector<Pt> points;
        std::vector<double> z;
        double bow = 0;
    };

    std::vector<Line> lines; // all edges, and the ones seen from above
    std::vector<Line> marks;
    Rings side[2]; // the flat side that lies up and the one below
    double side_z[2] = {0, 0};
    bool two_sided = false; // both sides are the same: it may be turned over
    bool turned = false;    // turned: the side that comes second in the solid lies up
    bool drawing = false;
    int flags = 0;
    double slant = 0; // largest angle of a slanted edge from upright, in degrees
};

/// The rings on the grid of Clipper2.
inline Paths64 scaled(const Rings& rings, double scale) {
    Paths64 out;

    for (const Ring& r : rings) {
        Path64 p;

        for (const Pt& q : r)
            p.emplace_back(
                static_cast<int64_t>(std::llround(q[0] * scale)),
                static_cast<int64_t>(std::llround(q[1] * scale))
            );

        out.push_back(std::move(p));
    }

    return out;
}

/// Rounding leaves spikes without width where edges of two faces lie on one line. They go,
/// everything else stays.
inline void drop_spikes(Path64& p, double slack) {
    bool again = true;

    while (again && p.size() > 2) {
        again = false;

        for (size_t i = 0; i < p.size() && p.size() > 2;) {
            const Point64& a = p[(i + p.size() - 1) % p.size()];
            const Point64& b = p[i];
            const Point64& c = p[(i + 1) % p.size()];
            const double ux = static_cast<double>(b.x - a.x);
            const double uy = static_cast<double>(b.y - a.y);
            const double vx = static_cast<double>(c.x - b.x);
            const double vy = static_cast<double>(c.y - b.y);
            const double u = std::hypot(ux, uy);
            const double v = std::hypot(vx, vy);

            if (u > 0 && v > 0 &&
                (ux * vx + uy * vy >= 0 || std::fabs(ux * vy - uy * vx) > slack * std::max(u, v))) {
                i++;
                continue;
            }

            p.erase(p.begin() + static_cast<std::ptrdiff_t>(i));
            again = true;
        }
    }

    if (p.size() < 3)
        p.clear();
}

/// The whole numbers of Clipper for outlines in the plane of a plate.
struct Grid {
    double scale;
    double tol;

    /// `reach`: the largest coordinate. A power of two, so that a point comes back as it was, about
    /// 1e12 for the reach.
    Grid(double reach, double tol_)
        : scale(
              std::ldexp(1.0, static_cast<int>(std::floor(std::log2(1e12 / std::max(reach, tol_)))))
          ),
          tol(tol_) {
    }

    Paths64 paths(const Rings& rings) const {
        return scaled(rings, scale);
    }

    /// The paths back from the grid.
    Rings rings(const Paths64& paths) const {
        Rings out;

        for (const Path64& p : paths) {
            out.emplace_back();

            for (const Point64& q : p)
                out.back().push_back({q.x / scale, q.y / scale});
        }

        return out;
    }

    /// Is the path a sliver, on average no wider than `width` x the tolerance?
    bool narrow(const Path64& p, double width) const {
        return std::fabs(Clipper2Lib::Area(p)) <=
               0.5 * width * tol * scale * Clipper2Lib::Length(p, true);
    }

    void drop_spikes_of(Paths64& paths) const {
        for (Path64& p : paths)
            drop_spikes(p, 0.01 * tol * scale);
    }

    /// The union, without the rings that are only noise between neighbouring faces.
    Paths64 join(const Paths64& paths) const {
        return tidy(Clipper2Lib::Union(paths, Clipper2Lib::FillRule::NonZero));
    }

    /// The paths without spikes and slivers.
    Paths64 tidy(Paths64 paths) const {
        drop_spikes_of(paths);
        paths.erase(
            std::remove_if(
                paths.begin(), paths.end(),
                [&](const Path64& p) {
                    return narrow(p, 1);
                }
            ),
            paths.end()
        );

        return paths;
    }
};

/// Distance to the edges of `rings`, and whether the point is inside.
inline double edge_distance(const Rings& rings, const Pt& p, bool& inside) {
    double best = BIG;
    inside = false;

    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const Pt& a = r[j];
            const Pt& b = r[i];
            const double dx = b[0] - a[0];
            const double dy = b[1] - a[1];
            const double l = dx * dx + dy * dy;
            double t;

            if (l > 0)
                t = std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l, 0.0, 1.0);
            else
                t = 0.0;

            const double x = a[0] + t * dx - p[0];
            const double y = a[1] + t * dy - p[1];
            best = std::min(best, x * x + y * y);

            if ((a[1] > p[1]) != (b[1] > p[1]) &&
                p[0] < a[0] + (p[1] - a[1]) / (b[1] - a[1]) * (b[0] - a[0]))
                inside = !inside;
        }

    return std::sqrt(best);
}

/// Convex hull of the points.
inline std::vector<Pt> hull(std::vector<Pt> p) {
    std::sort(p.begin(), p.end());
    p.erase(std::unique(p.begin(), p.end()), p.end());

    if (p.size() < 3)
        return p;

    std::vector<Pt> h;
    const auto add = [&](const Pt& q, size_t keep) {
        while (h.size() >= keep) {
            const Pt& a = h[h.size() - 2];
            const Pt& b = h.back();

            if ((b[0] - a[0]) * (q[1] - a[1]) - (b[1] - a[1]) * (q[0] - a[0]) > 0)
                break;

            h.pop_back();
        }

        h.push_back(q);
    };

    for (const Pt& q : p)
        add(q, 2);

    const size_t lower = h.size() + 1;

    for (size_t i = p.size() - 1; i-- > 0;)
        add(p[i], lower);

    h.pop_back();

    return h;
}

/// Smallest width over all directions, and the direction of the long side of the smallest box
/// around the outline.
inline double least_width(const Ring& outline, Pt& along) {
    const std::vector<Pt> h = hull(outline);
    double width = BIG;
    double best = BIG;
    along = {1, 0};

    for (size_t i = 0; i < h.size(); i++) {
        const Pt& a = h[i];
        const Pt& b = h[(i + 1) % h.size()];
        const double l = std::hypot(b[0] - a[0], b[1] - a[1]);

        if (!(l > 0))
            continue;

        const double ux = (b[0] - a[0]) / l;
        const double uy = (b[1] - a[1]) / l;
        double lo = BIG;
        double hi = -BIG;
        double depth = 0;

        for (const Pt& p : h) {
            const double u = p[0] * ux + p[1] * uy;
            lo = std::min(lo, u);
            hi = std::max(hi, u);
            depth = std::max(depth, (p[1] - a[1]) * ux - (p[0] - a[0]) * uy);
        }

        width = std::min(width, depth);

        if ((hi - lo) * depth < best * (1 - 1e-9)) {
            best = (hi - lo) * depth;

            if (hi - lo >= depth)
                along = Pt{ux, uy};
            else
                along = Pt{-uy, ux};
        }
    }

    if (along[0] < -1e-9 || (std::fabs(along[0]) <= 1e-9 && along[1] < 0))
        along = {-along[0], -along[1]};

    return width;
}

/// True when two rings are equal within the tolerance.
inline bool same_ring(const Ring& a, const Ring& b, double tol) {
    Pt lo[2] = {{BIG, BIG}, {BIG, BIG}};
    Pt hi[2] = {{-BIG, -BIG}, {-BIG, -BIG}};

    for (int s = 0; s < 2; s++)
        for (const Pt& p : s ? b : a)
            for (int k = 0; k < 2; k++) {
                lo[s][k] = std::min(lo[s][k], p[k]);
                hi[s][k] = std::max(hi[s][k], p[k]);
            }

    for (int k = 0; k < 2; k++)
        if (std::fabs(lo[0][k] - lo[1][k]) > tol || std::fabs(hi[0][k] - hi[1][k]) > tol)
            return false;

    return std::fabs(std::fabs(signed_area(a)) - std::fabs(signed_area(b))) <=
           0.5 * tol * length(a);
}

/// Flat faces of a solid that lie in one plane.
struct Side {
    Point3a origin;
    Point3a normal;
    double area = 0;
    std::vector<int> faces;
};

/// Finds the flat sides of a solid, the area of every face as well.
inline std::vector<Side> flat_sides(
    const PlateSolid& solid, double tol, std::vector<double>& areas
) {
    // Flat faces that lie in one plane are one face.
    std::vector<Side> sides;
    areas.assign(solid.size(), 0);

    for (size_t f = 0; f < solid.size(); f++) {
        const PlateFace& face = solid[f];

        if (!face.planar || face.loops.empty() || face.normals.empty())
            continue;

        Point3a n = face.normals[0];

        if (!unitize(n))
            continue;

        double largest = 0;
        double all = 0;

        for (const std::vector<std::array<double, 3>>& loop : face.loops) {
            Point3a a{};

            for (size_t i = 1; i + 1 < loop.size(); i++) {
                const Point3a c = cross(sub(loop[i], loop[0]), sub(loop[i + 1], loop[0]));

                for (int k = 0; k < 3; k++)
                    a[k] += 0.5 * c[k];
            }

            const double area = std::fabs(dot(a, n));
            all += area;
            largest = std::max(largest, area);
        }

        const double area = 2 * largest - all; // the outer loop is the largest one

        if (!(area > 0))
            continue;

        areas[f] = area;
        const Point3a& o = face.loops[0][0];
        const auto same = std::find_if(sides.begin(), sides.end(), [&](const Side& side) {
            if (dot(side.normal, n) < 0.999)
                return false;
            for (const std::vector<std::array<double, 3>>& loop : face.loops)
                for (const Point3a& p : loop)
                    if (std::fabs(dot(sub(p, side.origin), side.normal)) > tol)
                        return false;
            return true;
        });

        if (same == sides.end())
            sides.push_back(
                {o,
                    n,
                    area, {static_cast<int>(f)}}
            );
        else {
            same->area += area;
            same->faces.push_back(static_cast<int>(f));
        }
    }

    return sides;
}

inline const Side* biggest(const std::vector<Side>& sides) {
    const Side* main = &sides[0];

    for (const Side& side : sides)
        if (side.area > main->area * (1 + 1e-6))
            main = &side;

    return main;
}

/// The largest ring first. False unless there is one outline and else only holes.
inline bool sort_rings(Rings& rings) {
    std::stable_sort(rings.begin(), rings.end(), [](const Ring& a, const Ring& b) {
        return std::fabs(signed_area(a)) > std::fabs(signed_area(b));
    });
    return std::count_if(rings.begin(), rings.end(), [](const Ring& r) {
        return signed_area(r) > 0;
    }) == 1;
}

inline void set_frame(Shape& s, const Point3a& up) {
    s.z = up;
    s.x = cross(std::fabs(s.z[2]) < 0.9 ? Point3a{0, 0, 1} : Point3a{0, 1, 0}, s.z);
    unitize(s.x);
    s.y = cross(s.z, s.x);
}

/// A point in the frame of the plate; z is its height over the origin.
inline Pt flatten(const Shape& s, const Point3a& p, double& z) {
    const Point3a d = sub(p, s.origin);
    z = dot(d, s.z);

    return {dot(d, s.x), dot(d, s.y)};
}

/// Moves the plate so that the middle of its outline is its origin. `lists`: what lies in its
/// frame.
inline void move_origin(Shape& s, const Pt& to, std::initializer_list<Rings*> lists) {
    for (Rings* rings : lists)
        for (Ring& r : *rings)
            for (Pt& p : r)
                p = {p[0] - to[0], p[1] - to[1]};

    for (int k = 0; k < 3; k++)
        s.origin[k] += to[0] * s.x[k] + to[1] * s.y[k];
}

} // namespace on_core::plate_reading
