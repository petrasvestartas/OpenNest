// Rings in the plane: lengths, fewer points, rigid moves, and the area two of them share.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "clipper2/clipper.h"
#include "../../geometry/ring_math.h"
#include "../surface_develop.h"
#include "../unroll.h"

namespace on_core::unrolling {

using Ring = std::vector<Point2a>;

using Clipper2Lib::Path64;

using Clipper2Lib::Paths64;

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

inline double distance(const Point2a& a, const Point2a& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1]);
}

inline double signed_area(const Ring& r) {
    double a = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        a += r[j][0] * r[i][1] - r[i][0] * r[j][1];

    return 0.5 * a;
}

inline double open_length(const Ring& line) {
    double l = 0;

    for (size_t i = 1; i < line.size(); i++)
        l += distance(line[i - 1], line[i]);

    return l;
}

inline double closed_length(const Ring& ring) {
    if (ring.empty())
        return 0.0;

    return open_length(ring) + distance(ring.back(), ring.front());
}

/// `count` points at equal steps of length along an open polyline.
inline Ring at_equal_steps(const Ring& line, int count) {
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
inline double apart(const Ring& a, const Ring& b) {
    const int PROBES = 33; // a crease that agrees at 33 places along it agrees
    const Ring pa = at_equal_steps(a, PROBES);
    const Ring pb = at_equal_steps(b, PROBES);
    double worst = 0;

    for (int k = 0; k < PROBES; k++)
        worst = std::max(worst, distance(pa[k], pb[k]));

    return worst;
}

/// Douglas-Peucker on an open polyline: both ends stay.
inline Ring thinned_line(const Ring& line, double eps) {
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
inline std::vector<size_t> kept_from(const Ring& ring, size_t start, double eps) {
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
inline Ring thinned_ring(const Ring& ring, double eps) {
    std::vector<size_t> kept = kept_from(ring, 0, eps);

    if (kept.size() > 3)
        kept = kept_from(ring, kept[kept.size() / 2], eps);

    Ring out;

    for (size_t i : kept)
        out.push_back(ring[i]);

    return out;
}

/// Makes a ring run counter-clockwise (or clockwise).
inline void turn_ring(Ring& ring, bool counter_clockwise) {
    if ((signed_area(ring) > 0) != counter_clockwise)
        std::reverse(ring.begin(), ring.end());
}

inline Paths64 on_grid(const std::vector<Ring>& rings, double scale) {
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
inline double shared_area(const std::vector<Ring>& a, const std::vector<Ring>& b, double scale) {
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

inline Box box_of(const std::vector<Ring>& rings) {
    Box box;

    for (const Ring& ring : rings)
        for (const Point2a& p : ring)
            box.add(p);

    return box;
}

} // namespace on_core::unrolling
