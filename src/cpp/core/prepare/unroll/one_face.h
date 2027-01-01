// One face: its loops laid flat with as many points as the tolerance needs, and how exact that is.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <vector>

#include "../../geometry/ring_math.h"
#include "flat_rings.h"

namespace on_core::unrolling {

struct Sample {
    double u = 0;
    double v = 0;
    Flat flat;
};

/// A loop with points added until straight lines between them are close enough to the flat curve.
struct FlatLoop {
    std::vector<Sample> samples;
    std::vector<int> vertex_at; // sample of every point of the input loop
    Ring fine;                  // the samples and three more points on every chord: for measuring
    double gap = 0; // what the chain of paths round the loop misses when it is back at the start

    Ring ring() const {
        Ring out;

        for (const Sample& s : samples)
            out.push_back({s.flat.x, s.flat.y});

        return out;
    }
};

/// The tolerances of one call.
struct Limits {
    double tolerance; // scale: model units to the grid of Clipper2
    double join;
    double curvature;
    double scale;
};

/// A face with everything computed from it.
struct Work {
    bool usable = false; // the input could be read
    NurbsSurface surface;
    std::vector<ParameterLoop> loops; // in the parameter plane, inside the domain
    double base_u = 0;                // the point all paths start from; flat (0, 0)
    double base_v = 0;
    std::vector<FlatLoop> flat;
    UnrollFaceReport report;
    Move move; // from the face's own flat picture to where its part lies

    /// Per loop and per edge of the input loop: its points where the part lies, both ends included.
    /// An edge that is a crease takes the points of the neighbour, so that the two faces meet
    /// exactly.
    std::vector<std::vector<Ring>> pieces;
};

inline V3 v3(const Point3a& p) {
    return {p[0], p[1], p[2]};
}

/// A planar face as a plane patch, its loops in the coordinates of the plane. The normal follows
/// the outer loop (Newell), so that the loop stays counter-clockwise when flat.
inline bool read_planar(const UnrollFace& face, double flat_within, Work& work) {
    const std::vector<Point3a>& outer = face.loops[0];
    V3 normal;
    V3 middle;

    for (size_t i = 0, j = outer.size() - 1; i < outer.size(); j = i++) {
        const V3 a = v3(outer[j]);
        const V3 b = v3(outer[i]);
        normal = normal + V3{(a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x),
                              (a.x - b.x) * (a.y + b.y)};
        middle = middle + b * (1.0 / outer.size());
    }

    V3 far;

    for (const Point3a& p : outer)
        if (norm(v3(p) - middle) > norm(far))
            far = v3(p) - middle;

    if (!(norm(normal) > 0) || !(norm(far) > 0))
        return false;

    normal = normal * (1.0 / norm(normal));
    V3 x = far - normal * dot(far, normal);
    x = x * (1.0 / norm(x));
    const V3 y = cross(normal, x);
    Box box;

    for (const std::vector<std::array<double, 3>>& loop : face.loops) {
        ParameterLoop flat;

        for (const Point3a& p : loop) {
            const V3 d = v3(p) - middle;

            if (std::fabs(dot(d, normal)) > flat_within)
                return false;

            flat.push_back({dot(d, x), dot(d, y)});
            box.add(flat.back());
        }

        work.loops.push_back(std::move(flat));
    }

    work.surface = plane_patch(
        middle,
        x,
        y,
        box.x0,
        box.x1,
        box.y0,
        box.y1
    );

    return work.surface.valid();
}

/// Reads a curved face; false when it is unusable.
inline bool read_curved(const UnrollFace& face, Work& work) {
    if (!face.surface.valid())
        return false;

    work.surface = face.surface;

    for (const std::vector<std::array<double, 3>>& loop : face.loops) {
        ParameterLoop inside;

        for (const Point3a& p : loop)
            inside.push_back(
                {std::clamp(p[0], work.surface.u0(), work.surface.u1()),
                    std::clamp(p[1], work.surface.v0(), work.surface.v1())}
            );

        work.loops.push_back(std::move(inside));
    }

    return true;
}

/// Reads a face and refuses numbers that cannot be right.
inline Work read_face(const UnrollFace& face, double flat_within) {
    Work work;
    bool numbers = !face.loops.empty();

    for (const std::vector<std::array<double, 3>>& loop : face.loops) {
        numbers = numbers && loop.size() >= 3;

        for (const Point3a& p : loop)
            numbers = numbers && std::isfinite(p[0] + p[1] + p[2]);
    }

    work.usable =
        numbers && (face.planar ? read_planar(face, flat_within, work) : read_curved(face, work));

    if (work.usable)
        work.report.size = work.surface.size();

    return work;
}

/// True when a point of the parameter plane lies in the face.
inline bool inside_loops(const std::vector<ParameterLoop>& loops, double u, double v) {
    bool inside = false;

    for (const ParameterLoop& loop : loops)
        for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++)
            if ((loop[j][1] > v) != (loop[i][1] > v) &&
                u < loop[j][0] +
                        (loop[i][0] - loop[j][0]) * (v - loop[j][1]) / (loop[i][1] - loop[j][1]))
                inside = !inside;

    return inside;
}

inline bool on_knot(const std::vector<double>& knots, double value) {
    return std::binary_search(knots.begin(), knots.end(), value);
}

/// A point inside the trimmed region: on the widest stretch of a parameter line across it, and on
/// no knot line, where a face may be folded and the frame has two values.
inline Point2a point_inside(const NurbsSurface& surface, const std::vector<ParameterLoop>& loops) {
    double low = std::numeric_limits<double>::max();
    double high = -low;

    for (const std::array<double, 2>& p : loops[0]) {
        low = std::min(low, p[1]);
        high = std::max(high, p[1]);
    }

    const double SHARES[5] = {0.5,
        0.382,
        0.618,
        0.25,
        0.75}; // several places: the first may lie on an edge or a knot
    Point2a best = loops[0][0];
    double widest = -1;

    for (double share : SHARES) {
        const double v = low + share * (high - low);

        if (on_knot(surface.knots_v, v))
            continue;

        std::vector<double> us;

        for (const ParameterLoop& loop : loops)
            for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++)
                if ((loop[j][1] > v) != (loop[i][1] > v))
                    us.push_back(
                        loop[j][0] +
                        (loop[i][0] - loop[j][0]) * (v - loop[j][1]) / (loop[i][1] - loop[j][1])
                    );

        std::sort(us.begin(), us.end());

        for (size_t i = 0; i + 1 < us.size(); i += 2)
            if (us[i + 1] - us[i] > widest) {
                widest = us[i + 1] - us[i];

                for (double along : SHARES) {
                    best = {us[i] + along * (us[i + 1] - us[i]), v};

                    if (!on_knot(surface.knots_u, best[0]))
                        break;
                }
            }

        if (widest > 0)
            break;
    }

    return best;
}

/// The flat place of a parameter point: straight from the base point. Where that path does not
/// settle (it may leave the trimmed region and meet a singular point of the surface), along the
/// loop from a sample already known.
inline bool flat_sample(
    const Work& work,
    const FlatMap& map,
    double u,
    double v,
    const Sample* known,
    Sample& out
) {
    out = {u, v, Flat{}};

    if (map.advance(
            work.base_u,
            work.base_v,
            u,
            v,
            out.flat
        ))
        return true;

    if (!known)
        return false;

    out.flat = known->flat;

    return map.advance(
        known->u,
        known->v,
        u,
        v,
        out.flat
    );
}

/// The same for a point between two samples of an edge: from the sample before it, a short path
/// that costs little. `near` allows a sixteenth of the error of a path from the base point, because
/// a sample is reached over a chain of at most as many such steps as the edge is halved.
inline bool flat_between(
    const Work& work,
    const FlatMap& map,
    const FlatMap& near,
    const Sample& from,
    double u,
    double v,
    Sample& out
) {
    out = {u, v, from.flat};
    // On a knot line the frame may have two directions, and the sample holds the one of the side it
    // was reached from.
    const NurbsSurface& f = work.surface;
    const bool two_sided = (from.u > f.u0() && from.u < f.u1() && on_knot(f.knots_u, from.u)) ||
                           (from.v > f.v0() && from.v < f.v1() && on_knot(f.knots_v, from.v));

    if (!two_sided && near.advance(
                          from.u,
                          from.v,
                          u,
                          v,
                          out.flat
                      ))
        return true;

    out.flat = Flat{};

    return map.advance(
        work.base_u,
        work.base_v,
        u,
        v,
        out.flat
    );
}

inline double off_chord(const Sample& p, const Sample& a, const Sample& b) {
    return dist_to_segment(
        p.flat.x,
        p.flat.y,
        a.flat.x,
        a.flat.y,
        b.flat.x,
        b.flat.y
    );
}

inline const int HALVINGS = 14; // of an edge of a loop: 16384 chords at most

/// Paths from the base point, and short paths along the loops: from corner to corner (`along`), and
/// between neighbours on an edge (`near`: each of the three probes of a piece and each halving adds
/// one). The short paths are so much finer that a whole chain of them stays below the error of one
/// far path.
struct Maps {
    FlatMap far;
    FlatMap along;
    FlatMap near;

    Maps(const NurbsSurface& surface, double path_tolerance, size_t longest_loop)
        : far(surface, path_tolerance),
          along(
              surface, path_tolerance / static_cast<double>(std::max<size_t>(longest_loop, 1)),
              MIN_SINE
          ),
          near(surface, path_tolerance / (16 * (HALVINGS + 1)), MIN_SINE) {
    }

    static constexpr double MIN_SINE =
        0.01; // half a degree between Su and Sv: below it short paths give way to far ones
};

/// The flat curve of a piece of an edge as a polynomial of degree four through its two ends and
/// three probes. Evaluating it costs nothing next to a path over the surface.
struct Arc {
    const Sample* node[5]; // at t = 0, 1/4, 1/2, 3/4, 1

    /// The point at t between the five known ones.
    Sample at(double t) const {
        Sample out{node[0]->u + t * (node[4]->u - node[0]->u),
            node[0]->v + t * (node[4]->v - node[0]->v), Flat{}};

        for (int i = 0; i < 5; i++) {
            double weight = 1.0;

            for (int j = 0; j < 5; j++)
                if (j != i)
                    weight *= (4 * t - j) / (i - j);

            out.flat.theta += weight * node[i]->flat.theta;
            out.flat.x += weight * node[i]->flat.x;
            out.flat.y += weight * node[i]->flat.y;
        }

        return out;
    }

    /// How far the polynomial of degree three through the ends and the outer probes misses the
    /// middle probe. The polynomial of degree four is closer to the curve than that, as long as the
    /// curve is smooth.
    double doubt() const {
        const auto miss = [&](double Flat::* c) {
            return (node[1]->flat.*c + node[3]->flat.*c) * (2.0 / 3) -
                   (node[0]->flat.*c + node[4]->flat.*c) / 6 - node[2]->flat.*c;
        };
        return std::hypot(miss(&Flat::x), miss(&Flat::y));
    }
};

inline bool knot_between(const std::vector<double>& knots, double a, double b) {
    for (double k : knots)
        if (k > std::min(a, b) && k < std::max(a, b))
            return true;

    return false;
}

/// Adds samples between a and b until the flat curve stays within `within` of the chords. Three
/// probes per chord, so that a curve that crosses its chord in the middle is not taken for
/// straight. `place(from, t, out)` gives the sample at t between a and b, coming from a sample
/// before it.
template <class Place>
bool add_chords(
    const Place& place,
    const Sample& a,
    const Sample& b,
    double t0,
    double t1,
    double within,
    int depth,
    FlatLoop& out
) {
    Sample probe[3];
    bool straight = true;

    for (int k = 0; k < 3; k++) {
        if (!place(k ? probe[k - 1] : a, t0 + 0.25 * (k + 1) * (t1 - t0), probe[k]))
            return false;

        straight = straight && off_chord(probe[k], a, b) <= within;
    }

    if (straight || depth >= HALVINGS) {
        for (const Sample& p : probe)
            out.fine.push_back({p.flat.x, p.flat.y});

        return true;
    }

    const double mid = 0.5 * (t0 + t1);

    if (!add_chords(
            place,
            a,
            probe[1],
            t0,
            mid,
            within,
            depth + 1,
            out
        ))
        return false;

    out.samples.push_back(probe[1]);
    out.fine.push_back({probe[1].flat.x, probe[1].flat.y});

    return add_chords(
        place,
        probe[1],
        b,
        mid,
        t1,
        within,
        depth + 1,
        out
    );
}

/// The samples of one edge of a loop. Paths over the surface are followed only until the flat curve
/// between two of them is known as a polynomial; the chords are then cut from that.
inline bool refine_edge(
    const Work& work,
    const Maps& maps,
    const Sample& a,
    const Sample& b,
    double within,
    int depth,
    FlatLoop& out
) {
    const double FIT = 0.125; // of `within` for the polynomial, the rest for the chords
    const double chord = (1 - FIT) * within;
    Sample probe[3];
    bool straight = true;

    for (int k = 0; k < 3; k++) {
        const double t = 0.25 * (k + 1);

        if (!flat_between(
                work,
                maps.far,
                maps.near,
                k ? probe[k - 1] : a,
                a.u + t * (b.u - a.u),
                a.v + t * (b.v - a.v),
                probe[k]
            ))
            return false;

        straight = straight && off_chord(probe[k], a, b) <= chord;
    }

    if (straight || depth >= HALVINGS) {
        for (const Sample& p : probe)
            out.fine.push_back({p.flat.x, p.flat.y});

        return true;
    }

    const Arc arc{{&a,
        &probe[0],
        &probe[1],
        &probe[2],
        &b}};
    // between knot lines the surface, and with it the flat curve, is as smooth as the polynomial
    // needs
    const bool smooth = !knot_between(work.surface.knots_u, a.u, b.u) &&
                        !knot_between(work.surface.knots_v, a.v, b.v);

    if (smooth && arc.doubt() <= FIT * within) {
        const auto on_arc = [&](const Sample&, double t, Sample& at) {
            at = arc.at(t);
            return true;
        };
        return add_chords(
            on_arc,
            a,
            b,
            0.0,
            1.0,
            chord,
            depth,
            out
        );
    }

    if (!refine_edge(
            work,
            maps,
            a,
            probe[1],
            within,
            depth + 1,
            out
        ))
        return false;

    out.samples.push_back(probe[1]);
    out.fine.push_back({probe[1].flat.x, probe[1].flat.y});

    return refine_edge(
        work,
        maps,
        probe[1],
        b,
        within,
        depth + 1,
        out
    );
}

/// Lays one loop flat, with as many points as the tolerance needs.
inline bool flatten_loop(
    const Work& work,
    const Maps& maps,
    const ParameterLoop& loop,
    double within,
    FlatLoop& out
) {
    std::vector<Sample> corners(loop.size());

    for (size_t i = 0; i < loop.size(); i++)
        if (!(i ? flat_between(
                      work,
                      maps.far,
                      maps.along,
                      corners[i - 1],
                      loop[i][0],
                      loop[i][1],
                      corners[i]
                  )
                : flat_sample(
                      work,
                      maps.far,
                      loop[i][0],
                      loop[i][1],
                      nullptr,
                      corners[i]
                  )))
            return false;

    // Round the loop and back at the first corner: what is missing there is an error of the flat
    // picture.
    Sample back;

    if (!flat_between(
            work,
            maps.far,
            maps.along,
            corners.back(),
            loop[0][0],
            loop[0][1],
            back
        ))
        return false;

    out.gap = std::hypot(back.flat.x - corners[0].flat.x, back.flat.y - corners[0].flat.y);

    for (size_t i = 0; i < loop.size(); i++) {
        out.vertex_at.push_back(static_cast<int>(out.samples.size()));
        out.samples.push_back(corners[i]);
        out.fine.push_back({corners[i].flat.x, corners[i].flat.y});

        if (!refine_edge(
                work,
                maps,
                corners[i],
                corners[(i + 1) % loop.size()],
                within,
                0,
                out
            ))
            return false;
    }

    return true;
}

/// How far the flat picture depends on the path: some samples again, along u first and then along
/// v.
inline double closure_error(const Work& work, const FlatMap& map) {
    const int PROBES = 24; // spread over the loops; the worst of them is reported
    size_t total = 0;

    for (const FlatLoop& loop : work.flat)
        total += loop.samples.size();

    const size_t stride = std::max<size_t>(1, total / PROBES);
    double worst = 0;
    size_t index = 0;

    for (const FlatLoop& loop : work.flat)
        for (const Sample& s : loop.samples) {
            if (index++ % stride || on_knot(work.surface.knots_u, s.u))
                continue; // the second leg would run along a knot line

            Flat other;

            if (map.advance(
                    work.base_u,
                    work.base_v,
                    s.u,
                    work.base_v,
                    other
                ) &&
                map.advance(
                    s.u,
                    work.base_v,
                    s.u,
                    s.v,
                    other
                ))
                worst = std::max(worst, std::hypot(other.x - s.flat.x, other.y - s.flat.y));
        }

    return worst;
}

/// Flat length of every loop against its length in space, relative; the worst loop.
inline double length_error(const Work& work, const FlatMap& map) {
    double worst = 0;

    for (size_t l = 0; l < work.loops.size(); l++) {
        const ParameterLoop& loop = work.loops[l];
        double space = 0;

        for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++)
            space += map.length(
                loop[j][0],
                loop[j][1],
                loop[i][0],
                loop[i][1]
            );

        if (space > 0)
            worst = std::max(worst, std::fabs(closed_length(work.flat[l].fine) - space) / space);
    }

    return worst;
}

inline double flat_area(const Work& work) {
    double area = 0;

    for (size_t l = 0; l < work.flat.size(); l++)
        area += (l ? -1.0 : 1.0) * std::fabs(signed_area(work.flat[l].fine));

    return area;
}

inline bool laid_flat(const UnrollFaceReport& report) {
    return report.state == UNROLLED || report.state == UNROLLED_NEARLY;
}

/// Exact: lengths and area are those of the face, and the total curvature is within its limit or
/// the picture does not depend on the way. Up to NEARLY a face is laid flat too, but marked,
/// because modelled surfaces are often not exact. Beyond, refused.
inline int judged(const Work& work, const Limits& limits) {
    const double CLOSURE = 1e-4; // of the size of the face: a tenth of a millimetre per metre
    // 1 % in length or area: what sheet material takes up when it is bent, and far below a sphere
    // (tens of percent) or a saddle (several)
    const double NEARLY = 0.01;
    const UnrollFaceReport& report = work.report;
    double outline = 0;

    for (const FlatLoop& loop : work.flat)
        outline += closed_length(loop.fine);

    // On a small face the tolerance of the outline alone is a visible share of its length and area:
    // that is not distortion. An outline that is off by the tolerance changes the area by the
    // tolerance times its length.
    const double length_share = limits.tolerance / report.size;
    const double area_share = limits.tolerance * outline / report.area;
    const bool distorted = report.length_error > limits.curvature + length_share ||
                           report.area_error > limits.curvature + area_share;
    const bool curved = report.total_curvature > limits.curvature;
    const bool bent_twice =
        curved && report.closure > std::max(limits.tolerance, CLOSURE * report.size);

    if (!distorted && !bent_twice)
        return UNROLLED;

    if (std::max(
            {report.length_error - length_share, report.area_error - area_share,
                report.closure / report.size}
        ) <= NEARLY)
        return UNROLLED_NEARLY;

    if (curved)
        return UNROLL_DOUBLE_CURVED;

    return UNROLL_SINGULAR;
}

/// Measures the face and lays it flat.
inline void develop(Work& work, const Limits& limits) {
    UnrollFaceReport& report = work.report;
    work.flat.clear();
    const RegionMeasure measure = measure_region(work.surface, work.loops);
    report.area = measure.area;
    report.total_curvature = measure.total_curvature;
    report.ruling_bend = measure.ruling_bend;
    report.state = UNROLL_BAD_FACE;

    if (!(measure.area > 0) || !std::isfinite(measure.area + measure.total_curvature))
        return;

    const Point2a base = point_inside(work.surface, work.loops);
    work.base_u = base[0];
    work.base_v = base[1];
    size_t longest = 0;

    for (const ParameterLoop& loop : work.loops)
        longest = std::max(longest, loop.size());

    const Maps maps(
        work.surface, 0.03 * limits.tolerance, longest
    ); // a tenth for the three kinds of paths; the rest for the chords
    const FlatMap& map = maps.far;
    report.state = UNROLL_SINGULAR;

    for (const ParameterLoop& loop : work.loops) {
        work.flat.emplace_back();

        if (!flatten_loop(
                work,
                maps,
                loop,
                0.4 * limits.tolerance,
                work.flat.back()
            ))
            return;
    }

    report.closure = closure_error(work, map);

    for (const FlatLoop& loop : work.flat)
        report.closure = std::max(report.closure, loop.gap);

    report.length_error = length_error(work, map);
    report.area_error = std::fabs(flat_area(work) - measure.area) / measure.area;
    report.state = judged(work, limits);
}

} // namespace on_core::unrolling
