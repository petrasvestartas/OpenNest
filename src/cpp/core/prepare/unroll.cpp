#include "unroll.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>

#include "clipper2/clipper.h"
#include "../geometry/ring_math.h"
#include "surface_develop.h"

namespace on_core {
namespace {

using Ring = std::vector<Point2a>;

using Clipper2Lib::Path64;

using Clipper2Lib::Paths64;

// ---- flat geometry ------------------------------------------------------------------------------

/// A rigid move in the plane, with a turn-over first when `mirror` is set.
struct Move {
    double c = 1;
    double s = 0;
    double tx = 0;
    double ty = 0;
    bool mirror = false;

    Point2a operator()(const Point2a& p) const {
        double y;

        if (mirror)
            y = -p[1];
        else
            y = p[1];

        return {c * p[0] - s * y + tx, s * p[0] + c * y + ty};
    }
};

double distance(const Point2a& a, const Point2a& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1]);
}

double signed_area(const Ring& r) {
    double a = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        a += r[j][0] * r[i][1] - r[i][0] * r[j][1];

    return 0.5 * a;
}

double open_length(const Ring& line) {
    double l = 0;

    for (size_t i = 1; i < line.size(); i++)
        l += distance(line[i - 1], line[i]);

    return l;
}

double closed_length(const Ring& ring) {
    if (ring.empty())
        return 0.0;

    return open_length(ring) + distance(ring.back(), ring.front());
}

/// `count` points at equal steps of length along an open polyline.
Ring at_equal_steps(const Ring& line, int count) {
    Ring out;
    const double total = open_length(line);
    size_t segment = 1;
    double before = 0; // length up to the start of the segment

    for (int k = 0; k < count; k++) {
        const double want = total * k / (count - 1);

        while (segment + 1 < line.size() &&
               before + distance(line[segment - 1], line[segment]) < want) {
            before += distance(line[segment - 1], line[segment]);
            segment++;
        }

        const double step = distance(line[segment - 1], line[segment]);
        double t;

        if (step > 0)
            t = std::clamp((want - before) / step, 0.0, 1.0);
        else
            t = 0.0;

        out.push_back(
            {line[segment - 1][0] + t * (line[segment][0] - line[segment - 1][0]),
                line[segment - 1][1] + t * (line[segment][1] - line[segment - 1][1])}
        );
    }

    return out;
}

/// Largest distance between two polylines, compared at equal shares of their lengths.
double apart(const Ring& a, const Ring& b) {
    const int PROBES = 33; // a crease that agrees at 33 places along it agrees
    const Ring pa = at_equal_steps(a, PROBES);
    const Ring pb = at_equal_steps(b, PROBES);
    double worst = 0;

    for (int k = 0; k < PROBES; k++)
        worst = std::max(worst, distance(pa[k], pb[k]));

    return worst;
}

/// Douglas-Peucker on an open polyline: both ends stay.
Ring thinned_line(const Ring& line, double eps) {
    if (line.size() < 3)
        return line;

    std::vector<char> keep(line.size(), 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<size_t, size_t>> spans{{0, line.size() - 1}};

    while (!spans.empty()) {
        const auto [a, b] = spans.back();
        spans.pop_back();
        double worst = -1;
        size_t at = a;

        for (size_t i = a + 1; i < b; i++) {
            const double d = dist_to_segment(
                line[i][0],
                line[i][1],
                line[a][0],
                line[a][1],
                line[b][0],
                line[b][1]
            );

            if (d > worst) {
                worst = d;
                at = i;
            }
        }

        if (worst > eps) {
            keep[at] = 1;
            spans.emplace_back(a, at);
            spans.emplace_back(at, b);
        }
    }

    Ring out;

    for (size_t i = 0; i < line.size(); i++)
        if (keep[i])
            out.push_back(line[i]);

    return out;
}

/// Douglas-Peucker on a ring whose first point is `start`: the places in the ring of the points
/// that stay.
std::vector<size_t> kept_from(const Ring& ring, size_t start, double eps) {
    std::vector<double> xy;

    for (size_t i = 0; i < ring.size(); i++) {
        const Point2a& p = ring[(start + i) % ring.size()];
        xy.insert(xy.end(), {p[0], p[1]});
    }

    std::vector<size_t> kept;

    for (int i : rdp_ring(RingView{static_cast<int>(ring.size()), xy.data()}, eps, nullptr))
        kept.push_back((start + i) % ring.size());

    return kept;
}

/// As few points as eps allows. Douglas-Peucker always keeps its first point, which may lie in the
/// middle of a straight edge; so it runs again on the whole ring, from a point the first run kept
/// for its distance.
Ring thinned_ring(const Ring& ring, double eps) {
    std::vector<size_t> kept = kept_from(ring, 0, eps);

    if (kept.size() > 3)
        kept = kept_from(ring, kept[kept.size() / 2], eps);

    Ring out;

    for (size_t i : kept)
        out.push_back(ring[i]);

    return out;
}

/// Makes a ring run counter-clockwise (or clockwise).
void turn_ring(Ring& ring, bool counter_clockwise) {
    if ((signed_area(ring) > 0) != counter_clockwise)
        std::reverse(ring.begin(), ring.end());
}

// ---- overlap and union on a grid (Clipper2 works on whole numbers) ------------------------------

Paths64 on_grid(const std::vector<Ring>& rings, double scale) {
    Paths64 out;

    for (const Ring& ring : rings) {
        Path64 path;

        for (const Point2a& p : ring)
            path.emplace_back(
                static_cast<int64_t>(std::llround(p[0] * scale)),
                static_cast<int64_t>(std::llround(p[1] * scale))
            );

        out.push_back(std::move(path));
    }

    return out;
}

/// Area two regions share. Rings: outline and holes of one face each.
double shared_area(const std::vector<Ring>& a, const std::vector<Ring>& b, double scale) {
    const Paths64 both = Clipper2Lib::Intersect(
        on_grid(a, scale), on_grid(b, scale), Clipper2Lib::FillRule::EvenOdd
    );
    return std::fabs(Clipper2Lib::Area(both)) / (scale * scale);
}

/// Axis-parallel box, empty at the start.
struct Box {
    double x0 = std::numeric_limits<double>::max();
    double y0 = x0;
    double x1 = -x0;
    double y1 = -x0;

    void add(const Point2a& p) {
        x0 = std::min(x0, p[0]);
        x1 = std::max(x1, p[0]);
        y0 = std::min(y0, p[1]);
        y1 = std::max(y1, p[1]);
    }

    bool apart_from(const Box& o) const {
        return x1 < o.x0 || o.x1 < x0 || y1 < o.y0 || o.y1 < y0;
    }
};

Box box_of(const std::vector<Ring>& rings) {
    Box box;

    for (const Ring& ring : rings)
        for (const Point2a& p : ring)
            box.add(p);

    return box;
}

// ---- one face -----------------------------------------------------------------------------------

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

V3 v3(const Point3a& p) {
    return {p[0], p[1], p[2]};
}

/// A planar face as a plane patch, its loops in the coordinates of the plane. The normal follows
/// the outer loop (Newell), so that the loop stays counter-clockwise when flat.
bool read_planar(const UnrollFace& face, double flat_within, Work& work) {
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
bool read_curved(const UnrollFace& face, Work& work) {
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
Work read_face(const UnrollFace& face, double flat_within) {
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
bool inside_loops(const std::vector<ParameterLoop>& loops, double u, double v) {
    bool inside = false;

    for (const ParameterLoop& loop : loops)
        for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++)
            if ((loop[j][1] > v) != (loop[i][1] > v) &&
                u < loop[j][0] +
                        (loop[i][0] - loop[j][0]) * (v - loop[j][1]) / (loop[i][1] - loop[j][1]))
                inside = !inside;

    return inside;
}

bool on_knot(const std::vector<double>& knots, double value) {
    return std::binary_search(knots.begin(), knots.end(), value);
}

/// A point inside the trimmed region: on the widest stretch of a parameter line across it, and on
/// no knot line, where a face may be folded and the frame has two values.
Point2a point_inside(const NurbsSurface& surface, const std::vector<ParameterLoop>& loops) {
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
bool flat_sample(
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
bool flat_between(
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

double off_chord(const Sample& p, const Sample& a, const Sample& b) {
    return dist_to_segment(
        p.flat.x,
        p.flat.y,
        a.flat.x,
        a.flat.y,
        b.flat.x,
        b.flat.y
    );
}

const int HALVINGS = 14; // of an edge of a loop: 16384 chords at most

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

bool knot_between(const std::vector<double>& knots, double a, double b) {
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
bool refine_edge(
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
bool flatten_loop(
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
double closure_error(const Work& work, const FlatMap& map) {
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
double length_error(const Work& work, const FlatMap& map) {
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

double flat_area(const Work& work) {
    double area = 0;

    for (size_t l = 0; l < work.flat.size(); l++)
        area += (l ? -1.0 : 1.0) * std::fabs(signed_area(work.flat[l].fine));

    return area;
}

bool laid_flat(const UnrollFaceReport& report) {
    return report.state == UNROLLED || report.state == UNROLLED_NEARLY;
}

/// Exact: lengths and area are those of the face, and the total curvature is within its limit or
/// the picture does not depend on the way. Up to NEARLY a face is laid flat too, but marked,
/// because modelled surfaces are often not exact. Beyond, refused.
int judged(const Work& work, const Limits& limits) {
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
void develop(Work& work, const Limits& limits) {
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

// ---- joints -------------------------------------------------------------------------------------

struct Run {
    int face;
    int loop;
    int first;
    int count;
};

/// True when the edges of a joint exist in the flat pattern.
bool run_exists(const std::vector<Work>& works, const Run& r) {
    if (r.face < 0 || r.face >= static_cast<int>(works.size()))
        return false;

    const Work& w = works[r.face];

    if (!laid_flat(w.report) || r.loop < 0 || r.loop >= static_cast<int>(w.flat.size()))
        return false;

    const int n = static_cast<int>(w.loops[r.loop].size());

    return r.first >= 0 && r.first < n && r.count >= 2 && r.count <= n + 1;
}

/// The samples of a run, in the order of the loop.
std::vector<Sample> run_samples(const Work& work, const Run& r) {
    const FlatLoop& loop = work.flat[r.loop];
    const int n = static_cast<int>(loop.vertex_at.size());
    const int total = static_cast<int>(loop.samples.size());
    const int from = loop.vertex_at[r.first];
    const int to = loop.vertex_at[(r.first + r.count - 1) % n];
    std::vector<Sample> out{loop.samples[from]};

    for (int i = (from + 1) % total;; i = (i + 1) % total) {
        out.push_back(loop.samples[i]);

        if (i == to)
            break;
    }

    return out;
}

Ring flat_of(const std::vector<Sample>& samples, const Move& move) {
    Ring out;

    for (const Sample& s : samples)
        out.push_back(move({s.flat.x, s.flat.y}));

    return out;
}

/// True when run b goes against run a in space.
bool runs_opposed(
    const Work& a,
    const std::vector<Sample>& sa,
    const Work& b,
    const std::vector<Sample>& sb
) {
    const V3 a0 = a.surface.at(sa.front().u, sa.front().v).s;
    const V3 a1 = a.surface.at(sa.back().u, sa.back().v).s;
    const V3 b0 = b.surface.at(sb.front().u, sb.front().v).s;
    const V3 b1 = b.surface.at(sb.back().u, sb.back().v).s;

    return norm(a0 - b1) + norm(a1 - b0) < norm(a0 - b0) + norm(a1 - b1);
}

/// The rigid move that lays polyline p on polyline q as well as possible (least squares over points
/// at equal shares of the length), p turned over first when `mirror` is set.
Move fit(const Ring& p, const Ring& q, bool mirror) {
    const int PROBES = 33;
    Ring from = at_equal_steps(p, PROBES);
    const Ring to = at_equal_steps(q, PROBES);
    Move move;
    move.mirror = mirror;
    Point2a pc{0, 0};
    Point2a qc{0, 0};

    for (int k = 0; k < PROBES; k++) {
        if (mirror)
            from[k][1] = -from[k][1];

        pc = {pc[0] + from[k][0] / PROBES, pc[1] + from[k][1] / PROBES};
        qc = {qc[0] + to[k][0] / PROBES, qc[1] + to[k][1] / PROBES};
    }

    double along = 0;
    double across = 0;

    for (int k = 0; k < PROBES; k++) {
        const double px = from[k][0] - pc[0];
        const double py = from[k][1] - pc[1];
        const double qx = to[k][0] - qc[0];
        const double qy = to[k][1] - qc[1];
        along += px * qx + py * qy;
        across += px * qy - py * qx;
    }

    const double angle = std::atan2(across, along);
    move.c = std::cos(angle);
    move.s = std::sin(angle);
    move.tx = qc[0] - (move.c * pc[0] - move.s * pc[1]);
    move.ty = qc[1] - (move.s * pc[0] + move.c * pc[1]);

    return move;
}

std::vector<Ring> moved_rings(const Work& work, const Move& move) {
    std::vector<Ring> rings;

    for (const FlatLoop& loop : work.flat)
        rings.push_back(flat_of(loop.samples, move));

    return rings;
}

/// Lays face b against the placed face a along their joint, if the two flat edges agree and b does
/// not come to lie on a face of the part. Two candidates: b as it is, and b turned over (its normal
/// points the other way).
bool attach(
    std::vector<Work>& works,
    const std::vector<int>& part,
    const Run& ra,
    const Run& rb,
    const Limits& limits
) {
    const Work& a = works[ra.face];
    Work& b = works[rb.face];
    const std::vector<Sample> sa = run_samples(a, ra);
    std::vector<Sample> sb = run_samples(b, rb);

    if (runs_opposed(
            a,
            sa,
            b,
            sb
        ))
        std::reverse(sb.begin(), sb.end());

    const Ring edge_a = flat_of(sa, a.move);
    const Ring edge_b = flat_of(sb, Move{});

    if (open_length(edge_a) <= limits.join)
        return false; // a tip: nothing to lay against

    for (bool mirror : {false, true}) {
        const Move move = fit(edge_b, edge_a, mirror);

        if (apart(flat_of(sb, move), edge_a) > limits.join)
            continue;

        const std::vector<Ring> rings = moved_rings(b, move);
        const Box box = box_of(rings);
        const double sliver =
            limits.join * closed_length(rings[0]); // what two edges within the tolerance can share
        bool free = true;

        for (int other : part) {
            const std::vector<Ring> placed = moved_rings(works[other], works[other].move);
            free = free && (box.apart_from(box_of(placed)) ||
                               shared_area(rings, placed, limits.scale) <= sliver);
        }

        if (!free)
            continue;

        b.move = move;

        return true;
    }

    return false;
}

struct Sides {
    Run a;
    Run b;
};

/// The two sides of a joint, the side of `face` first.
Sides sides_of(const UnrollJoint& q, int face) {
    const Run a{q.face_a,
        q.loop_a,
        q.first_a,
        q.count_a};
    const Run b{q.face_b,
        q.loop_b,
        q.first_b,
        q.count_b};

    if (a.face == face)
        return {a, b};

    return {b, a};
}

/// The usable joints of every face.
std::vector<std::vector<int>> joints_of_faces(
    const std::vector<Work>& works, const std::vector<UnrollJoint>& joints
) {
    std::vector<std::vector<int>> of_face(works.size());

    for (size_t j = 0; j < joints.size(); j++) {
        const Sides sides = sides_of(joints[j], joints[j].face_a);

        if (!run_exists(works, sides.a) || !run_exists(works, sides.b) ||
            sides.a.face == sides.b.face)
            continue;

        of_face[sides.a.face].push_back(static_cast<int>(j));
        of_face[sides.b.face].push_back(static_cast<int>(j));
    }

    return of_face;
}

/// Groups the faces into parts: from the largest face on, neighbours are laid on across the joints.
std::vector<std::vector<int>> group_faces(
    std::vector<Work>& works,
    const std::vector<UnrollJoint>& joints,
    bool separate,
    const Limits& limits
) {
    std::vector<std::vector<int>> of_face(works.size());

    if (!separate)
        of_face = joints_of_faces(works, joints);

    std::vector<int> order;

    for (size_t f = 0; f < works.size(); f++)
        if (laid_flat(works[f].report) && works[f].report.part < 0)
            order.push_back(static_cast<int>(f));

    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return works[a].report.area > works[b].report.area;
    });
    std::vector<std::vector<int>> parts;
    std::vector<char> placed(works.size(), 0);

    for (int seed : order) {
        if (placed[seed])
            continue;

        std::vector<int> part{seed};
        placed[seed] = 1;
        works[seed].move = Move{};

        for (size_t next = 0; next < part.size(); next++)
            for (int j : of_face[part[next]]) {
                const Sides sides = sides_of(joints[j], part[next]);
                const int other = sides.b.face;

                if (placed[other] || !attach(
                                         works,
                                         part,
                                         sides.a,
                                         sides.b,
                                         limits
                                     ))
                    continue;

                placed[other] = 1;
                part.push_back(other);
            }

        parts.push_back(std::move(part));
    }

    return parts;
}

// ---- the lines of a part ------------------------------------------------------------------------

void cut_into_pieces(Work& work) {
    work.pieces.clear();

    for (const FlatLoop& loop : work.flat) {
        const int n = static_cast<int>(loop.vertex_at.size());
        std::vector<Ring> edges;

        for (int i = 0; i < n; i++)
            edges.push_back(flat_of(
                run_samples(
                    work, Run{0,
                              static_cast<int>(work.pieces.size()),
                              i,
                              2}
                ),
                work.move
            ));

        work.pieces.push_back(std::move(edges));
    }
}

/// The points of a run as they are now, creases already taken over included.
Ring run_points(const Work& work, const Run& r) {
    const std::vector<Ring>& edges = work.pieces[r.loop];
    Ring out;

    for (int k = 0; k + 1 < r.count; k++)
        for (const Point2a& p : edges[(r.first + k) % edges.size()])
            if (out.empty() || distance(out.back(), p) > 0)
                out.push_back(p);

    return out;
}

/// Gives the run of a face the points of its neighbour: the first edge takes them all, the other
/// edges of the run are emptied, and the edges before and behind are tied to the new ends.
void take_over(Work& work, const Run& r, const Ring& points) {
    std::vector<Ring>& edges = work.pieces[r.loop];
    const int n = static_cast<int>(edges.size());

    for (int k = 0; k + 1 < r.count; k++)
        edges[(r.first + k) % n].clear();

    edges[r.first] = points;

    if (r.count - 1 >= n)
        return; // the run is the whole loop

    Ring& before = edges[(r.first + n - 1) % n];
    Ring& behind = edges[(r.first + r.count - 1) % n];

    if (!before.empty())
        before.back() = points.front();

    if (!behind.empty())
        behind.front() = points.back();
}

/// A joint whose two edges lie on each other in the part is a crease: one line, shared by both
/// faces.
void find_creases(
    std::vector<Work>& works,
    const std::vector<UnrollJoint>& joints,
    int part,
    const Limits& limits,
    UnrollPart& out
) {
    for (const UnrollJoint& q : joints) {
        const auto [a, b] = sides_of(q, q.face_a);

        if (!run_exists(works, a) || !run_exists(works, b) || a.face == b.face)
            continue;

        if (works[a.face].report.part != part || works[b.face].report.part != part)
            continue;

        const Ring line = run_points(works[a.face], a);
        Ring other = run_points(works[b.face], b);

        if (line.size() < 2 || other.size() < 2 || open_length(line) <= limits.join)
            continue;

        const bool opposed =
            distance(line.front(), other.back()) + distance(line.back(), other.front()) <
            distance(line.front(), other.front()) + distance(line.back(), other.back());

        if (opposed)
            std::reverse(other.begin(), other.end());

        if (apart(line, other) > limits.join)
            continue;

        take_over(works[b.face], b, opposed ? Ring(line.rbegin(), line.rend()) : line);
        out.lines.push_back({UNROLL_CREASE, a.face, thinned_line(line, 0.5 * limits.tolerance)});
    }
}

/// The rings of a face, put together from its pieces.
std::vector<Ring> rings_of_pieces(const Work& work) {
    std::vector<Ring> rings;

    for (const std::vector<Ring>& edges : work.pieces) {
        Ring ring;

        for (const Ring& edge : edges)
            for (size_t i = 0; i + 1 < edge.size(); i++)
                ring.push_back(edge[i]);

        turn_ring(ring, rings.empty()); // outline counter-clockwise, holes clockwise
        rings.push_back(std::move(ring));
    }

    return rings;
}

void add_ring(
    UnrollPart& part,
    Ring ring,
    int face,
    double tolerance
) {
    const bool outline = signed_area(ring) > 0;
    ring = thinned_ring(ring, 0.5 * tolerance);

    if (ring.size() >= 3)
        part.lines.push_back({outline ? UNROLL_OUTLINE : UNROLL_HOLE, face, std::move(ring)});
}

/// The outline of several joined faces: their union. The creases were made equal point by point
/// before, so the faces meet without a gap on the grid.
void add_union(
    const std::vector<Work>& works,
    const std::vector<int>& faces,
    const Limits& limits,
    UnrollPart& part
) {
    Paths64 all;

    for (int f : faces)
        for (Path64& path : on_grid(rings_of_pieces(works[f]), limits.scale))
            all.push_back(std::move(path));

    for (const Path64& path : Clipper2Lib::Union(all, Clipper2Lib::FillRule::Positive)) {
        Ring ring;

        for (const Clipper2Lib::Point64& p : path)
            ring.push_back({p.x / limits.scale, p.y / limits.scale});

        // Corners where three faces meet may differ by the tolerance and leave a hair of a hole.
        if (std::fabs(signed_area(ring)) > limits.join * closed_length(ring))
            add_ring(
                part,
                std::move(ring),
                -1,
                limits.tolerance
            );
    }
}

/// The piece of the line origin + s * (dx, dy) around s = 0 that lies in the face: up to the
/// nearest edge on each side. A corner of a loop the line passes within `touch` ends it too; the
/// rulings of a cone end in its tip, where the flat line would run on into another part of the
/// face.
bool cut_to_rings(
    const std::vector<Ring>& rings,
    const Point2a& origin,
    double dx,
    double dy,
    double touch,
    double& back,
    double& front
) {
    const double BIG = std::numeric_limits<double>::max();
    const double length = std::hypot(dx, dy);
    back = -BIG;
    front = BIG;
    const auto meet = [&](double s) {
        if (s > 0)
            front = std::min(front, s);
        else
            back = std::max(back, s);
    };

    for (const Ring& ring : rings)
        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const double px = ring[j][0] - origin[0];
            const double py = ring[j][1] - origin[1];

            if (std::fabs(px * dy - py * dx) <= touch * length)
                meet((px * dx + py * dy) / (length * length));

            const double ex = ring[i][0] - ring[j][0];
            const double ey = ring[i][1] - ring[j][1];
            const double det = dx * ey - dy * ex;

            if (det == 0)
                continue;

            const double on_edge = (px * dy - py * dx) / det;

            if (on_edge >= 0 && on_edge < 1)
                meet((px * ey - py * ex) / det);
        }

    return back > -BIG && front < BIG;
}

/// Straight lines of the surface across a curved face, through points on the diagonal of its
/// parameter box.
void add_rulings(
    const Work& work,
    int face,
    int count,
    const Limits& limits,
    UnrollPart& part
) {
    const FlatMap map(work.surface, 0.1 * limits.tolerance);
    Box box;

    for (const std::array<double, 2>& p : work.loops[0])
        box.add(p);

    const std::vector<Ring> rings = moved_rings(work, work.move);

    for (int k = 0; k < count; k++) {
        const double t = (k + 0.5) / count;
        const double u = box.x0 + t * (box.x1 - box.x0);
        const double v = box.y0 + t * (box.y1 - box.y0);
        double du;
        double dv;
        double back;
        double front;
        Sample at;

        if (!inside_loops(work.loops, u, v) || !ruling_at(
                                                   work.surface.at(u, v),
                                                   work.report.size,
                                                   du,
                                                   dv
                                               ))
            continue;

        if (!flat_sample(
                work,
                map,
                u,
                v,
                nullptr,
                at
            ))
            continue;

        const Point2a along = map.direction(
            u,
            v,
            at.flat,
            du,
            dv
        );
        const Point2a origin = work.move({at.flat.x, at.flat.y});
        const Point2a ahead = work.move({at.flat.x + along[0], at.flat.y + along[1]});
        const double dx = ahead[0] - origin[0];
        const double dy = ahead[1] - origin[1];

        if (!cut_to_rings(
                rings,
                origin,
                dx,
                dy,
                limits.join,
                back,
                front
            ))
            continue;

        part.lines.push_back(
            {UNROLL_RULING, face,
                {{origin[0] + back * dx, origin[1] + back * dy},
                    {origin[0] + front * dx, origin[1] + front * dy}}}
        );
    }
}

/// The outlines, holes, creases and rulings of one part.
UnrollPart lines_of_part(
    std::vector<Work>& works,
    const std::vector<int>& faces,
    const std::vector<UnrollJoint>& joints,
    int index,
    const UnrollSettings& settings,
    const Limits& limits
) {
    UnrollPart part;
    UnrollPart inner; // creases and rulings come behind outlines and holes

    for (int f : faces)
        cut_into_pieces(works[f]);

    if (faces.size() == 1) {
        for (Ring& ring : rings_of_pieces(works[faces[0]]))
            add_ring(
                part,
                std::move(ring),
                faces[0],
                limits.tolerance
            );
    } else {
        find_creases(
            works,
            joints,
            index,
            limits,
            inner
        );
        add_union(
            works,
            faces,
            limits,
            part
        );
    }

    std::stable_sort(
        part.lines.begin(), part.lines.end(), [](const UnrollPolyline& a, const UnrollPolyline& b) {
            return a.kind < b.kind;
        }
    );

    for (int f : faces)
        if (settings.rulings > 0)
            add_rulings(
                works[f],
                f,
                settings.rulings,
                limits,
                inner
            );

    part.lines.insert(part.lines.end(), inner.lines.begin(), inner.lines.end());

    return part;
}

// ---- what goes along, and the row of parts ------------------------------------------------------

std::vector<Point2a> carry(
    const Work& work,
    const NearestOnSurface& nearest,
    const std::vector<Point3a>& points,
    const Limits& limits
) {
    // Followed from the middle to both ends: a curve that ends on the seam of a closed surface
    // stays on its side of the seam.
    const int count = static_cast<int>(points.size());
    const int middle = count / 2;
    std::vector<std::array<double, 2>> places(count);
    const auto follow = [&](int i, int before) {
        const V3 p = v3(points[i]);
        std::array<double, 2>& at = places[i] = places[before];
        const double near = nearest.from(p, at[0], at[1]);

        if (near <= limits.tolerance)
            return;

        std::array<double, 2> other;
        const double AS_NEAR = 1e-6; // relative: not worth leaving the side for

        if (nearest.find(p, other[0], other[1]) < (1 - AS_NEAR) * near)
            at = other;
    };

    if (count > 0)
        nearest.find(v3(points[middle]), places[middle][0], places[middle][1]);

    for (int i = middle + 1; i < count; i++)
        follow(i, i - 1);

    for (int i = middle - 1; i >= 0; i--)
        follow(i, i + 1);

    const FlatMap map(work.surface, 0.1 * limits.tolerance);
    std::vector<Point2a> out;
    Sample previous;

    for (const std::array<double, 2>& at : places) {
        Sample s;

        if (!flat_sample(
                work,
                map,
                at[0],
                at[1],
                out.empty() ? nullptr : &previous,
                s
            ))
            return {};

        previous = s;
        out.push_back(work.move({s.flat.x, s.flat.y}));
    }

    return out;
}

Box box_of(const UnrollPart& part) {
    Box box;

    for (const UnrollPolyline& line : part.lines)
        for (const Point2a& p : line.points)
            box.add(p);

    return box;
}

/// Parts side by side along x, each with the low corner of its box on y = 0.
void lay_in_row(Unrolled& out, std::vector<Work>& works, double gap) {
    std::vector<Box> boxes;
    double largest = 0;

    for (const UnrollPart& part : out.parts) {
        boxes.push_back(box_of(part));

        if (part.lines.empty())
            continue;

        largest = std::max(
            largest, std::max(boxes.back().x1 - boxes.back().x0, boxes.back().y1 - boxes.back().y0)
        );
    }

    if (gap < 0)
        gap = largest / 20;

    double x = 0;

    for (size_t k = 0; k < out.parts.size(); k++) {
        if (out.parts[k].lines.empty())
            continue;

        const double dx = x - boxes[k].x0;
        const double dy = -boxes[k].y0;

        for (UnrollPolyline& line : out.parts[k].lines)
            for (Point2a& p : line.points)
                p = {p[0] + dx, p[1] + dy};

        for (Work& work : works)
            if (work.report.part == static_cast<int>(k)) {
                work.move.tx += dx;
                work.move.ty += dy;
            }

        x += boxes[k].x1 - boxes[k].x0 + gap;
    }
}

/// Diagonal of the box around the model.
double model_size(const std::vector<UnrollFace>& faces) {
    double low[3];
    double high[3];
    std::fill(low, low + 3, std::numeric_limits<double>::max());
    std::fill(high, high + 3, std::numeric_limits<double>::lowest());
    const auto add = [&](const double* p) {
        for (int k = 0; k < 3; k++)
            if (std::isfinite(p[k])) {
                low[k] = std::min(low[k], p[k]);
                high[k] = std::max(high[k], p[k]);
            }
    };

    for (const UnrollFace& face : faces) {
        if (face.planar)
            for (const std::vector<std::array<double, 3>>& loop : face.loops)
                for (const Point3a& p : loop)
                    add(p.data());
        else
            for (size_t i = 0; i + 3 < face.surface.points.size(); i += 4)
                add(&face.surface.points[i]);
    }

    if (high[0] >= low[0])
        return norm({high[0] - low[0], high[1] - low[1], high[2] - low[2]});

    return 0.0;
}

/// The limits for a model of this size, defaults for what is 0.
Limits limits_of(const UnrollSettings& settings, const std::vector<Work>& works, double size) {
    Limits limits{};
    const double DEFAULT_TOLERANCE =
        1e-5; // of the size of the model: a hundredth of a millimetre on a metre
    const double DEFAULT_CURVATURE =
        1e-3; // radians: flat edges then disagree by about a thousandth of the size

    if (settings.tolerance > 0)
        limits.tolerance = settings.tolerance;
    else
        limits.tolerance = DEFAULT_TOLERANCE * size;

    if (settings.join_tolerance > 0)
        limits.join = settings.join_tolerance;
    else
        limits.join = 10 * limits.tolerance;

    if (settings.curvature_limit > 0)
        limits.curvature = settings.curvature_limit;
    else
        limits.curvature = DEFAULT_CURVATURE;

    // A part is never wider than all its faces in a row. 2^44 grid steps over that width leave
    // Clipper2 its head room.
    double widest = size;

    for (const Work& work : works)
        widest += work.report.size;

    if (widest > 0)
        limits.scale = std::ldexp(1.0, 44) / widest;
    else
        limits.scale = 1.0;

    return limits;
}

} // namespace

Unrolled unroll(
    const std::vector<UnrollFace>& faces,
    const std::vector<UnrollJoint>& joints,
    const std::vector<UnrollCarried>& carried,
    const UnrollSettings& settings
) {
    Unrolled out;
    const double size = model_size(faces);
    double flat_within;

    if (settings.join_tolerance > 0)
        flat_within = settings.join_tolerance;
    else
        flat_within = (settings.tolerance > 0 ? 10 * settings.tolerance : 1e-4 * size);

    std::vector<Work> works;

    for (const UnrollFace& face : faces)
        works.push_back(read_face(face, flat_within));

    const Limits limits = limits_of(settings, works, size);

    for (Work& work : works)
        if (work.usable)
            develop(work, limits);

    for (const std::vector<int>& part : group_faces(
             works,
             joints,
             settings.separate,
             limits
         )) {
        const int index = static_cast<int>(out.parts.size());

        for (int f : part)
            works[f].report.part = index;

        out.parts.push_back(lines_of_part(
            works,
            part,
            joints,
            index,
            settings,
            limits
        ));
    }

    lay_in_row(out, works, settings.gap);
    std::vector<std::unique_ptr<NearestOnSurface>> nearest(works.size());

    for (const UnrollCarried& item : carried) {
        const bool lies = item.face >= 0 && item.face < static_cast<int>(works.size()) &&
                          laid_flat(works[item.face].report);

        if (lies && !nearest[item.face])
            nearest[item.face] = std::make_unique<NearestOnSurface>(works[item.face].surface);

        out.carried_all.push_back(
            lies ? carry(
                       works[item.face],
                       *nearest[item.face],
                       item.points,
                       limits
                   )
                 : std::vector<Point2a>{}
        );
        out.carried.push_back(thinned_line(out.carried_all.back(), 0.5 * limits.tolerance));
    }

    for (const Work& work : works)
        out.faces.push_back(work.report);

    return out;
}

} // namespace on_core
