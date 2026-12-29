#include "clearance.h"
#include "unit_scale.h"

#include <algorithm>
#include <cmath>

#include "clipper2/clipper.h"
#include "ring_index.h"

namespace on_core {
namespace {

using Clipper2Lib::Path64;

using Clipper2Lib::Paths64;

using Clipper2Lib::Point64;

struct Vec {
    double x;
    double y;
};

Vec operator+(Vec a, Vec b) {
    return {a.x + b.x, a.y + b.y};
}

Vec operator-(Vec a, Vec b) {
    return {a.x - b.x, a.y - b.y};
}

Vec operator*(Vec a, double s) {
    return {a.x * s, a.y * s};
}

double cross(Vec a, Vec b) {
    return a.x * b.y - a.y * b.x;
}

double dot(Vec a, Vec b) {
    return a.x * b.x + a.y * b.y;
}

double signed_area(const std::vector<Vec>& p) {
    double a = 0.0;

    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        a += cross(p[j], p[i]);

    return 0.5 * a;
}

/// Offset of a counter-clockwise ring by d (negative: inward) before crossings are resolved. An arc
/// is replaced by edges that touch it, at most `excess` outside.
std::vector<Vec> raw_offset(const std::vector<Vec>& p, double d, double excess) {
    const size_t n = p.size();
    const double r = std::fabs(d);
    const double step = 2.0 * std::acos(r / (r + excess));
    std::vector<Vec> normal(n);
    std::vector<Vec> out;

    for (size_t i = 0; i < n; i++) {
        const Vec e = p[(i + 1) % n] - p[i];
        normal[i] = Vec{e.y, -e.x} * (1.0 / std::hypot(e.x, e.y));
    }

    for (size_t i = 0; i < n; i++) {
        const Vec a = normal[(i + n - 1) % n];
        const Vec b = normal[i];
        const double turn = std::atan2(cross(a, b), dot(a, b));

        if (turn * d <
            0.0) { // inner corner: the detour over the vertex lets the union remove what is folded over
            out.push_back(p[i] + a * d);
            out.push_back(p[i]);
            out.push_back(p[i] + b * d);
            continue;
        }

        const int edges = std::max(1, static_cast<int>(std::ceil(std::fabs(turn) / step - 1e-9)));
        const double half = 0.5 * turn / edges;
        const double reach = d / std::cos(half);

        for (int k = 0; k < edges; k++) {
            const double t = (2 * k + 1) * half;
            const double c = std::cos(t);
            const double s = std::sin(t);
            out.push_back(p[i] + Vec{a.x * c - a.y * s, a.x * s + a.y * c} * reach);
        }
    }

    return out;
}

/// Reduces the vertices of an outline that may only grow. Two moves, cheap ones first:
///   fill      a vertex of an inner corner goes, when it lies at most the allowance below the line
///             between its neighbours
///   collapse  an edge between two outer corners goes: the edges beside it are extended until they
///             meet
class Reducer {
public:
    Reducer(
        std::vector<Vec> ring,
        RingView part,
        double distance,
        double excess
    )
        : p_(std::move(ring)),
          part_(part),
          distance_(distance),
          excess_(excess),
          n_(static_cast<int>(p_.size())),
          left_(n_) {
        next_.resize(n_), prev_.resize(n_), over_.resize(n_);

        for (int i = 0; i < n_; i++) {
            next_[i] = (i + 1) % n_;
            prev_[i] = (i + n_ - 1) % n_;
            over_[i] = beyond(p_[i]);
        }
    }

    /// Removes points until none can go within the allowed excess.
    std::vector<Vec> run() {
        for (double limit = excess_ / 256.0;; limit = std::min(excess_, 4.0 * limit)) {
            int at = first_;
            int still = 0; // moves are tried all the way round until none is possible

            while (still <= left_ && left_ > 4) {
                const bool moved = fill(at, limit) || collapse(at, limit);

                if (moved)
                    still = 0;
                else
                    still = still + 1;

                at = next_[at];
            }

            if (limit >= excess_)
                break;
        }

        std::vector<Vec> out;

        for (int k = 0, i = first_; k < left_; k++, i = next_[i])
            out.push_back(p_[i]);

        return out;
    }

private:
    /// How far a point lies outside the exact offset.
    double beyond(Vec q) {
        double edge;
        return std::max(0.0, part_.distance(q.x, q.y, edge) - distance_);
    }

    /// Fills a shallow inward corner by dropping its point.
    bool fill(int i, double limit) {
        const int a = prev_[i];
        const int c = next_[i];
        const Vec chord = p_[c] - p_[a];
        const double length = std::hypot(chord.x, chord.y);
        const double turn = cross(p_[i] - p_[a], p_[c] - p_[i]);

        if (turn > 0.0 || !(length > 0.0) || dot(p_[i] - p_[a], chord) < 0.0 ||
            dot(p_[c] - p_[i], chord) < 0.0)
            return false;

        const double over = -turn / length + over_[i];

        if (over > limit || !clear(
                                p_[a],
                                p_[c],
                                a,
                                c
                            ))
            return false;

        over_[a] = std::max(over_[a], over);
        over_[c] = std::max(over_[c], over);
        remove(i);

        return true;
    }

    /// Replaces the edge b-c by the point where its neighbours meet.
    bool collapse(int b, double limit) {
        const int a = prev_[b];
        const int c = next_[b];
        const int d = next_[c];
        const Vec in = p_[b] - p_[a];
        const Vec edge = p_[c] - p_[b];
        const Vec out = p_[d] - p_[c];
        const double turn = cross(in, out);
        const double length = std::hypot(edge.x, edge.y);

        if (cross(in, edge) <= 0.0 || cross(edge, out) <= 0.0 ||
            turn <= 1e-12 * std::hypot(in.x, in.y) * std::hypot(out.x, out.y))
            return false;

        const Vec tip = p_[b] + in * (cross(edge, out) / turn);

        if (cross(edge, p_[b] - tip) / length > limit)
            return false;

        const double over = beyond(tip);

        if (over > limit ||
            !clear(
                p_[b],
                tip,
                a,
                c
            ) ||
            !clear(
                tip,
                p_[c],
                b,
                d
            ))
            return false;

        p_[b] = tip;
        over_[b] = std::max({over, over_[b], over_[c]});
        remove(c);

        return true;
    }

    /// No edge crosses the new one from u to v, apart from those that end at its neighbours.
    bool clear(
        Vec u,
        Vec v,
        int skip_a,
        int skip_b
    ) const {
        const double x0 = std::min(u.x, v.x);
        const double x1 = std::max(u.x, v.x);
        const double y0 = std::min(u.y, v.y);
        const double y1 = std::max(u.y, v.y);

        for (int k = 0, i = first_; k < left_; k++, i = next_[i]) {
            const int j = next_[i];
            const Vec s = p_[i];
            const Vec t = p_[j];

            if (std::max(s.x, t.x) < x0 || std::min(s.x, t.x) > x1 || std::max(s.y, t.y) < y0 ||
                std::min(s.y, t.y) > y1)
                continue;

            if (i == skip_a || j == skip_a || i == skip_b || j == skip_b)
                continue;

            if (cross(v - u, s - u) * cross(v - u, t - u) <= 0.0 &&
                cross(t - s, u - s) * cross(t - s, v - s) <= 0.0)
                return false;
        }

        return true;
    }

    void remove(int i) {
        next_[prev_[i]] = next_[i];
        prev_[next_[i]] = prev_[i];

        if (first_ == i)
            first_ = next_[i];

        left_--;
    }

    std::vector<Vec> p_;
    RingIndex part_;
    double distance_;
    double excess_;
    int n_;
    int left_;
    int first_ = 0;
    std::vector<int> next_;
    std::vector<int> prev_;
    std::vector<double> over_;
};

/// The ring around `centre` with its solid side on the left: a hole runs clockwise.
std::vector<Vec> solid_left(
    RingView r,
    Vec centre,
    bool hole,
    bool& reversed
) {
    std::vector<Vec> ring;

    for (int i = 0; i < r.n; i++)
        ring.push_back(Vec{r.x(i), r.y(i)} - centre);

    reversed = (signed_area(ring) < 0.0) != hole;

    if (reversed)
        std::reverse(ring.begin(), ring.end());

    return ring;
}

std::vector<double> flat(const std::vector<Vec>& ring, Vec shift) {
    std::vector<double> xy;

    for (const Vec& q : ring) {
        xy.push_back(q.x + shift.x);
        xy.push_back(q.y + shift.y);
    }

    return xy;
}

} // namespace

std::vector<double> reduce_ring(RingView r, double allowance, bool hole) {
    const std::vector<double> same(r.xy, r.xy + 2 * r.n);

    if (r.n < 5 || !(allowance > 0.0))
        return same;

    const Vec centre{r.x(0), r.y(0)};
    bool reversed;
    const std::vector<Vec> ring = solid_left(
        r,
        centre,
        hole,
        reversed
    );
    const std::vector<double> part = flat(ring, {0.0, 0.0});
    std::vector<Vec> out = Reducer(
        ring, {r.n, part.data()},
        0.0,
        allowance
    )
                               .run();

    if (out.size() < 3 || out.size() == ring.size())
        return same; // nothing removed: not even rounded

    if (reversed)
        std::reverse(out.begin(), out.end());

    return flat(out, centre);
}

namespace {

/// Around its centre, without points on top of each other.
std::vector<Vec> clean_ring(RingView r, const Vec& centre, double step) {
    std::vector<Vec> ring;

    for (int i = 0; i < r.n; i++) {
        const Vec q = Vec{r.x(i), r.y(i)} - centre;

        if (ring.empty() || std::hypot(q.x - ring.back().x, q.y - ring.back().y) > step)
            ring.push_back(q);
    }

    while (
        ring.size() > 1 && std::hypot(ring[0].x - ring.back().x, ring[0].y - ring.back().y) <= step)
        ring.pop_back();

    return ring;
}

/// The largest loop of the exact offset, for a ring that runs to the left. Empty when none is left.
std::vector<Vec> grown(
    const std::vector<Vec>& ring,
    double reach,
    double sagitta,
    double scale
) {
    Path64 path;

    for (const Vec& q : raw_offset(ring, reach, sagitta))
        path.emplace_back(std::llround(q.x * scale), std::llround(q.y * scale));

    const Paths64 loops = Clipper2Lib::Union(Paths64{path}, Clipper2Lib::FillRule::Positive);
    const Path64* best = nullptr;

    for (const Path64& loop : loops)
        if (!best || std::fabs(Clipper2Lib::Area(loop)) > std::fabs(Clipper2Lib::Area(*best)))
            best = &loop;

    std::vector<Vec> out;

    if (best && best->size() >= 3)
        for (const Point64& q : *best)
            out.push_back(Vec{static_cast<double>(q.x), static_cast<double>(q.y)} * (1.0 / scale));

    return out;
}

} // namespace

std::vector<double> clearance_ring(
    RingView r,
    double distance,
    bool shrink,
    double excess
) {
    const double d = std::fabs(distance);

    if (!r.xy || r.n < 3 || !(d > 0.0))
        return {};

    if (!(excess > 0.0))
        excess = CLEARANCE_SHARE * d;

    // Grid steps follow the size of the ring, so that millimetre and metre models come out alike.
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

    const Vec centre{0.5 * (x0 + x1), 0.5 * (y0 + y1)};
    const double scale = 1e10 / (std::max(x1 - x0, y1 - y0) + 2.0 * d);
    const double step = 1.0 / scale;

    if (!std::isfinite(scale))
        return {};

    std::vector<Vec> ring = clean_ring(r, centre, step);

    if (ring.size() < 3)
        return {};

    const double area = signed_area(ring);

    // a line is not a ring
    if (std::fabs(area) <= step * (x1 - x0 + y1 - y0))
        return {};

    if (area < 0.0)
        std::reverse(ring.begin(), ring.end());

    // Parts and gaps that add up to exactly the sheet must fit: rounding here or in a solver must
    // not cost a sheet.
    const double reach = d - std::max(1e-6 * d, 4.0 * step);
    std::vector<Vec> out = grown(
        ring,
        shrink ? -reach : reach,
        0.98 * excess,
        scale
    );

    if (out.empty())
        return {};

    // The reducer lets an outline grow to its right, so a hole goes in clockwise.
    if (shrink)
        std::reverse(out.begin(), out.end());

    const std::vector<double> part = flat(ring, {0.0, 0.0});
    out = Reducer(
        std::move(out), {static_cast<int>(ring.size()), part.data()},
        d,
        excess
    )
              .run();

    if ((area < 0.0) != shrink)
        std::reverse(out.begin(), out.end());

    return flat(out, centre);
}

double nfp_enlargement(const std::vector<double>& sheet_xy) {
    double side = 0.0;

    for (double v : sheet_xy)
        side = std::max(side, std::fabs(v));

    return enlargement(side);
}

} // namespace on_core
