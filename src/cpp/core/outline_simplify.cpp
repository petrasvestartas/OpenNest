#include "outline_simplify.h"

#include <algorithm>
#include <cmath>

#include "clipper2/clipper.h"

namespace on_core {
namespace {

using Clipper2Lib::Path64;

using Clipper2Lib::Paths64;

using Clipper2Lib::Point64;

constexpr double GRID = 1e7; // integer steps per model unit
constexpr double ON_EDGE = 1e-9;

using Ring = std::vector<double>;

RingView view(const Ring& r) {
    return {static_cast<int>(r.size() / 2), r.data()};
}

bool is_ring(const Ring& r) {
    return r.size() >= 6;
}

/// A ring on the grid.
Path64 to_grid(const Ring& r) {
    Path64 p;

    for (size_t i = 0; i + 1 < r.size(); i += 2)
        p.emplace_back(
            static_cast<int64_t>(std::nearbyint(r[i] * GRID)),
            static_cast<int64_t>(std::nearbyint(r[i + 1] * GRID))
        );

    return p;
}

Ring from_grid(const Path64& p) {
    Ring r;

    for (const Point64& q : p) {
        r.push_back(static_cast<double>(q.x) / GRID);
        r.push_back(static_cast<double>(q.y) / GRID);
    }

    return r;
}

/// The loop with the largest area, null when there is none.
const Path64* largest(const Paths64& loops) {
    const Path64* best = nullptr;
    double area = -1;

    for (const Path64& l : loops) {
        const double a = std::fabs(Clipper2Lib::Area(l));

        if (a > area) {
            area = a;
            best = &l;
        }
    }

    return best;
}

/// Starts the loop at the vertex after the lowest one (the right one of two), where Clipper1 used
/// to start. Douglas-Peucker keeps the first and last vertex, so its result depends on this.
void start_after_lowest(Path64& p) {
    const auto low = std::min_element(p.begin(), p.end(), [](const Point64& a, const Point64& b) {
        return a.y < b.y || (a.y == b.y && a.x > b.x);
    });
    std::rotate(p.begin(), low + 1 == p.end() ? p.begin() : low + 1, p.end());
}

// ---- CleanPolygon of Clipper1, which Clipper2 no longer has ----

double line_distance2(const Point64& p, const Point64& a, const Point64& b) {
    const double A = static_cast<double>(a.y - b.y);
    const double B = static_cast<double>(b.x - a.x);
    const double c = A * static_cast<double>(p.x) + B * static_cast<double>(p.y) -
                     (A * static_cast<double>(a.x) + B * static_cast<double>(a.y));

    return c * c / (A * A + B * B);
}

/// Measures the point that lies between the other two.
bool nearly_collinear(
    const Point64& a,
    const Point64& b,
    const Point64& c,
    double d2
) {
    const bool wide = std::llabs(a.x - b.x) > std::llabs(a.y - b.y);
    int64_t pa;

    if (wide)
        pa = a.x;
    else
        pa = a.y;

    int64_t pb;

    if (wide)
        pb = b.x;
    else
        pb = b.y;

    int64_t pc;

    if (wide)
        pc = c.x;
    else
        pc = c.y;

    if ((pa > pb) == (pa < pc))
        return line_distance2(a, b, c) < d2;

    if ((pb > pa) == (pb < pc))
        return line_distance2(b, a, c) < d2;

    return line_distance2(c, a, b) < d2;
}

bool close_together(const Point64& a, const Point64& b, double d2) {
    const double dx = static_cast<double>(a.x) - static_cast<double>(b.x);
    const double dy = static_cast<double>(a.y) - static_cast<double>(b.y);

    return dx * dx + dy * dy <= d2;
}

/// The path without points that are closer than the distance to their neighbours or their line.
Path64 clean(const Path64& path, double distance) {
    const int n = static_cast<int>(path.size());
    const double d2 = distance * distance;
    std::vector<int> next(n);
    std::vector<int> prev(n);
    std::vector<char> done(n, 0);

    for (int i = 0; i < n; i++) {
        next[i] = (i + 1) % n;
        prev[i] = (i + n - 1) % n;
    }

    int count = n;
    int op = 0;
    const auto drop = [&](int i) {
        next[prev[i]] = next[i];
        prev[next[i]] = prev[i];
        done[prev[i]] = 0;
        count--;

        return prev[i];
    };

    while (n > 0 && !done[op] && next[op] != prev[op]) {
        const Point64& p = path[prev[op]];
        const Point64& c = path[op];
        const Point64& q = path[next[op]];

        if (close_together(c, p, d2)) {
            op = drop(op);
        } else if (close_together(p, q, d2)) {
            drop(next[op]);
            op = drop(op);
        } else if (nearly_collinear(
                       p,
                       c,
                       q,
                       d2
                   )) {
            op = drop(op);
        } else {
            done[op] = 1;
            op = next[op];
        }
    }

    Path64 out;

    for (int i = 0; count >= 3 && i < count; i++, op = next[op])
        out.push_back(path[op]);

    return out;
}

/// Largest loop without self-intersections, coincident or collinear vertices; the input when none
/// is left.
Ring clean_ring(const Ring& r, double tolerance) {
    Clipper2Lib::Clipper64 clipper;
    clipper.PreserveCollinear(false);
    clipper.AddSubject({to_grid(r)});
    Paths64 loops;
    clipper.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, loops);
    const Path64* best = largest(loops);

    if (!best)
        return r;

    Path64 loop = *best;
    start_after_lowest(loop);
    const Ring out = from_grid(clean(loop, 0.01 * tolerance * GRID));

    if (is_ring(out))
        return out;

    return r;
}

/// Douglas-Peucker on the open chain from the first to the last vertex.
Ring reduce(const Ring& r, double amount) {
    const RingView v = view(r);
    std::vector<char> keep(v.n, 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<int, int>> spans{{0, v.n - 1}};

    while (!spans.empty()) {
        const auto [first, last] = spans.back();
        spans.pop_back();
        double worst = amount * amount;
        int at = -1;

        for (int i = first + 1; i < last; i++) {
            double x = v.x(first);
            double y = v.y(first);
            const double dx = v.x(last) - x;
            const double dy = v.y(last) - y;

            if (dx != 0 || dy != 0) {
                const double t = ((v.x(i) - x) * dx + (v.y(i) - y) * dy) / (dx * dx + dy * dy);

                if (t > 1) {
                    x = v.x(last);
                    y = v.y(last);
                } else if (t > 0) {
                    x += dx * t;
                    y += dy * t;
                }
            }

            const double ex = v.x(i) - x;
            const double ey = v.y(i) - y;
            const double d2 = ex * ex + ey * ey;

            if (d2 > worst) {
                worst = d2;
                at = i;
            }
        }

        if (at < 0)
            continue;

        keep[at] = 1;
        spans.push_back({first, at});
        spans.push_back({at, last});
    }

    Ring out;

    for (int i = 0; i < v.n; i++)
        if (keep[i]) {
            out.push_back(v.x(i));
            out.push_back(v.y(i));
        }

    return out;
}

struct Normal {
    double x;
    double y;
};

Normal normal_of(const Path64& path, size_t edge) {
    const Point64& a = path[edge];
    const Point64& b = path[(edge + 1) % path.size()];
    const double dx = static_cast<double>(b.x - a.x);
    const double dy = static_cast<double>(b.y - a.y);
    const double f = 1.0 / std::sqrt(dx * dx + dy * dy);

    return Normal{dy * f, -(dx * f)};
}

/// The outline moved out by d, with arcs around its corners; it crosses itself at inner corners.
Path64 raw_dilation(const Path64& path, double d) {
    const double sagitta = std::min(std::max(1.0, 0.1 * d), 0.25 * d);
    const double step = 2.0 * std::acos(1.0 - sagitta / d);
    const double c = std::cos(step);
    const double s = std::sin(step);
    Path64 raw;
    Normal in = normal_of(path, path.size() - 1);

    for (size_t i = 0; i < path.size(); i++) {
        const Normal out = normal_of(path, i);
        const auto add = [&](const Normal& v) {
            raw.emplace_back(
                std::llround(static_cast<double>(path[i].x) + v.x * d),
                std::llround(static_cast<double>(path[i].y) + v.y * d)
            );
        };
        const double turn = in.x * out.y - out.x * in.y;
        const double straight = in.x * out.x + in.y * out.y;
        add(in);

        if (std::fabs(turn * d) < 1.0 && straight > 0) {
            // no corner
        } else if (turn < 0 && std::fabs(turn * d) >= 1.0) {
            raw.push_back(path[i]);
            add(out);
        } else {
            const double angle = std::atan2(std::clamp(turn, -1.0, 1.0), straight);
            Normal v = in;

            for (long long k = std::max(1LL, std::llround(std::fabs(angle) / step)); k > 1; k--) {
                v = {v.x * c - s * v.y, v.x * s + v.y * c};
                add(v);
            }

            add(out);
        }

        in = out;
    }

    return raw;
}

/// Grows the outline with round corners; the largest loop of the result. Clipper2's own offset cuts
/// the arcs into up to 1.5 times as many chords, so the raw outline is built here and only united
/// by Clipper2.
Ring dilate(const Ring& r, double distance) {
    Path64 path = to_grid(r);
    path.erase(std::unique(path.begin(), path.end()), path.end());

    while (path.size() > 1 && path.front() == path.back())
        path.pop_back();

    if (path.size() < 3)
        return {};

    if (Clipper2Lib::Area(path) < 0)
        std::reverse(path.begin(), path.end());

    Clipper2Lib::Clipper64 clipper;
    clipper.PreserveCollinear(false);
    clipper.AddSubject({raw_dilation(path, distance * GRID)});
    Paths64 loops;
    clipper.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::Positive, loops);
    const Path64* best = largest(loops);

    if (!best)
        return {};

    Path64 loop = *best;
    start_after_lowest(loop);

    return from_grid(loop);
}

bool holds(const Ring& r, double x, double y) {
    double edge;
    return inside_ring(view(r), x, y) || dist_to_ring(
                                             view(r),
                                             x,
                                             y,
                                             edge
                                         ) <= ON_EDGE;
}

bool holds_all(const Ring& r, const Ring& points) {
    if (!is_ring(r))
        return false;

    for (size_t i = 0; i < points.size(); i += 2)
        if (!holds(r, points[i], points[i + 1]))
            return false;

    return true;
}

} // namespace

std::vector<double> simplify_outline(RingView outline, double amount, double& offset_used) {
    offset_used = 0.0;

    if (outline.n < 3)
        return {};

    const Ring original(outline.xy, outline.xy + 2 * outline.n);
    double tolerance;

    if (amount > 0)
        tolerance = amount;
    else
        tolerance = 0.1;

    const Ring work = clean_ring(original, tolerance);

    if (amount <= 0)
        return work;

    Ring simple = reduce(work, amount);
    simple = clean_ring(is_ring(simple) ? simple : work, tolerance);

    double escape = 0.0;
    double edge;

    for (int i = 0; i < outline.n; i++)
        if (!holds(simple, outline.x(i), outline.y(i)))
            escape = std::max(
                escape, dist_to_ring(
                            view(simple),
                            outline.x(i),
                            outline.y(i),
                            edge
                        )
            );

    Ring result = simple;

    if (escape > 1e-12) {
        // The margin covers the chords of the round corners and the rounding to the grid.
        const double distance = escape * 1.15 + 16.0 / GRID;
        const Ring grown = dilate(simple, distance);

        if (is_ring(grown)) {
            result = grown;
            offset_used = distance;
        }
    }

    if (holds_all(result, original))
        return result;

    // Certain way: the original grown by `amount`, then reduced by at most half of that.
    const Ring grown = dilate(work, amount);

    if (!is_ring(grown))
        return result;

    offset_used = amount;
    const Ring reduced = clean_ring(reduce(grown, 0.5 * amount), tolerance);

    if (holds_all(reduced, original))
        return reduced;

    return grown;
}

} // namespace on_core
