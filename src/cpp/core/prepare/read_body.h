// A body that is no plain plate, in the plane of its flat side: outline, and the edges that are
// seen from above.
#pragma once

#include "read_plate.h"
#include "../geometry/ring_index.h"

#include <complex>
#include <memory>
#include <numeric>
#include <utility>

namespace on_core::plate_reading {

/// The rings as seen from the other side.
inline Rings turned_over(const Rings& rings) {
    Rings out = rings;

    for (Ring& r : out) {
        for (Pt& p : r)
            p[0] = -p[0];

        std::reverse(r.begin(), r.end());
    }

    return out;
}

/// Lays the other side up. Back and front change places, x runs the other way.
inline void turn_over(Shape& s) {
    for (int k = 0; k < 3; k++) {
        s.origin[k] -= s.thickness * s.z[k];
        s.x[k] = -s.x[k];
        s.z[k] = -s.z[k];
    }

    std::swap(s.rings[1], s.rings[2]);
    std::swap(s.side[0], s.side[1]);
    s.side_z[0] = -s.thickness - std::exchange(s.side_z[1], -s.thickness - s.side_z[0]);

    for (Rings* rings : {&s.rings[0],
             &s.rings[1],
             &s.rings[2],
             &s.side[0],
             &s.side[1]})
        *rings = turned_over(*rings);

    for (std::vector<Shape::Line>* lines : {&s.lines, &s.marks})
        for (Shape::Line& l : *lines) {
            for (Pt& p : l.points)
                p[0] = -p[0];

            for (double& z : l.z)
                z = -s.thickness - z;
        }

    s.turned = !s.turned;
}

/// Changes its sign when the outline is mirrored and stays the same when it is turned or moved. 0 =
/// equal to its mirror image. Made of moments along the edges: with z = x + iy the integrals of z^p
/// conj(z)^q.
inline double handedness(const Rings& rings) {
    using Complex = std::complex<double>;
    Complex middle = 0;
    Complex m20 = 0;
    Complex m21 = 0;
    Complex m30 = 0;
    Complex m40 = 0;
    double all = 0;
    double spread = 0;
    const auto along = [&](const auto& add) {
        for (const Ring& r : rings)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                const Complex a(r[j][0], r[j][1]);
                const Complex b(r[i][0], r[i][1]);
                const double l = std::abs(b - a);
                add(0.5 * (a + b), l * 4 / 9); // Gauss, exact to the fifth power

                for (double t : {-1.0, 1.0})
                    add(0.5 * (a + b) + 0.5 * t * std::sqrt(0.6) * (b - a), l * 5 / 18);
            }
    };
    along([&](Complex z, double w) {
        middle += w * z;
        all += w;
    });

    if (!(all > 0))
        return 0;

    middle /= all;
    along([&](Complex z, double w) {
        spread += w * std::norm(z - middle);
    });
    const double size = std::sqrt(spread / all);
    along([&](Complex z, double w) {
        z = (z - middle) / size;
        w /= all;
        m20 += w * z * z;
        m21 += w * z * std::norm(z);
        m30 += w * z * z * z;
        m40 += w * z * z * z * z;
    });
    const Complex one = std::conj(m21);

    return (m20 * one * one).imag() + 0.7 * (m40 * std::conj(m20) * std::conj(m20)).imag() +
           0.4 * (m30 * one * one * one).imag();
}

/// In a mesh a round edge is a row of short lines, and the rims above each other are divided in
/// their own ways. bow: how far the round edge may bend away from its line, by the angle to the
/// next lines. Corners of more than 35 degrees are corners.
inline void bows(std::vector<Shape::Line>& lines, double tol) {
    struct End {
        Pt p;
        double z;
        int line;
        int way;
    };

    std::vector<End> ends;

    for (size_t i = 0; i < lines.size(); i++)
        for (int w = 0; w < 2; w++)
            if (lines[i].points.size() == 2)
                ends.push_back(
                    {lines[i].points[w],
                        lines[i].z[w],
                        static_cast<int>(i),
                        w}
                );

    std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) {
        return a.p[0] < b.p[0];
    });
    const auto away = [&](const End& e) {
        const Shape::Line& l = lines[e.line];
        return Point3a{l.points[1 - e.way][0] - l.points[e.way][0],
            l.points[1 - e.way][1] - l.points[e.way][1], l.z[1 - e.way] - l.z[e.way]};
    };

    for (size_t i = 0; i < ends.size(); i++)
        for (size_t k = i + 1; k < ends.size() && ends[k].p[0] - ends[i].p[0] <= tol; k++) {
            if (std::fabs(ends[k].p[1] - ends[i].p[1]) > tol ||
                std::fabs(ends[k].z - ends[i].z) > tol || ends[k].line == ends[i].line)
                continue;

            const Point3a a = away(ends[i]);
            const Point3a b = away(ends[k]);
            const double turn = std::acos(
                std::clamp(
                    -dot(a, b) / std::sqrt(std::max(1e-300, dot(a, a) * dot(b, b))), -1.0, 1.0
                )
            );

            if (turn > 0.6)
                continue;

            for (const auto& [line, d] : {std::pair{ends[i].line, a}, std::pair{ends[k].line, b}})
                lines[line].bow =
                    std::max(lines[line].bow, 0.5 * std::sqrt(dot(d, d)) * std::tan(turn / 4));
        }
}

/// Whether p lies within d of a line. Most lines are far away, which their box shows at once.
inline bool within(
    const Pt& p,
    const Pt& a,
    const Pt& b,
    double d
) {
    if (std::min(a[0], b[0]) - p[0] > d || p[0] - std::max(a[0], b[0]) > d ||
        std::min(a[1], b[1]) - p[1] > d || p[1] - std::max(a[1], b[1]) > d)
        return false;

    const double ux = b[0] - a[0];
    const double uy = b[1] - a[1];
    const double vx = p[0] - a[0];
    const double vy = p[1] - a[1];
    const double w = ux * ux + uy * uy;
    double f;

    if (w > 0)
        f = std::clamp((vx * ux + vy * uy) / w, 0.0, 1.0);
    else
        f = 0.0;

    const double x = vx - f * ux;
    const double y = vy - f * uy;

    return x * x + y * y <= d * d;
}

/// Whether points lie inside of rings and farther than d from every edge, for many points.
class Inner {
public:
    explicit Inner(const Rings& rings) {
        for (const Ring& r : rings) {
            Pt lo{BIG, BIG};
            Pt hi{-BIG, -BIG};

            for (const Pt& p : r)
                for (int k = 0; k < 2; k++) {
                    lo[k] = std::min(lo[k], p[k]);
                    hi[k] = std::max(hi[k], p[k]);
                }

            all_.push_back({RingIndex({static_cast<int>(r.size()), r[0].data()}), lo, hi});
        }
    }

    /// True when a point lies in the material and farther than d from every ring.
    bool deep(const Pt& p, double d) {
        bool inside = false;
        double edge;

        for (One& o : all_) {
            if (p[0] < o.lo[0] - d || p[1] < o.lo[1] - d || p[0] > o.hi[0] + d ||
                p[1] > o.hi[1] + d)
                continue;

            if (o.ring.distance(p[0], p[1], edge) <= d)
                return false;

            if (o.ring.inside(p[0], p[1]))
                inside = !inside;
        }

        return inside;
    }

private:
    /// A shape with its box.
    struct One {
        RingIndex ring;
        Pt lo;
        Pt hi;
    };

    std::vector<One> all_;
};

/// Tests the segments 1 to n - 1 of a line, first the one that fitted last and its neighbours:
/// points of a curve come one after the other.
template <class F>
inline bool walk(size_t n, size_t& last, const F& fits) {
    if (n < 2)
        return false;

    last = std::clamp<size_t>(last, 1, n - 1);

    for (size_t d = 0; d < n; d++) {
        if (last + d < n && fits(last + d)) {
            last += d;
            return true;
        }

        if (d > 0 && d < last && fits(last - d)) {
            last -= d;
            return true;
        }
    }

    return false;
}

/// A body in the plane of the side that is to lie up: outline of the whole, or of that side alone,
/// and the edges seen from above. Plain plates keep what read_plate says; only the side is chosen.
///
/// `way` in all functions: 1 = seen from above, -1 = from below.
class BodyReader {
public:
    BodyReader(
        const PlateSolid& solid_,
        const BodyInput& in_,
        double tol_,
        bool face_outline_
    )
        : solid(solid_), in(in_), tol(tol_), face_outline(face_outline_ && !in_.drawing) {
    }

    /// Reads the body: a plate where it is one, else its shape from above.
    Shape read() {
        std::vector<double> areas;
        sides = flat_sides(solid, tol, areas);
        Shape plate = read_plate(solid, tol);

        if (sides.empty())
            return plate;

        wanted = wanted_side();

        if (wanted)
            main = wanted;
        else
            main = biggest(sides);

        if ((in.has_point || in.has_normal) && !wanted)
            missed = BODY_SIDE_NOT_FOUND;
        else
            missed = 0;

        const bool is_flat =
            !in.drawing && is_plate(plate.state) && std::fabs(dot(plate.z, main->normal)) > 0.999;

        if (is_flat && plate.state == PLATE)
            return as_plate(plate); // slanted edges: there can be a countersink too

        lay_down();
        s.state = make_outline();

        if (s.state != PLATE)
            return s;

        read_lines();

        if (!in.drawing) {
            harmless[0] = faces_without_pocket(1);
            harmless[1] = faces_without_pocket(-1);
            measure_slant();
        }

        s.marks = seen(1);

        if (!in.drawing)
            below = seen(-1);

        if (is_flat && s.marks.empty() && below.empty()) {
            plate.slant = s.slant;
            return as_plate(plate);
        }

        finish();

        return s;
    }

private:
    /// A face in the plane of the body.
    struct Laid {
        Rings loops;
        std::vector<std::vector<Point3a>> rims; // the same with their heights
        double lean = 0; // cosine of the normals with the upright: the largest with its sign, and
        double least = 1;
        double up = 0; // the smallest; the largest of those that look up, and down
        double down = 0;
        Pt lo{BIG, BIG};
        Pt hi{-BIG, -BIG};
        double low = BIG;
        double high = -BIG;

        void reach_to(double z) {
            low = std::min(low, z);
            high = std::max(high, z);
        }
    };

    // ---- the side that lies up ----

    /// The side that was asked for: the direction fits, and the point is nearest to it. Without a
    /// point the biggest one.
    const Side* wanted_side() const {
        if (!in.has_point && !in.has_normal)
            return nullptr;

        const Side* found = nullptr;
        double best = BIG;

        for (const Side& side : sides) {
            if (in.has_normal && dot(side.normal, in.normal) < 0.999)
                continue;

            double away;

            if (in.has_point)
                away = distance_to(side);
            else
                away = -side.area;

            if (away >= best)
                continue;

            best = away;
            found = &side;
        }

        return found;
    }

    /// From the point that was given.
    double distance_to(const Side& side) const {
        Shape frame;
        frame.origin = side.origin;
        set_frame(frame, side.normal);
        double z;
        double unused;
        double away = BIG;
        const Pt p = flatten(frame, in.point, z);

        for (int f : side.faces) {
            Rings rings;

            for (const std::vector<std::array<double, 3>>& loop : solid[f].loops) {
                rings.emplace_back();

                for (const Point3a& q : loop)
                    rings.back().push_back(flatten(frame, q, unused));
            }

            bool inside;
            const double d = edge_distance(rings, p, inside);
            away = std::min(away, inside ? 0 : d);
        }

        return std::hypot(away, z);
    }

    /// What read_plate found, with the right side up.
    Shape as_plate(Shape& plate) const {
        const bool plain = plate.state == PLATE;

        if (plain)
            plate.side[0] = plate.rings[0];
        else
            plate.side[0] = plate.rings[1];

        if (plain)
            plate.side[1] = plate.rings[0];
        else
            plate.side[1] = plate.rings[2];

        plate.side_z[1] = -plate.thickness;
        plate.two_sided = plain && !wanted;
        bool turn;

        if (wanted)
            turn = dot(plate.z, main->normal) < 0;
        else
            turn = plain && handedness(plate.rings[0]) < -1e-7;

        if (turn)
            turn_over(plate);

        plate.flags = missed;

        return plate;
    }

    // ---- the body in the plane ----

    Pt put(const Point3a& p, double& z) const {
        return flatten(s, p, z);
    }

    /// Sets the frame with the highest point of the body at z = 0, and finds the faces in it.
    void lay_down() {
        s.origin = main->origin;
        set_frame(s, main->normal);
        s.drawing = in.drawing;
        double top = -BIG;
        double bottom = BIG;
        double z;
        const auto reach_to = [&](double height) {
            top = std::max(top, height);
            bottom = std::min(bottom, height);
        };
        laid.resize(solid.size());

        for (size_t f = 0; f < solid.size(); f++) {
            Laid& face = laid[f];

            for (const std::vector<std::array<double, 3>>& loop : solid[f].loops) {
                Ring r;
                face.rims.emplace_back();

                for (const Point3a& p : loop) {
                    const Pt q = put(p, z);
                    r.push_back(q);
                    face.rims.back().push_back({q[0], q[1], z});
                    reach_to(z);

                    for (int k = 0; k < 2; k++) {
                        reach = std::max(reach, std::fabs(q[k]));
                        face.lo[k] = std::min(face.lo[k], q[k]);
                        face.hi[k] = std::max(face.hi[k], q[k]);
                    }
                }

                if (r.size() >= 3)
                    face.loops.push_back(std::move(r));
            }

            if (!solid[f].planar)
                for (const Point3a& p : solid[f].points) {
                    put(p, z);
                    reach_to(z);
                }

            measure_lean(solid[f], face);
        }

        s.thickness = top - bottom;

        if (s.thickness <= tol)
            s.thickness = 0;

        for (int k = 0; k < 3; k++)
            s.origin[k] += top * s.z[k];

        for (size_t f = 0; f < solid.size(); f++) {
            for (std::vector<std::array<double, 3>>& rim : laid[f].rims)
                for (Point3a& p : rim)
                    laid[f].reach_to(p[2] -= top);

            if (!solid[f].planar)
                for (const Point3a& p : solid[f].points) {
                    put(p, z);
                    laid[f].reach_to(z);
                }
        }
    }

    /// Measures how far a face leans from upright.
    void measure_lean(const PlateFace& face, Laid& to) const {
        for (Point3a n : face.normals) {
            if (!unitize(n))
                continue;

            const double lean = dot(n, s.z);

            if (std::fabs(lean) > std::fabs(to.lean))
                to.lean = lean;

            to.up = std::max(to.up, lean);
            to.down = std::max(to.down, -lean);
            to.least = std::min(to.least, std::fabs(lean));
        }
    }

    /// The region a face covers seen from above.
    Paths64 region(size_t f) const {
        Paths64 loops = grid().paths(laid[f].loops);

        if (!solid[f].facets)
            return Clipper2Lib::Union(loops, Clipper2Lib::FillRule::EvenOdd);

        for (Path64& p : loops)
            if (Clipper2Lib::Area(p) < 0)
                std::reverse(p.begin(), p.end());

        return loops;
    }

    Grid grid() const {
        return Grid(reach, tol);
    }

    /// The outline of all faces from above. PLATE, or the state of what is none.
    int make_outline() {
        Paths64 all;

        for (size_t f = 0; f < solid.size(); f++) {
            if (std::fabs(laid[f].lean) * std::max(s.thickness, tol) <= 0.1 * tol)
                continue; // upright

            const Paths64 r = region(f);
            all.insert(all.end(), r.begin(), r.end());
        }

        whole = grid().join(all);
        body = grid().rings(whole);

        if (body.empty())
            return PLATE_NOT_FLAT;

        for (size_t f = 0; f < solid.size(); f++)
            if (!solid[f].planar && !solid[f].facets)
                for (const Point3a& p : solid[f].points) {
                    double z;
                    bool inside;

                    if (edge_distance(body, put(p, z), inside) > tol && !inside)
                        return PLATE_BULGED;
                }

        outline = std::make_unique<Inner>(body);

        return PLATE;
    }

    /// Reads the lines drawn on the body, with their heights.
    void read_lines() {
        for (size_t e = 0; e < in.edges.size(); e++) {
            Shape::Line l{static_cast<int>(e), {}, {}};

            for (const Point3a& p : in.edges[e]) {
                double z;
                l.points.push_back(put(p, z));
                l.z.push_back(z);
            }

            s.lines.push_back(std::move(l));
        }

        if (in.mesh)
            bows(s.lines, tol);
    }

    // ---- faces that are no pocket ----

    /// Does the border of face f pass the point?
    bool touches(size_t f, const Pt& p, double z) const {
        const Laid& c = laid[f];
        const double d = 2 * tol;

        if (p[0] < c.lo[0] - d || p[1] < c.lo[1] - d || p[0] > c.hi[0] + d || p[1] > c.hi[1] + d ||
            z < c.low - d || z > c.high + d)
            return false;

        for (const std::vector<std::array<double, 3>>& rim : c.rims)
            for (size_t i = 0, j = rim.size() - 1; i < rim.size(); j = i++) {
                const Point3a u = sub(rim[i], rim[j]);
                const Point3a v = sub({p[0], p[1], z}, rim[j]);
                const double w = dot(u, u);
                double t;

                if (w > 0)
                    t = std::clamp(dot(u, v) / w, 0.0, 1.0);
                else
                    t = 0.0;

                const Point3a away{v[0] - t * u[0], v[1] - t * u[1], v[2] - t * u[2]};

                if (dot(away, away) <= d * d)
                    return true;
            }

        return false;
    }

    /// Does the lowest edge of a face lie `there`, along at least half of the face? The end of a
    /// round groove is a short one.
    template <class There>
    bool ends(size_t f, int way, const There& there) const {
        const Laid& c = laid[f];
        double low;

        if (way > 0)
            low = c.low;
        else
            low = -c.high;

        double length = 0;

        for (const std::vector<std::array<double, 3>>& rim : c.rims)
            for (size_t i = 0, j = rim.size() - 1; i < rim.size(); j = i++)
                if (std::max(way * rim[i][2], way * rim[j][2]) <= low + tol &&
                    there(
                        Pt{0.5 * (rim[i][0] + rim[j][0]), 0.5 * (rim[i][1] + rim[j][1])},
                        0.5 * (rim[i][2] + rim[j][2])
                    ))
                    length += std::hypot(rim[i][0] - rim[j][0], rim[i][1] - rim[j][1]);

        return length >= 0.5 * std::max(c.hi[0] - c.lo[0], c.hi[1] - c.lo[1]);
    }

    /// Slanted, chamfered and rounded edges are no pockets: where only such faces and the flat
    /// sides meet, there is nothing to engrave. That is: the flat side itself, every face that
    /// reaches the far side, and a leaning face that ends at the outline, or on another one that
    /// does.
    std::vector<char> faces_without_pocket(int way) const {
        std::vector<char> found(solid.size(), 0);
        std::vector<size_t> leaning;
        std::vector<size_t> last;
        double near_side;

        if (way > 0)
            near_side = 0;
        else
            near_side = s.thickness;

        for (size_t f = 0; f < solid.size(); f++) {
            const Laid& c = laid[f];
            double high;

            if (way > 0)
                high = c.high;
            else
                high = -c.low;

            double low;

            if (way > 0)
                low = c.low;
            else
                low = -c.high;

            if (low <= near_side - s.thickness + tol || (solid[f].planar && low >= near_side - tol))
                found[f] = 1;

            if ((way > 0 ? c.up : c.down) * s.thickness > tol && high - low > tol)
                leaning.push_back(f);
        }

        Rings around;

        for (const Ring& r : body)
            if (signed_area(r) > 0)
                around.push_back(r);

        const auto at_outline = [&](const Pt& p, double) {
            bool inside;
            return edge_distance(around, p, inside) <= 2 * tol;
        };
        const auto on_last = [&](const Pt& p, double z) {
            return std::any_of(last.begin(), last.end(), [&](size_t g) {
                return touches(g, p, z);
            });
        };

        for (bool first = true; first || !last.empty(); first = false) {
            std::vector<size_t> now;
            std::vector<size_t> rest;

            for (size_t f : leaning)
                (first ? ends(f, way, at_outline) : ends(f, way, on_last)) ? now.push_back(f)
                                                                           : rest.push_back(f);

            for (size_t f : now)
                found[f] = 1;

            last = std::move(now);
            leaning = std::move(rest);
        }

        return found;
    }

    /// Do only such faces meet at the point, and more than one?
    bool on_harmless_edge(int way, const Pt& p, double z) const {
        if (in.drawing)
            return false;

        int met = 0;

        for (size_t f = 0; f < solid.size(); f++)
            if (touches(f, p, z)) {
                if (!harmless[way > 0 ? 0 : 1][f])
                    return false;

                met++;
            }

        return met > 1;
    }

    /// Finds the largest slant of an edge.
    void measure_slant() {
        for (size_t f = 0; f < solid.size(); f++) {
            const Laid& c = laid[f];

            if (!harmless[0][f] && !harmless[1][f])
                continue;

            if (std::fabs(c.lean) * s.thickness <= tol || c.high - c.low <= tol)
                continue;

            sloped = true;

            // A rounded edge has no angle, a small chamfer is not the edge.
            if (c.high - c.low >= 0.5 * s.thickness && std::fabs(c.lean) - c.least < 0.02)
                s.slant = std::max(s.slant, std::asin(std::min(1.0, std::fabs(c.lean))) * 180 / PI);
        }
    }

    // ---- the edges that are seen ----

    /// The lines, the highest first.
    std::vector<int> lines_by_height(int way) const {
        std::vector<double> heights;

        for (const Shape::Line& l : s.lines)
            heights.push_back(
                way * std::accumulate(l.z.begin(), l.z.end(), 0.0) / std::max<size_t>(1, l.z.size())
            );

        std::vector<int> order(s.lines.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return heights[a] > heights[b] + tol;
        });

        return order;
    }

    /// Is the middle of segment k inside the outline, under no higher flat face and at a pocket?
    bool is_open(const Shape::Line& l, size_t k, int way) {
        const Pt middle{0.5 * (l.points[k][0] + l.points[k - 1][0]),
            0.5 * (l.points[k][1] + l.points[k - 1][1])};
        const double z = way * 0.5 * (l.z[k] + l.z[k - 1]);

        if (!outline->deep(middle, 2 * tol + l.bow))
            return false;

        for (size_t f = 0; f < solid.size(); f++)
            if (covers(
                    f,
                    middle,
                    z,
                    way
                ))
                return false;

        return !on_harmless_edge(way, middle, way * z);
    }

    /// Does the flat face f lie over the point?
    bool covers(
        size_t f,
        const Pt& p,
        double z,
        int way
    ) {
        const Laid& c = laid[f];

        if (!solid[f].planar || way * c.lean < 0.01 || p[0] < c.lo[0] || p[1] < c.lo[1] ||
            p[0] > c.hi[0] || p[1] > c.hi[1])
            return false;

        double at;
        const Pt o = put(solid[f].loops[0][0], at);
        Point3a n = solid[f].normals[0];
        unitize(n);
        at -= (dot(n, s.x) * (p[0] - o[0]) + dot(n, s.y) * (p[1] - o[1])) / dot(n, s.z);

        if (way * at <= z + tol)
            return false;

        if (!inner[f])
            inner[f] = std::make_unique<Inner>(c.loops);

        return inner[f]->deep(p, 2 * tol);
    }

    /// Is the piece of line l there already? The upper and the lower edge of an upright wall look
    /// the same, and the upper one comes first.
    bool is_twice(
        const Shape::Line& piece, const Shape::Line& l, const std::vector<Shape::Line>& marks
    ) const {
        size_t last = 1;
        const auto on = [&](const Shape::Line& o, const Pt& p) {
            return walk(o.points.size(), last, [&](size_t k) {
                return within(
                    p,
                    o.points[k - 1],
                    o.points[k],
                    2 * tol + std::max(o.bow, l.bow)
                );
            });
        };
        const auto on_one = [&](const Pt& p) {
            return std::any_of(marks.begin(), marks.end(), [&](const Shape::Line& o) {
                return on(o, p);
            });
        };

        if (std::any_of(marks.begin(), marks.end(), [&](const Shape::Line& o) {
                return std::all_of(piece.points.begin(), piece.points.end(), [&](const Pt& p) {
                    return on(o, p);
                });
            }))
            return true;

        if (!(l.bow > 0) || piece.points.size() != 2)
            return false;

        // round edges of a mesh are divided in their own ways: five points, each on any of the
        // others
        const Pt& a = piece.points[0];
        const Pt& b = piece.points[1];

        for (int k = 0; k <= 4; k++)
            if (!on_one({a[0] + 0.25 * k * (b[0] - a[0]), a[1] + 0.25 * k * (b[1] - a[1])}))
                return false;

        return true;
    }

    /// The edges seen from above or from below: not on the outline and not under a higher flat
    /// face.
    std::vector<Shape::Line> seen(int way) {
        std::vector<Shape::Line> marks;
        inner.resize(solid.size());

        for (int i : lines_by_height(way)) {
            const Shape::Line& l = s.lines[i];
            const Shape::Line empty{l.edge, {}, {},
                l.bow};
            Shape::Line piece = empty;
            const auto close = [&] {
                if (open_length(piece.points) > 2 * tol && !is_twice(piece, l, marks)) {
                    if (piece.points.size() != l.points.size())
                        piece.edge = -1;

                    marks.push_back(piece);
                }

                piece = empty;
            };
            const auto add = [&](size_t k) {
                piece.points.push_back(l.points[k]);
                piece.z.push_back(l.z[k]);
            };

            for (size_t k = 1; k < l.points.size(); k++) {
                if (!is_open(l, k, way)) {
                    close();
                    continue;
                }

                if (piece.points.empty())
                    add(k - 1);

                add(k);
            }

            close();
        }

        return marks;
    }

    static double total_length(const std::vector<Shape::Line>& lines) {
        double sum = 0;

        for (const Shape::Line& l : lines)
            sum += open_length(l.points);

        return sum;
    }

    // ---- the part ----

    /// The biggest side that looks down.
    const Side* lower_side() const {
        const Side* found = nullptr;

        for (const Side& o : sides)
            if (dot(o.normal, s.z) < -0.999 && (!found || o.area > found->area * (1 + 1e-6)))
                found = &o;

        return found;
    }

    Paths64 outline_of(const Side& side) const {
        Paths64 all;

        for (int f : side.faces) {
            const Paths64 one = region(f);
            all.insert(all.end(), one.begin(), one.end());
        }

        return grid().join(all);
    }

    /// Writes the outline, the marks and the notes.
    void finish() {
        Paths64 flat[2]; // the flat sides above and below
        const Side* const both[2] = {main, lower_side()};

        for (int k = 0; k < 2; k++) {
            if (!both[k])
                continue;

            flat[k] = outline_of(*both[k]);
            s.side[k] = grid().rings(flat[k]);
            put(both[k]->origin, s.side_z[k]);
        }

        const bool may_turn = !wanted && !in.drawing && !flat[1].empty();
        const double upper = std::fabs(Clipper2Lib::Area(flat[0]));
        const double lower = std::fabs(Clipper2Lib::Area(flat[1]));
        s.two_sided = may_turn && s.marks.empty() && below.empty() && !sloped &&
                      std::fabs(upper - lower) <= 1e-6 * upper;
        const bool turn = may_turn && total_length(below) > total_length(s.marks) + tol;

        if (turn)
            std::swap(s.marks, below);

        s.flags = missed | (below.empty() || in.drawing ? 0 : BODY_MARKS_BELOW);

        s.rings[0] = body;

        if (face_outline)
            keep_side_only(flat[turn ? 1 : 0]);

        s.state = PLATE_NOT_FLAT;

        if (!sort_rings(s.rings[0]))
            return;

        Pt along;

        if (!wanted && !face_outline && !in.drawing &&
            least_width(s.rings[0][0], along) < s.thickness - tol) {
            s.state = PLATE_BAR;
            return;
        }

        for (const Ring& ring : s.rings[0])
            s.source.push_back(source_of(ring));

        move_to_middle();
        s.state = PLATE_BODY;

        if (turn || (s.two_sided && handedness(s.rings[0]) < -1e-7))
            turn_over(s);

        if (turn)
            s.turned = false;
    }

    /// The outline becomes the largest piece of the flat side without its holes, less what is open
    /// all the way through.
    void keep_side_only(const Paths64& side) {
        const auto largest =
            std::max_element(side.begin(), side.end(), [](const Path64& a, const Path64& b) {
                return Clipper2Lib::Area(a) < Clipper2Lib::Area(b);
            });
        s.rings[0] = grid().rings(
            grid().tidy(Clipper2Lib::Intersect({*largest}, whole, Clipper2Lib::FillRule::NonZero))
        );
        const auto outside = [&](const Shape::Line& l) {
            bool inside;
            const Pt p{
                0.5 * (l.points[0][0] + l.points[1][0]), 0.5 * (l.points[0][1] + l.points[1][1])};

            return edge_distance(s.rings[0], p, inside) <= 2 * tol || !inside;
        };
        s.marks.erase(std::remove_if(s.marks.begin(), s.marks.end(), outside), s.marks.end());
    }

    /// The level face and its loop that the ring is, or -1, -1.
    std::array<int, 2> source_of(const Ring& ring) const {
        for (size_t f = 0; f < solid.size(); f++) {
            if (!solid[f].planar || std::fabs(laid[f].lean) < 1 - 1e-9)
                continue;

            for (size_t l = 0; l < solid[f].loops.size(); l++) {
                if (solid[f].loops[l].size() < 3)
                    continue;

                Ring r;
                double z;

                for (const Point3a& p : solid[f].loops[l])
                    r.push_back(put(p, z));

                if (same_ring(ring, r, tol))
                    return {static_cast<int>(f), static_cast<int>(l)};
            }
        }

        return {-1, -1};
    }

    /// A drawing stays where it is.
    void move_to_middle() {
        Pt c;

        if (in.drawing)
            c = Pt{0, 0};
        else
            c = centroid(s.rings[0]);

        for (std::vector<Shape::Line>* lines : {&s.lines, &s.marks})
            for (Shape::Line& l : *lines)
                for (Pt& p : l.points)
                    p = {p[0] - c[0], p[1] - c[1]};

        move_origin(s, c, {&s.rings[0], &s.side[0], &s.side[1]});
    }

    const PlateSolid& solid;
    const BodyInput& in;
    const double tol;
    const bool face_outline;
    std::vector<Side> sides;
    const Side* wanted = nullptr; // the side that was asked for
    const Side* main = nullptr;   // the side that lies up
    int missed = 0;
    Shape s;
    std::vector<Laid> laid; // every face
    double reach = 0;       // the largest coordinate in the plane
    Paths64 whole;          // the outline of the body, and the same as rings
    Rings body;
    std::unique_ptr<Inner> outline;
    std::vector<std::unique_ptr<Inner>> inner; // of the faces, made when they are asked for
    std::vector<char> harmless[2];  // from above and from below: see faces_without_pocket
    bool sloped = false;            // some edges are slanted or rounded
    std::vector<Shape::Line> below; // the marks on the other side
};

inline Shape read_body(
    const PlateSolid& solid,
    const BodyInput& in,
    double tol,
    bool face_outline
) {
    return BodyReader(
        solid,
        in,
        tol,
        face_outline
    )
        .read();
}

} // namespace on_core::plate_reading
