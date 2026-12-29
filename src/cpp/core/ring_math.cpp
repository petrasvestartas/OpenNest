#include "ring_math.h"
#include "ring_index.h"
#include "shrink_outline.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "clipper2/clipper.h"

namespace on_core {

namespace {

constexpr double kMax = std::numeric_limits<double>::max();

/// Centre and half-extent of the ring. The integer grid is anchored at the centre, so its
/// resolution depends on the ring's size and not on where the ring sits in the model.
bool ring_frame(
    RingView r,
    double& cx,
    double& cy,
    double& ext
) {
    cx = cy = ext = 0.0;

    if (!r.xy || r.n < 3)
        return false;

    double x0 = r.x(0);
    double x1 = x0;
    double y0 = r.y(0);
    double y1 = y0;

    for (int i = 1; i < r.n; i++) {
        x0 = std::min(x0, r.x(i));
        x1 = std::max(x1, r.x(i));
        y0 = std::min(y0, r.y(i));
        y1 = std::max(y1, r.y(i));
    }

    cx = 0.5 * (x0 + x1);
    cy = 0.5 * (y0 + y1);
    ext = std::max(0.5 * (x1 - x0), 0.5 * (y1 - y0));

    return true;
}

double grid_scale(double ext, double d) {
    const double scale = std::min(1e6, 1e8 / std::max(1.0, ext + d));

    if (scale < 1.0)
        return 1.0;

    return scale;
}

/// Clipper2 insets a tip sharper than about 2.6 degrees (cosine of the turn below -0.999) by
/// slightly less than asked. Cutting such tips back by a few grid units gives two ordinary corners
/// and an exact inset. Expects a counter-clockwise path; only the tips that the offset moves
/// inwards are touched.
Clipper2Lib::Path64 blunt_needles(const Clipper2Lib::Path64& path, bool shrink) {
    constexpr double kCut = 100.0; // grid units
    Clipper2Lib::Path64 out;
    const size_t n = path.size();

    for (size_t i = 0; i < n; i++) {
        const Clipper2Lib::Point64& p = path[(i + n - 1) % n];
        const Clipper2Lib::Point64& c = path[i];
        const Clipper2Lib::Point64& q = path[(i + 1) % n];
        const double ax = double(c.x - p.x);
        const double ay = double(c.y - p.y);
        const double bx = double(q.x - c.x);
        const double by = double(q.y - c.y);
        const double la = std::hypot(ax, ay);
        const double lb = std::hypot(bx, by);
        const double turn = ax * by - ay * bx;
        const bool needle = la > 2 * kCut && lb > 2 * kCut && (shrink ? turn > 0 : turn < 0) &&
                            ax * bx + ay * by < -0.998 * la * lb;

        if (!needle) {
            out.push_back(c);
            continue;
        }

        out.emplace_back(std::llround(c.x - ax / la * kCut), std::llround(c.y - ay / la * kCut));
        out.emplace_back(std::llround(c.x + bx / lb * kCut), std::llround(c.y + by / lb * kCut));
    }

    return out;
}

/// Adaptive walk along the curve for max_escape: splits an interval until its probes are closer
/// together than the ring edges near them.
class EscapeScan {
public:
    /// A point of the curve and how far it lies outside the ring.
    struct Probe {
        double x;
        double y;
        double escape;
        double edge;
    };

    EscapeScan(
        RingView r,
        const CurvePoint& at,
        bool outside,
        int per_chord
    )
        : ring_(r), at_(at), outside_(outside), per_chord_(per_chord) {
        double x0 = kMax;
        double y0 = kMax;
        double x1 = -kMax;
        double y1 = -kMax;

        for (int i = 0; i < r.n; i++) {
            x0 = std::min(x0, r.x(i));
            x1 = std::max(x1, r.x(i));
            y0 = std::min(y0, r.y(i));
            y1 = std::max(y1, r.y(i));
        }

        const double ext = std::max(x1 - x0, y1 - y0);

        if (ext > 0.0)
            floor_len_ = ext * 1e-7;
        else
            floor_len_ = 1e-12;
    }

    /// Measures one point of the curve.
    Probe eval(double t) {
        Probe p{};
        at_(t, p.x, p.y);
        probes++;
        const double d = ring_.distance(p.x, p.y, p.edge);

        if (p.edge < floor_len_)
            p.edge = floor_len_;

        if (ring_.inside(p.x, p.y) == outside_)
            p.escape = 0.0;
        else
            p.escape = d;

        return p;
    }

    /// The largest escape between a and b, halving where it can still grow.
    double scan(
        double a,
        double b,
        const Probe& pa,
        const Probe& pb,
        int depth
    ) {
        double worst = std::max(pa.escape, pb.escape);

        if (depth >= kMaxDepth || probes >= limit)
            return worst;

        const double m = 0.5 * (a + b);

        if (!(m > a) || !(m < b))
            return worst;

        const Probe pm = eval(m);
        worst = std::max(worst, pm.escape);
        const double dx = pb.x - pa.x;
        const double dy = pb.y - pa.y;
        const double span = std::sqrt(dx * dx + dy * dy);
        const double sag = dist_to_segment(
            pm.x,
            pm.y,
            pa.x,
            pa.y,
            pb.x,
            pb.y
        );
        const double need = std::min(pm.edge, std::min(pa.edge, pb.edge)) / per_chord_;

        if (span <= need && sag <= 0.25 * need)
            return worst;

        worst = std::max(
            worst, scan(
                       a,
                       m,
                       pa,
                       pm,
                       depth + 1
                   )
        );

        return std::max(
            worst, scan(
                       m,
                       b,
                       pm,
                       pb,
                       depth + 1
                   )
        );
    }

    int probes = 0;
    int limit = 0;

private:
    static constexpr int kMaxDepth = 28;
    RingIndex ring_;
    const CurvePoint& at_;
    bool outside_;
    int per_chord_;
    double floor_len_;
};

} // namespace

double ring_area(RingView r) {
    double a = 0.0;

    for (int k = 0; k < r.n; k++) {
        const int m = (k + 1) % r.n;
        a += r.x(k) * r.y(m) - r.x(m) * r.y(k);
    }

    return std::fabs(a) * 0.5;
}

std::vector<int> convex_hull(int n, const double* xyz) {
    std::vector<int> order(n);
    std::vector<int> hull;

    for (int i = 0; i < n; i++)
        order[i] = i;

    std::stable_sort(order.begin(), order.end(), [xyz](int a, int b) {
        return std::lexicographical_compare(
            xyz + 3 * a,
            xyz + 3 * a + 3,
            xyz + 3 * b,
            xyz + 3 * b + 3
        );
    });
    const auto left_turn = [xyz](int a, int b, int c) {
        const double* p = xyz + 3 * a;
        const double* q = xyz + 3 * b;
        const double* r = xyz + 3 * c;

        return (q[0] - p[0]) * (r[1] - p[1]) > (q[1] - p[1]) * (r[0] - p[0]);
    };
    const auto add = [&](int i, size_t keep) {
        while (hull.size() >= keep && !left_turn(hull[hull.size() - 2], hull.back(), i))
            hull.pop_back();

        hull.push_back(i);
    };

    for (int k = 0; k < n; k++)
        add(order[k], 2);

    const size_t lower = hull.size() + 1;

    for (int k = n - 1; k >= 0; k--)
        add(order[k], std::max<size_t>(lower, 2));

    return hull;
}

double dist_to_segment(
    double px,
    double py,
    double ax,
    double ay,
    double bx,
    double by
) {
    const double dx = bx - ax;
    const double dy = by - ay;
    const double l2 = dx * dx + dy * dy;
    double t;

    if (l2 > 0.0)
        t = ((px - ax) * dx + (py - ay) * dy) / l2;
    else
        t = 0.0;

    if (t < 0.0)
        t = 0.0;
    else if (t > 1.0)
        t = 1.0;

    const double qx = ax + dx * t - px;
    const double qy = ay + dy * t - py;

    return std::sqrt(qx * qx + qy * qy);
}

double dist_to_ring(
    RingView r,
    double px,
    double py,
    double& edge_len
) {
    edge_len = 0.0;

    if (!r.xy || r.n < 2)
        return 0.0;

    double best = kMax;

    for (int i = 0, j = r.n - 1; i < r.n; j = i++) {
        const double d = dist_to_segment(
            px,
            py,
            r.x(j),
            r.y(j),
            r.x(i),
            r.y(i)
        );

        if (d < best) {
            best = d;
            const double ex = r.x(i) - r.x(j);
            const double ey = r.y(i) - r.y(j);
            edge_len = std::sqrt(ex * ex + ey * ey);
        }
    }

    if (best == kMax)
        return 0.0;

    return best;
}

bool inside_ring(RingView r, double px, double py) {
    if (!r.xy || r.n < 3)
        return false;

    bool inside = false;

    for (int i = 0, j = r.n - 1; i < r.n; j = i++) {
        if ((r.y(i) > py) != (r.y(j) > py) &&
            px < (r.x(j) - r.x(i)) * (py - r.y(i)) / (r.y(j) - r.y(i)) + r.x(i))
            inside = !inside;
    }

    return inside;
}

double offset_grid_step(RingView r, double distance) {
    double cx;
    double cy;
    double ext;

    if (!ring_frame(
            r,
            cx,
            cy,
            ext
        ))
        return 0.0;

    return 1.0 / grid_scale(ext, std::fabs(distance));
}

double round_sagitta_target(double distance, double units_per_mm) {
    if (!(units_per_mm > 0) || std::isinf(units_per_mm))
        units_per_mm = 1.0;

    const double lo = 0.01 * units_per_mm;
    const double hi = 0.05 * units_per_mm;
    const double s = 0.004 * std::fabs(distance);

    if (s < lo)
        return lo;

    return (s > hi ? hi : s);
}

namespace {

/// Keeps the largest loop. When a shrink splits a ring, dropping the other lobes turns lost hole
/// area into solid material, which is the safe side.
const Clipper2Lib::Path64& largest_loop(const Clipper2Lib::Paths64& loops) {
    size_t best = 0;
    double best_area = -1.0;

    for (size_t i = 0; i < loops.size(); i++) {
        const double a = std::fabs(Clipper2Lib::Area(loops[i]));

        if (a > best_area) {
            best_area = a;
            best = i;
        }
    }

    return loops[best];
}

/// The ring grown or shrunk by Clipper2.
Clipper2Lib::Paths64 inflated(
    const Clipper2Lib::Path64& path,
    double distance,
    bool shrink,
    double arc_tolerance
) {
    Clipper2Lib::Paths64 paths{path};
    Clipper2Lib::JoinType join = Clipper2Lib::JoinType::Miter;

    if (shrink) {
        paths = shrinkable(path);
        distance = -distance;
    }

    if (arc_tolerance > 0)
        join = Clipper2Lib::JoinType::Round;

    return Clipper2Lib::InflatePaths(
        paths,
        distance,
        join,
        Clipper2Lib::EndType::Polygon,
        2.0,
        arc_tolerance
    );
}

/// offset_ring on a grid of `scale` steps a unit.
std::vector<double> offset_on_grid(
    RingView r,
    double d,
    bool shrink,
    double round_sagitta,
    double scale
) {
    double cx;
    double cy;
    double ext;

    if (!ring_frame(
            r,
            cx,
            cy,
            ext
        ) ||
        !(d > 0))
        return {};

    Clipper2Lib::Path64 path;
    path.reserve(r.n);

    for (int i = 0; i < r.n; i++)
        path.emplace_back(
            static_cast<int64_t>(std::nearbyint((r.x(i) - cx) * scale)),
            static_cast<int64_t>(std::nearbyint((r.y(i) - cy) * scale))
        );

    // a line or a point is not a ring
    if (Clipper2Lib::TrimCollinear(path).size() < 3)
        return {};

    const bool in_ccw = Clipper2Lib::Area(path) >= 0.0;

    if (!in_ccw)
        std::reverse(path.begin(), path.end());

    // The chord budget is divided by 2.25, as before: the fillets are never coarser than
    // round_sagitta.
    double arc_tolerance = 0.0;

    if (round_sagitta > 0.0)
        arc_tolerance = std::max(1.0, round_sagitta / 2.25 * scale);

    const Clipper2Lib::Paths64 loops = inflated(
        blunt_needles(path, shrink),
        d * scale,
        shrink,
        arc_tolerance
    );

    if (loops.empty())
        return {};

    // Clipper2 leaves kinks of one grid unit where chords of a fine arc meet; they only cost
    // vertices.
    Clipper2Lib::Path64 big = Clipper2Lib::SimplifyPath(largest_loop(loops), 1.0);

    if (big.size() < 3)
        return {};

    if ((Clipper2Lib::Area(big) >= 0.0) != in_ccw)
        std::reverse(big.begin(), big.end());

    std::vector<double> out;
    out.reserve(big.size() * 2);

    for (const Clipper2Lib::Point64& p : big) {
        out.push_back(p.x / scale + cx);
        out.push_back(p.y / scale + cy);
    }

    return out;
}

} // namespace

std::vector<double> offset_ring(
    RingView r,
    double distance,
    bool shrink,
    double round_sagitta
) {
    const double d = std::fabs(distance);
    double cx;
    double cy;
    double ext;

    if (!ring_frame(
            r,
            cx,
            cy,
            ext
        ))
        return {};

    return offset_on_grid(
        r,
        d,
        shrink,
        round_sagitta,
        grid_scale(ext, d)
    );
}

std::vector<double> margin_ring(RingView r, double distance, bool hole) {
    if (!(distance > 0.0))
        return sheet_ring(r, distance, hole);

    double cx;
    double cy;
    double ext;

    if (!ring_frame(
            r,
            cx,
            cy,
            ext
        ))
        return {};

    const double scale = 1e10 / (ext + distance);
    const double less = distance - 2.0 / scale; // what rounding can take is given back

    // Nothing is left of a distance that is itself rounding, as with a margin of half the spacing
    // in inches.
    if (!(less > 0.0))
        return std::vector<double>(r.xy, r.xy + 2 * r.n);

    return offset_on_grid(
        r,
        less,
        !hole,
        0.0,
        scale
    );
}

namespace {

/// One call of sheet_ring with a distance below 0, on the grid. What is forbidden, a hole or the
/// outside of the outline, is made smaller by e, and the parts' own growth has to bring it back. At
/// its corners it does not: the corner of the smaller region lies further than e from the real one
/// (0.41 e further at a right angle), and a part could end that much inside the hole. So the
/// smaller region gets a spike at every such corner, up to e from it. The straight edges stay where
/// they are and parts still fit exactly.
class ForbiddenRegion {
    /// A corner of the ring with its direction into the region.
    struct Corner {
        double x;
        double y;
        double ux; // direction into the region
        double uy;
        double ax; // direction and length of the edge before
        double ay;
        double edge;
        double far; // length of the spike by a distance of 1, 0 = no spike
    };

    const Clipper2Lib::Paths64 drawn; // one ring, counter-clockwise
    const double e;
    const double tol;
    const bool hole;
    double side = -1.0; // 1: the region is on the left of the ring
    std::vector<Corner> corners;

public:
    ForbiddenRegion(const Clipper2Lib::Path64& ring, double distance, bool is_hole)
        : drawn{ring}, e(distance), tol(2e-5 * distance + 3.0), hole(is_hole) {
        if (hole)
            side = 1.0;

        for (size_t i = 0; i < ring.size(); i++)
            corners.push_back(corner(
                ring[(i + ring.size() - 1) % ring.size()], ring[i], ring[(i + 1) % ring.size()]
            ));
    }

    /// The ring moved by e. Where growing it again would leave anything of the region open, as
    /// where a narrow neck closed, everything moves less; empty when only the drawn ring is safe.
    Clipper2Lib::Path64 smaller() const {
        for (double by = e; by > 0.03 * e; by *= 0.85) {
            Clipper2Lib::Path64 ring = moved(by);

            if (ring.size() >= 3 && closed_again(ring))
                return ring;
        }

        return {};
    }

private:
    /// Computes the direction and the angle of a corner.
    Corner corner(
        const Clipper2Lib::Point64& p, const Clipper2Lib::Point64& v, const Clipper2Lib::Point64& q
    ) const {
        const double px = double(v.x - p.x);
        const double py = double(v.y - p.y);
        const double qx = double(q.x - v.x);
        const double qy = double(q.y - v.y);
        const double la = std::hypot(px, py);
        const double lb = std::hypot(qx, qy);
        // len / 2 = sine of half the angle
        const double nx = -(py / la + qy / lb) * side;
        const double ny = (px / la + qx / lb) * side;
        const double len = std::hypot(nx, ny);
        Corner c{double(v.x),
            double(v.y),
            0.0,
            0.0,
            px / la,
            py / la,
            la,
            0.0};

        if ((px * qy - py * qx) * side > 0.0 && len > 1e-3 && (2.0 / len - 1.0) * e > 0.5 * tol) {
            c.ux = nx / len;
            c.uy = ny / len;
            c.far = 2.0 / len;
        }

        return c;
    }

    /// From the corner: `along` its direction, and `dx`, `dy` aside.
    static Clipper2Lib::Point64 at(
        const Corner& c,
        double along,
        double dx = 0.0,
        double dy = 0.0
    ) {
        return Clipper2Lib::Point64(
            std::llround(c.x + c.ux * along + dx), std::llround(c.y + c.uy * along + dy)
        );
    }

    static void add(Clipper2Lib::Paths64& spikes, Clipper2Lib::Path64 spike) {
        if (Clipper2Lib::Area(spike) < 0.0)
            std::reverse(spike.begin(), spike.end());

        spikes.push_back(std::move(spike));
    }

    /// On a round edge, with short sides and shallow corners, the spikes run together.
    static bool joined(const Corner& c, const Corner& d, double by) {
        return d.edge < 2.0 * by && c.far > 0.0 && d.far > 0.0 && std::max(c.far, d.far) < 1.02;
    }

    /// The tips of sharp corners, which the plain offset cuts off.
    Clipper2Lib::Paths64 spikes_of(double by) const {
        Clipper2Lib::Paths64 spikes;
        const size_t n = corners.size();

        for (size_t i = 0; i < n; i++) {
            const Corner& c = corners[i];
            const Corner& next = corners[(i + 1) % n];

            if (!(c.far > 0.0))
                continue;

            const double far = by * c.far;
            const double w = 0.5 * (far - by);
            const double root = far + w + 4.0;

            if (joined(c, next, by))
                add(spikes, {at(c, by),
                                at(c, root),
                                at(next, by * (1.5 * next.far - 0.5) + 4.0),
                                at(next, by)});
            else
                add(spikes, {at(c, by), at(c, root),
                                at(c,
                                    far + 3.0,
                                    next.ax * w,
                                    next.ay * w)});

            if (!joined(corners[(i + n - 1) % n], c, by))
                add(spikes, {at(c, by), at(c, root),
                                at(c,
                                    far + 3.0,
                                    -c.ax * w,
                                    -c.ay * w)});
        }

        return spikes;
    }

    /// The largest piece of the region made smaller by `by`, with its spikes.
    Clipper2Lib::Path64 moved(double by) const {
        using namespace Clipper2Lib;
        const Paths64 spikes = spikes_of(by);
        Paths64 made = InflatePaths(
            hole ? shrinkable(drawn[0]) : drawn,
            -side * by,
            JoinType::Miter,
            EndType::Polygon
        );

        if (hole)
            made = Union(made, Intersect(spikes, drawn, FillRule::NonZero), FillRule::NonZero);
        else
            made =
                Difference(made, Difference(spikes, drawn, FillRule::NonZero), FillRule::NonZero);

        const auto largest =
            std::max_element(made.begin(), made.end(), [](const Path64& a, const Path64& b) {
                return Area(a) < Area(b);
            });

        if (largest == made.end())
            return {};

        return *largest;
    }

    /// Whether growing the ring by e covers the whole region again.
    bool closed_again(const Clipper2Lib::Path64& ring) const {
        using namespace Clipper2Lib;
        const Paths64 back = InflatePaths(
            Paths64{ring},
            side * (e + tol),
            JoinType::Round,
            EndType::Polygon,
            2.0,
            std::max(0.25, 0.25 * tol)
        );
        Paths64 open;

        if (hole)
            open = Difference(drawn, back, FillRule::NonZero);
        else
            open = Difference(back, drawn, FillRule::NonZero);

        if (open.empty())
            return true;

        return InflatePaths(
            open,
            -1.0,
            JoinType::Miter,
            EndType::Polygon
        )
            .empty();
    }
};

} // namespace

std::vector<double> sheet_ring(RingView r, double distance, bool hole) {
    if (distance > 0.0)
        return offset_ring(
            r,
            distance,
            !hole,
            0.0
        );

    const std::vector<double> same(r.xy, r.xy + 2 * std::max(0, r.n));

    if (!(distance < 0.0))
        return same;

    double cx;
    double cy;
    double ext;

    if (!ring_frame(
            r,
            cx,
            cy,
            ext
        ))
        return {};

    const double scale = grid_scale(ext, -distance);
    Clipper2Lib::Path64 ring;

    for (int i = 0; i < r.n; i++)
        ring.emplace_back(std::llround((r.x(i) - cx) * scale), std::llround((r.y(i) - cy) * scale));

    ring = Clipper2Lib::TrimCollinear(ring);

    if (ring.size() < 3)
        return same;

    const bool ccw = Clipper2Lib::Area(ring) >= 0.0;

    if (!ccw)
        std::reverse(ring.begin(), ring.end());

    Clipper2Lib::Path64 moved = ForbiddenRegion(ring, -distance * scale, hole).smaller();

    if (moved.empty())
        return same;

    if (!ccw)
        std::reverse(moved.begin(), moved.end());

    std::vector<double> out;

    for (const Clipper2Lib::Point64& p : moved) {
        out.push_back(double(p.x) / scale + cx);
        out.push_back(double(p.y) / scale + cy);
    }

    return out;
}

namespace {

/// The point furthest from the first one.
int furthest_from_first(RingView r) {
    int far = 0;
    double far_d = -1.0;

    for (int i = 1; i < r.n; i++) {
        const double dx = r.x(i) - r.x(0);
        const double dy = r.y(i) - r.y(0);
        const double d = dx * dx + dy * dy;

        if (d > far_d) {
            far_d = d;
            far = i;
        }
    }

    return far;
}

/// Keeps the point between a and b that is furthest from their line, and so on in both halves,
/// until none is further than eps.
void keep_furthest(
    RingView r,
    double eps,
    std::pair<int, int> span,
    std::vector<char>& keep
) {
    std::vector<std::pair<int, int>> spans{span};

    while (!spans.empty()) {
        const auto [a, b] = spans.back();
        spans.pop_back();
        const int bi = b % r.n;
        double worst = -1.0;
        int at = -1;

        for (int i = a + 1; i < b; i++) {
            const double d = dist_to_segment(
                r.x(i),
                r.y(i),
                r.x(a),
                r.y(a),
                r.x(bi),
                r.y(bi)
            );

            if (d > worst) {
                worst = d;
                at = i;
            }
        }

        if (worst > eps) {
            keep[at] = 1;
            spans.emplace_back(at, b);
            spans.emplace_back(a, at);
        }
    }
}

} // namespace

std::vector<int> rdp_ring(RingView r, double eps, const unsigned char* locked) {
    const int n = std::max(0, r.n);
    std::vector<int> all(n);

    for (int i = 0; i < n; i++)
        all[i] = i;

    if (!r.xy || n <= 3 || !(eps > 0.0))
        return all;

    // Fixed vertices: the first one, the one furthest from it, and the locked ones.
    std::vector<int> fixed;
    const int far = furthest_from_first(r);

    for (int i = 0; i < n; i++)
        if (i == 0 || i == far || (locked && locked[i]))
            fixed.push_back(i);

    std::vector<char> keep(n, 0);

    for (size_t k = 0; k < fixed.size(); k++) {
        keep[fixed[k]] = 1;
        keep_furthest(
            r,
            eps, {fixed[k], k + 1 < fixed.size() ? fixed[k + 1] : n},
            keep
        );
    }

    std::vector<int> res;

    for (int i = 0; i < n; i++)
        if (keep[i])
            res.push_back(i);

    if (res.size() >= 3)
        return res;

    return all;
}

double sagitta_budget(
    double seg_diag,
    double ring_diag,
    double seg_fraction,
    double ring_fraction,
    double tol
) {
    double b = seg_fraction * seg_diag;

    if (ring_diag > 0.0 && ring_fraction > 0.0)
        b = std::min(b, ring_fraction * ring_diag);

    return std::max(tol, b);
}

int divisions_for_turn(double turn_angle, double step_angle, int cap) {
    cap = std::max(1, cap);

    if (!(turn_angle > 0.0) || !(step_angle > 0.0))
        return 1;

    const double raw = std::ceil(turn_angle / step_angle);

    if (!(raw >= 1.0))
        return 1;

    if (raw >= cap)
        return cap;

    return static_cast<int>(raw);
}

double worst_sagitta(
    const CurvePoint& at,
    const std::vector<double>& ts,
    double t_end,
    int probes
) {
    probes = std::max(1, probes);
    double worst = 0.0;

    for (size_t d = 0; d < ts.size(); d++) {
        const double a = ts[d];
        double b;

        if (d + 1 < ts.size())
            b = ts[d + 1];
        else
            b = t_end;

        if (!(std::fabs(b - a) > 0.0))
            continue;

        double ax;
        double ay;
        double bx;
        double by;
        at(a, ax, ay);
        at(b, bx, by);

        for (int q = 1; q <= probes; q++) {
            double px;
            double py;
            at(a + (b - a) * (q / static_cast<double>(probes + 1)), px, py);
            worst = std::max(
                worst, dist_to_segment(
                           px,
                           py,
                           ax,
                           ay,
                           bx,
                           by
                       )
            );
        }
    }

    return worst;
}

int divisions_for_sagitta(
    const CurvePoint& at,
    const CurveDivide& divide,
    int n0,
    int cap,
    double dev_tol,
    double t_end,
    int probes
) {
    cap = std::max(1, cap);
    int n = std::min(cap, std::max(1, n0));

    if (!(dev_tol > 0.0))
        return n;

    for (int pass = 0; pass < 8 && n < cap; pass++) {
        const std::vector<double> ts = divide(n);

        if (ts.empty())
            break;

        const double worst = worst_sagitta(
            at,
            ts,
            t_end,
            probes
        );

        if (!(worst > dev_tol))
            break;

        const double bumped = std::ceil(n * std::sqrt(worst / dev_tol)); // sagitta falls with 1/n^2

        if (bumped <= n)
            break;

        if (bumped > cap)
            n = cap;
        else
            n = static_cast<int>(bumped);
    }

    return n;
}

double max_escape(
    RingView r,
    const CurvePoint& at,
    const std::vector<double>& seeds,
    bool outside,
    int probes_per_chord,
    int budget,
    int& probes
) {
    probes = 0;

    if (!r.xy || r.n < 3 || seeds.size() < 2)
        return 0.0;

    budget = std::max(256, budget);
    EscapeScan scan(
        r,
        at,
        outside,
        std::max(2, probes_per_chord)
    );
    // The budget is shared out per interval, so one difficult stretch cannot starve the rest.
    const int per_interval = std::max(64, budget / static_cast<int>(seeds.size() - 1));
    double worst = 0.0;
    EscapeScan::Probe a = scan.eval(seeds[0]);

    for (size_t i = 1; i < seeds.size(); i++) {
        const EscapeScan::Probe b = scan.eval(seeds[i]);
        scan.limit = scan.probes + per_interval;
        worst = std::max(
            worst, scan.scan(
                       seeds[i - 1],
                       seeds[i],
                       a,
                       b,
                       0
                   )
        );
        a = b;
    }

    probes = scan.probes;

    return worst;
}

} // namespace on_core
