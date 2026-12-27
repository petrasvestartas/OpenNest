#include "plates.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>
#include <limits>
#include <memory>
#include <numeric>
#include <thread>
#include <utility>

#include "read_body.h"

namespace on_core {
namespace {

using namespace plate_reading;

// work(0) to work(n - 1) on at most three threads. The first exception reaches the caller.
template <class F>
void in_parallel(int n, const F& work) {
    std::atomic<int> next{0};
    const auto run = [&] {
        for (int i = next++; i < n; i = next++)
            work(i);
    };
    std::vector<std::future<void>> others;

    for (unsigned t = 1; t < std::min(3u, std::thread::hardware_concurrency()) && n > 8; t++)
        others.push_back(std::async(std::launch::async, run));

    run();

    for (std::future<void>& o : others)
        o.get();
}

// ---- equal outlines -----------------------------------------------------------------------------

struct Turn { // x' = R(angle) x + shift
    double c = 1;
    double s = 0;
    double dx = 0;
    double dy = 0;

    Pt operator()(const Pt& p) const {
        return {c * p[0] - s * p[1] + dx, s * p[0] + c * p[1] + dy};
    }

    Turn inverse() const {
        return {c,
            -s,
            -(c * dx + s * dy),
            s * dx - c * dy};
    }
};

// The edges of a plate, sorted into squares, to find the nearest one.
class Edges {
public:
    explicit Edges(const Rings (&rings)[3]) {
        for (int t = 0; t < 3; t++)
            for (const Ring& r : rings[t])
                for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                    from_.push_back(r[j]);
                    to_.push_back(r[i]);
                    tag_.push_back(t);
                }

        lo_ = {BIG, BIG};
        Pt hi{-BIG, -BIG};

        for (const Pt& p : from_)
            for (int k = 0; k < 2; k++) {
                lo_[k] = std::min(lo_[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }

        n_ = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(from_.size()))), 1, 256);
        cell_ = std::max({(hi[0] - lo_[0]) / n_, (hi[1] - lo_[1]) / n_, 1e-300});
        cells_.resize(static_cast<size_t>(n_) * n_);

        for (size_t e = 0; e < from_.size(); e++) {
            const int x0 = at(std::min(from_[e][0], to_[e][0]), 0);
            const int x1 = at(std::max(from_[e][0], to_[e][0]), 0);
            const int y0 = at(std::min(from_[e][1], to_[e][1]), 1);
            const int y1 = at(std::max(from_[e][1], to_[e][1]), 1);

            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++)
                    cells_[y * n_ + x].push_back(static_cast<int>(e));
        }
    }

    // Nearest point of the edges with this tag within `limit`; returns the distance, or BIG.
    double nearest(
        const Pt& p,
        int tag,
        double limit,
        Pt& out
    ) const {
        double best = limit * limit;
        bool found = false;

        for (int y = at(p[1] - limit, 1), y1 = at(p[1] + limit, 1); y <= y1; y++)
            for (int x = at(p[0] - limit, 0), x1 = at(p[0] + limit, 0); x <= x1; x++)
                for (int e : cells_[y * n_ + x]) {
                    if (tag_[e] != tag)
                        continue;

                    const Pt& a = from_[e];
                    const Pt& b = to_[e];
                    const double dx = b[0] - a[0];
                    const double dy = b[1] - a[1];
                    const double l = dx * dx + dy * dy;
                    double t;

                    if (l > 0)
                        t = std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l, 0.0, 1.0);
                    else
                        t = 0.0;

                    const Pt q{a[0] + t * dx, a[1] + t * dy};
                    const double d = (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]);

                    if (d <= best) {
                        best = d;
                        out = q;
                        found = true;
                    }
                }

        if (found)
            return std::sqrt(best);

        return BIG;
    }

private:
    int at(double v, int k) const {
        return static_cast<int>(std::clamp(std::floor((v - lo_[k]) / cell_), 0.0, n_ - 1.0));
    }

    std::vector<Pt> from_;
    std::vector<Pt> to_;
    std::vector<int> tag_;
    std::vector<std::vector<int>> cells_;
    Pt lo_{};
    double cell_ = 1;
    int n_ = 1;
};

// a corner or a hole, seen from the middle
struct Feature {
    int kind;
    double radius;
    double value;
    double angle;
};

struct Outline {
    Rings rings[3];
    double area[3] = {0, 0, 0};
    double around[3] = {0, 0, 0};
    double reach = 0;
    std::vector<Feature> features;
    std::vector<std::vector<Feature>>
        classes; // features that a turn could exchange, the rarest first
    std::unique_ptr<Edges> edges;
    const Shape* shape = nullptr; // its edges count too, see same_lines
};

// Whether every edge of a body lies on one of the other body, at the same height. t brings b to a.
bool same_lines(
    const Shape& a,
    const Shape& b,
    const Turn& t,
    double equal
) {
    if (a.lines.size() != b.lines.size())
        return false;

    const Turn back = t.inverse();

    for (int way = 0; way < 2; way++)
        for (const Shape::Line& l : (way ? a : b).lines) {
            const auto& others = (way ? b : a).lines;
            // equal bodies often have their edges in the same order
            size_t other = static_cast<size_t>(&l - (way ? a : b).lines.data());
            size_t last = 1;

            for (size_t i = 0; i < l.points.size(); i++) {
                const Pt p = (way ? back : t)(l.points[i]);
                const auto on = [&](const Shape::Line& o) {
                    return walk(o.points.size(), last, [&](size_t k) {
                        const Pt& u = o.points[k - 1];
                        const Pt& v = o.points[k];
                        const double dx = v[0] - u[0];
                        const double dy = v[1] - u[1];
                        const double dz = o.z[k] - o.z[k - 1];
                        const double w = dx * dx + dy * dy + dz * dz;
                        double f;

                        if (w > 0)
                            f = std::clamp(
                                ((p[0] - u[0]) * dx + (p[1] - u[1]) * dy +
                                    (l.z[i] - o.z[k - 1]) * dz) /
                                    w,
                                0.0, 1.0
                            );
                        else
                            f = 0.0;

                        const double x = u[0] + f * dx - p[0];
                        const double y = u[1] + f * dy - p[1];
                        const double z = o.z[k - 1] + f * dz - l.z[i];
                        return x * x + y * y + z * z <= 2.25 * equal * equal;
                    });
                };

                if (on(others[other]))
                    continue;

                const auto found = std::find_if(others.begin(), others.end(), on);

                if (found == others.end())
                    return false;

                other = static_cast<size_t>(found - others.begin());
            }
        }

    return true;
}

// A mark as a feature: they tell the directions of a round body apart.
Feature feature_of(const Shape::Line& mark) {
    Pt c{0, 0};
    double all = 0;

    for (size_t k = 1; k < mark.points.size(); k++) {
        const Pt& a = mark.points[k - 1];
        const Pt& b = mark.points[k];
        const double w = std::hypot(b[0] - a[0], b[1] - a[1]);

        for (int i = 0; i < 2; i++)
            c[i] += 0.5 * w * (b[i] + a[i]);

        all += w;
    }

    return {9,
        std::hypot(c[0], c[1]) / all,
        0.1 * all,
        std::atan2(c[1], c[0])};
}

// The hole that ring `r` of set `t` is, and its corners.
void add_features(
    std::vector<Feature>& features,
    const Ring& r,
    int t,
    double area,
    double equal
) {
    if (area < 0) {
        const Pt c = centroid({r});
        features.push_back(
            {3 * t,
                std::hypot(c[0], c[1]),
                -area / length(r),
                std::atan2(c[1], c[0])}
        );
    }

    const size_t n = r.size();

    for (size_t i = 0; i < n; i++) {
        const Pt& a = r[(i + n - 1) % n];
        const Pt& b = r[i];
        const Pt& c = r[(i + 1) % n];
        const double ux = b[0] - a[0];
        const double uy = b[1] - a[1];
        const double vx = c[0] - b[0];
        const double vy = c[1] - b[1];
        const double bend = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);

        if (std::fabs(bend) > 0.35)
            features.push_back(
                {3 * t + 1,
                    std::hypot(b[0], b[1]),
                    equal * 40 * bend,
                    std::atan2(b[1], b[0])}
            );
    }
}

// The features in classes of equal ones: the four with the fewest members, of equal ones the
// farthest from the middle.
std::vector<std::vector<Feature>> classes_of(
    std::vector<Feature> features, double reach, double equal
) {
    std::vector<std::vector<Feature>> classes;
    std::sort(features.begin(), features.end(), [](const Feature& a, const Feature& b) {
        if (a.kind != b.kind)
            return a.kind < b.kind;

        return a.radius < b.radius;
    });

    for (const Feature& f : features) {
        // At the middle the angle of a feature says nothing.
        if (f.radius < std::max(20 * equal, 0.02 * reach))
            continue;

        bool placed = false;

        for (size_t k = classes.size(); k-- > 0 && !placed;) {
            const Feature& g = classes[k][0];

            if (g.kind != f.kind || f.radius - g.radius > 2 * equal)
                break;

            if (std::fabs(g.value - f.value) <= 2 * equal) {
                classes[k].push_back(f);
                placed = true;
            }
        }

        if (!placed)
            classes.push_back({f});
    }

    std::stable_sort(classes.begin(), classes.end(), [](const auto& a, const auto& b) {
        if (a.size() != b.size())
            return a.size() < b.size();

        return a[0].radius > b[0].radius;
    });

    if (classes.size() > 4)
        classes.resize(4);

    return classes;
}

// Of a smooth outline: the points farthest from the middle, one per swell.
std::vector<Feature> farthest_points(const Rings& rings, double reach, double equal) {
    std::vector<Feature> far;

    for (const Ring& r : rings) {
        const size_t n = r.size();

        for (size_t i = 0; i < n; i++) {
            const double d = std::hypot(r[i][0], r[i][1]);

            if (d < reach - 4 * equal)
                continue;

            const Pt& a = r[(i + n - 1) % n];
            const Pt& b = r[(i + 1) % n];

            if (std::hypot(a[0], a[1]) <= d && std::hypot(b[0], b[1]) <= d)
                far.push_back(
                    {-1,
                        d,
                        0,
                        std::atan2(r[i][1], r[i][0])}
                );
        }
    }

    return far;
}

// The direction the area stretches in, both ways; empty when it stretches in none.
std::vector<Feature> long_axis(const Rings& rings) {
    double xx = 0;
    double yy = 0;
    double xy = 0;

    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const Pt& a = r[j];
            const Pt& b = r[i];
            const double c = a[0] * b[1] - b[0] * a[1];
            xx += c * (a[0] * a[0] + a[0] * b[0] + b[0] * b[0]);
            yy += c * (a[1] * a[1] + a[1] * b[1] + b[1] * b[1]);
            xy += c * (a[0] * b[1] + 2 * a[0] * a[1] + 2 * b[0] * b[1] + b[0] * a[1]) * 0.5;
        }

    if (!(std::hypot(xx - yy, 2 * xy) > 1e-6 * std::fabs(xx + yy)))
        return {};

    const double axis = 0.5 * std::atan2(2 * xy, xx - yy);

    return {{-2,
                0,
                0,
                axis},
        {-2,
            0,
            0,
            axis + PI}};
}

Outline outline_of(const Rings (&rings)[3], double equal, const Shape* shape = nullptr) {
    Outline o;
    o.shape = shape;

    if (shape)
        for (const Shape::Line& mark : shape->marks)
            o.features.push_back(feature_of(mark));

    for (int t = 0; t < 3; t++) {
        o.rings[t] = rings[t];

        for (const Ring& r : rings[t]) {
            const double area = signed_area(r);
            o.area[t] += area;
            o.around[t] += length(r);

            for (const Pt& p : r)
                o.reach = std::max(o.reach, std::hypot(p[0], p[1]));

            add_features(
                o.features,
                r,
                t,
                area,
                equal
            );
        }
    }

    o.classes = classes_of(o.features, o.reach, equal);

    for (std::vector<Feature> smooth :
        {farthest_points(o.rings[0], o.reach, equal), long_axis(o.rings[0])})
        if (!smooth.empty())
            o.classes.push_back(smooth);

    return o;
}

// Greatest distance between the two outlines when b is moved by t, both ways. With `better` also
// the move that brings the nearest points together. Ends early beyond `limit`.
double distance(
    const Outline& a,
    const Outline& b,
    const Turn& t,
    double limit,
    Turn* better
) {
    const Turn back = t.inverse();
    double worst = 0;
    std::vector<Pt> from;
    std::vector<Pt> to;

    for (int way = 0; way < 2; way++)
        for (int tag = 0; tag < 3; tag++)
            for (const Ring& r : (way ? a : b).rings[tag])
                for (const Pt& p : r) {
                    Pt q;
                    worst = std::max(
                        worst, (way ? b : a)
                                   .edges->nearest(
                                       (way ? back : t)(p),
                                       tag,
                                       limit,
                                       q
                                   )
                    );

                    if (worst > limit)
                        return BIG;

                    if (better) {
                        from.push_back(way ? q : p);
                        to.push_back(way ? p : q);
                    }
                }

    if (better && !from.empty()) {
        Pt f{0, 0};
        Pt g{0, 0};
        const double n = static_cast<double>(from.size());

        for (size_t i = 0; i < from.size(); i++)
            for (int k = 0; k < 2; k++) {
                f[k] += from[i][k] / n;
                g[k] += to[i][k] / n;
            }

        double c = 0;
        double s = 0;

        for (size_t i = 0; i < from.size(); i++) {
            const double px = from[i][0] - f[0];
            const double py = from[i][1] - f[1];
            const double qx = to[i][0] - g[0];
            const double qy = to[i][1] - g[1];
            c += px * qx + py * qy;
            s += px * qy - py * qx;
        }

        const double l = std::hypot(c, s);

        if (l > 0) {
            better->c = c / l;
            better->s = s / l;
        } else
            *better = t;

        better->dx = g[0] - (better->c * f[0] - better->s * f[1]);
        better->dy = g[1] - (better->s * f[0] + better->c * f[1]);
    }

    return worst;
}

// Whether b, moved by `out`, is a.
bool same_outline(
    Outline& a,
    Outline& b,
    double equal,
    Turn& out
) {
    if (std::fabs(a.reach - b.reach) > 3 * equal)
        return false;

    for (int t = 0; t < 3; t++)
        if (a.rings[t].size() != b.rings[t].size() ||
            std::fabs(a.area[t] - b.area[t]) > 1.5 * equal * std::max(a.around[t], b.around[t]))
            return false;

    if (!a.edges)
        a.edges = std::make_unique<Edges>(a.rings);

    if (!b.edges)
        b.edges = std::make_unique<Edges>(b.rings);

    const auto test = [&](double angle) {
        Turn t{std::cos(angle),
            std::sin(angle),
            0,
            0};
        Turn next;
        double d = distance(
            a,
            b,
            t,
            20 * equal,
            &next
        );

        for (int i = 0; i < 12 && d < BIG; i++) {
            const double e = distance(
                a,
                b,
                next,
                20 * equal,
                nullptr
            );

            if (!(e < d * (d <= equal ? 0.9 : 0.999)))
                break;

            t = next;
            d = distance(
                a,
                b,
                t,
                20 * equal,
                &next
            );
        }

        if (d > equal || (a.shape && b.shape &&
                             !same_lines(
                                 *a.shape,
                                 *b.shape,
                                 t,
                                 equal
                             )))
            return false;

        out = t;

        return true;
    };

    for (const std::vector<Feature>& mine : a.classes) {
        const Feature& f = mine[0];

        if (f.kind == -2) {
            for (double turn : {0.0, PI})
                for (const std::vector<Feature>& c : b.classes)
                    if (c[0].kind == -2 && test(f.angle - c[0].angle + turn))
                        return true;

            continue;
        }

        int tried = 0;
        const auto match = [&](const Feature& g) {
            return g.kind == f.kind && std::fabs(g.radius - f.radius) <= 2 * equal &&
                   std::fabs(g.value - f.value) <= 2 * equal;
        };

        if (f.kind >= 0) {
            for (const Feature& g : b.features)
                if (match(g) && tried++ < 200 && test(f.angle - g.angle))
                    return true;
        } else
            for (const std::vector<Feature>& c : b.classes)
                if (c[0].kind == -1)
                    for (const Feature& g : c)
                        if (tried++ < 60 && test(f.angle - g.angle))
                            return true;
    }

    return false;
}

} // namespace

Plates find_plates(
    const std::vector<PlateSolid>& solids,
    const int* kinds,
    double tolerance,
    double equal,
    bool turn,
    double x,
    double y,
    double gap,
    const BodyOptions* options
) {
    const int n = static_cast<int>(solids.size());
    Plates out;
    out.state.resize(n);
    out.thickness.assign(n, 0);
    out.move.assign(
        n, {1,
               0,
               0,
               0,
               0,
               1,
               0,
               0,
               0,
               0,
               1,
               0,
               0,
               0,
               0,
               1}
    );
    std::vector<Shape> shapes(n);
    std::vector<int> order;

    if (options)
        in_parallel(n, [&](int i) {
            shapes[i] = read_body(
                solids[i], (*options->bodies)[i],
                tolerance,
                options->face_outline
            );
        });

    for (int i = 0; i < n; i++) {
        if (!options)
            shapes[i] = read_plate(solids[i], tolerance);

        out.state[i] = shapes[i].state;

        if (!is_plate(shapes[i].state))
            continue;

        out.thickness[i] = shapes[i].thickness;
        order.push_back(i);
    }

    // Groups of one thickness: none is wider than `equal`.
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return out.thickness[a] < out.thickness[b];
    });
    std::vector<std::vector<int>> groups;

    for (int i : order) {
        if (groups.empty() || out.thickness[i] - out.thickness[groups.back()[0]] > equal)
            groups.emplace_back();

        groups.back().push_back(i);
    }

    struct Found {
        Outline outline;
        int first = 0;
    };

    std::vector<Found> found; // like out.parts
    std::vector<Turn> to_part(n);
    std::vector<char> over(n, 0);

    for (size_t g = 0; g < groups.size(); g++) {
        double sum = 0;

        for (int i : groups[g])
            sum += out.thickness[i];

        out.groups.push_back(sum / groups[g].size());
        // Bodies with a side of their own come first: the ones that may be turned over follow them.
        std::sort(groups[g].begin(), groups[g].end(), [&](int a, int b) {
            if (shapes[a].two_sided != shapes[b].two_sided)
                return !shapes[a].two_sided;

            return a < b;
        });
        const size_t begin = found.size();

        for (int i : groups[g]) {
            const Shape& s = shapes[i];
            Shape s_over;
            Outline mine = outline_of(s.rings, equal, s.state == PLATE_BODY ? &s : nullptr);
            Outline mine_over;
            bool has_over = false;
            const auto alike = [&](const Found& f) {
                const Shape& o = shapes[f.first];
                return (!kinds || kinds[f.first] == kinds[i]) && o.state == s.state && !s.drawing &&
                       o.slanted_planar == s.slanted_planar && o.slanted_curved == s.slanted_curved;
            };
            size_t p = begin;

            while (p < found.size() && !(alike(found[p]) && same_outline(
                                                                found[p].outline,
                                                                mine,
                                                                equal,
                                                                to_part[i]
                                                            )))
                p++;

            bool twin = false;

            if (p == found.size()) {
                for (size_t q = begin; q < found.size() && !twin; q++) {
                    if (!alike(found[q]))
                        continue;

                    if (!has_over) {
                        // Seen from the other side front and back change places.
                        const Rings other[3] = {turned_over(s.rings[0]), turned_over(s.rings[2]),
                            turned_over(s.rings[1])};

                        if (s.state == PLATE_BODY) {
                            s_over = s;
                            turn_over(s_over);
                        }

                        mine_over =
                            outline_of(other, equal, s.state == PLATE_BODY ? &s_over : nullptr);
                        has_over = true;
                    }

                    Turn t;

                    if (!same_outline(
                            found[q].outline,
                            mine_over,
                            equal,
                            t
                        ))
                        continue;

                    twin = true;

                    if (turn || s.two_sided) {
                        p = q;
                        to_part[i] = t;
                        over[i] = 1;
                    }
                }
            }

            if (p == found.size()) {
                found.push_back({});
                found.back().outline = std::move(mine);
                found.back().first = i;
                to_part[i] = {};
                out.parts.emplace_back();
                out.parts.back().group = static_cast<int>(g);
                out.parts.back().turned_twin = twin;
            }

            out.parts[p].solids.push_back(i);
        }
    }

    // The side of every body that lies up, back in the model.
    if (options)
        out.sides.resize(n);

    for (int i : options ? order : std::vector<int>()) {
        const Shape& s = shapes[i];
        const int k = over[i];
        BodySide& side = out.sides[i];
        side.flags = s.flags;
        side.slant = s.slant;
        const double z = s.side_z[k];

        for (int c = 0; c < 3; c++)
            side.normal[c] = k ? -s.z[c] : s.z[c];

        for (const Ring& r : s.side[k]) {
            side.loops.emplace_back();

            for (const Pt& p : r) {
                Point3a q;

                for (int c = 0; c < 3; c++)
                    q[c] = s.origin[c] + p[0] * s.x[c] + p[1] * s.y[c] + z * s.z[c];

                side.loops.back().push_back(q);
            }
        }
    }

    // The parts in rows.
    struct Laid {
        Turn turn;
        double width;
        double height;
    };

    std::vector<Laid> laid;
    double widest = 0;
    double boxes = 0;

    for (const Found& f : found) {
        Pt along;
        const Rings& rings = shapes[f.first].rings[0];
        least_width(rings[0], along);

        if (shapes[f.first].drawing)
            along = {1, 0};

        Laid l{{along[0],
                   -along[1],
                   0,
                   0},
            0, 0};
        Pt lo{BIG, BIG};
        Pt hi{-BIG, -BIG};

        for (const Pt& p : rings[0]) {
            const Pt q = l.turn(p);

            for (int k = 0; k < 2; k++) {
                lo[k] = std::min(lo[k], q[k]);
                hi[k] = std::max(hi[k], q[k]);
            }
        }

        l.turn.dx = -lo[0];
        l.turn.dy = -hi[1];
        l.width = hi[0] - lo[0];
        l.height = hi[1] - lo[1];
        widest = std::max(widest, l.width);
        boxes += (l.width + gap) * (l.height + gap);
        laid.push_back(l);
    }

    const double limit = std::max(widest, 1.3 * std::sqrt(boxes)) * (1 + 1e-9);
    double right = 0;
    double down = 0;
    double row = 0;

    for (size_t p = 0; p < laid.size(); p++) {
        if (p > 0 &&
            (out.parts[p].group != out.parts[p - 1].group || right + laid[p].width > limit)) {
            down += row + gap;
            right = 0;
            row = 0;
        }

        laid[p].turn.dx += x + right;
        laid[p].turn.dy += y - down;
        right += laid[p].width + gap;
        row = std::max(row, laid[p].height);

        PlatePart& part = out.parts[p];
        const Shape& s = shapes[found[p].first];

        for (size_t r = 0; r < s.rings[0].size(); r++) {
            PlateRing ring;

            for (const Pt& q : s.rings[0][r])
                ring.points.push_back(laid[p].turn(q));

            ring.face = s.source[r][0];
            ring.loop = s.source[r][1];
            part.rings.push_back(std::move(ring));
        }

        for (const Shape::Line& l : s.marks) {
            part.marks.push_back({{}, l.edge});

            for (const Pt& q : l.points)
                part.marks.back().points.push_back(laid[p].turn(q));
        }

        for (int i : part.solids) {
            const Shape& o = shapes[i];

            if (options && o.two_sided && (o.turned != (over[i] != 0)) != s.turned)
                out.sides[i].flags |= BODY_TURNED;

            const Turn& a = to_part[i];
            const Turn& b = laid[p].turn;
            // Turned over: the back is up, x runs the other way.
            double flip;

            if (over[i])
                flip = -1;
            else
                flip = 1;

            const Turn t{b.c * a.c - b.s * a.s,
                b.s * a.c + b.c * a.s,
                b.c * a.dx - b.s * a.dy + b.dx,
                b.s * a.dx + b.c * a.dy + b.dy};
            std::array<double, 16>& m = out.move[i];

            for (int k = 0; k < 3; k++) {
                m[k] = t.c * flip * o.x[k] - t.s * o.y[k];
                m[4 + k] = t.s * flip * o.x[k] + t.c * o.y[k];
                m[8 + k] = flip * o.z[k];
            }

            double lift;

            if (over[i])
                lift = 0;
            else
                lift = o.thickness;

            m[3] = t.dx - (m[0] * o.origin[0] + m[1] * o.origin[1] + m[2] * o.origin[2]);
            m[7] = t.dy - (m[4] * o.origin[0] + m[5] * o.origin[1] + m[6] * o.origin[2]);
            m[11] = lift - (m[8] * o.origin[0] + m[9] * o.origin[1] + m[10] * o.origin[2]);
        }
    }

    return out;
}

} // namespace on_core
