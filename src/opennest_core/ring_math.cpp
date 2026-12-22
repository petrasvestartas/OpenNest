#include "ring_math.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "clipper2/clipper.h"

namespace on_core {

namespace {

constexpr double kMax = std::numeric_limits<double>::max();

// Centre and half-extent of the ring. The integer grid is anchored at the centre, so its resolution
// depends on the ring's size and not on where the ring sits in the model.
bool ring_frame(RingView r, double& cx, double& cy, double& ext) {
    cx = cy = ext = 0.0;
    if (!r.xy || r.n < 3) return false;
    double x0 = r.x(0), x1 = x0, y0 = r.y(0), y1 = y0;
    for (int i = 1; i < r.n; i++) {
        x0 = std::min(x0, r.x(i)); x1 = std::max(x1, r.x(i));
        y0 = std::min(y0, r.y(i)); y1 = std::max(y1, r.y(i));
    }
    cx = 0.5 * (x0 + x1);
    cy = 0.5 * (y0 + y1);
    ext = std::max(0.5 * (x1 - x0), 0.5 * (y1 - y0));
    return true;
}

double grid_scale(double ext, double d) {
    const double scale = std::min(1e6, 1e8 / std::max(1.0, ext + d));
    return scale < 1.0 ? 1.0 : scale;
}

// Clipper2 insets a tip sharper than about 2.6 degrees (cosine of the turn below -0.999) by slightly less
// than asked. Cutting such tips back by a few grid units gives two ordinary corners and an exact inset.
// Expects a counter-clockwise path; only the tips that the offset moves inwards are touched.
Clipper2Lib::Path64 blunt_needles(const Clipper2Lib::Path64& path, bool shrink) {
    constexpr double kCut = 100.0;   // grid units
    Clipper2Lib::Path64 out;
    const size_t n = path.size();
    for (size_t i = 0; i < n; i++) {
        const auto &p = path[(i + n - 1) % n], &c = path[i], &q = path[(i + 1) % n];
        const double ax = double(c.x - p.x), ay = double(c.y - p.y);
        const double bx = double(q.x - c.x), by = double(q.y - c.y);
        const double la = std::hypot(ax, ay), lb = std::hypot(bx, by);
        const double turn = ax * by - ay * bx;
        const bool needle = la > 2 * kCut && lb > 2 * kCut && (shrink ? turn > 0 : turn < 0) &&
                            ax * bx + ay * by < -0.998 * la * lb;
        if (!needle) { out.push_back(c); continue; }
        out.emplace_back(std::llround(c.x - ax / la * kCut), std::llround(c.y - ay / la * kCut));
        out.emplace_back(std::llround(c.x + bx / lb * kCut), std::llround(c.y + by / lb * kCut));
    }
    return out;
}

// Answers the same as dist_to_ring and inside_ring, to the last bit, for many points on one ring. Runs of consecutive
// segments share a bounding box, and runs that cannot matter are skipped. The segment that was nearest last time is
// looked at first: the probes of a curve follow each other, so it is nearly always close to the best one.
class RingIndex {
public:
    explicit RingIndex(RingView r) : ring_(r) {
        const int size = std::max(8, static_cast<int>(std::sqrt(0.5 * r.n)));
        double largest = 0.0;
        for (int i = 0; i < 2 * r.n; i++) largest = std::max(largest, std::fabs(r.xy[i]));
        // dist_to_segment rounds the nearest point, which may then lie this far outside the box.
        slack_ = 8 * std::numeric_limits<double>::epsilon() * largest;
        for (int first = 0; first < r.n; first += size) {
            Run run{first, std::min(r.n, first + size), kMax, kMax, -kMax, -kMax};
            for (int i = first - 1; i < run.end; i++) {   // segment i goes from vertex i - 1 to vertex i
                const int k = i < 0 ? r.n - 1 : i;
                run.x0 = std::min(run.x0, r.x(k)); run.x1 = std::max(run.x1, r.x(k));
                run.y0 = std::min(run.y0, r.y(k)); run.y1 = std::max(run.y1, r.y(k));
            }
            runs_.push_back(run);
        }
    }

    double distance(double px, double py, double& edge_len) {
        int at = nearest_;
        double best = segment_distance(at, px, py);
        for (const Run& run : runs_) {
            const double dx = std::max({0.0, run.x0 - slack_ - px, px - run.x1 - slack_});
            const double dy = std::max({0.0, run.y0 - slack_ - py, py - run.y1 - slack_});
            if ((dx * dx + dy * dy) * (1 - 1e-14) > best * best) continue;
            for (int i = run.first; i < run.end; i++) {
                const double d = segment_distance(i, px, py);
                if (d < best || (d == best && i < at)) { best = d; at = i; }   // the first of equals, as in dist_to_ring
            }
        }
        nearest_ = at;
        if (!(best < kMax)) { edge_len = 0.0; return 0.0; }   // the curve gave no usable point
        const int from = before(at);
        const double ex = ring_.x(at) - ring_.x(from), ey = ring_.y(at) - ring_.y(from);
        edge_len = std::sqrt(ex * ex + ey * ey);
        return best;
    }

    bool inside(double px, double py) const {
        bool in = false;
        for (const Run& run : runs_) {
            if (run.y0 > py || run.y1 <= py) continue;     // no segment of the run crosses the height of the point
            for (int i = run.first; i < run.end; i++) {
                const int j = before(i);
                if ((ring_.y(i) > py) != (ring_.y(j) > py) &&
                    px < (ring_.x(j) - ring_.x(i)) * (py - ring_.y(i)) / (ring_.y(j) - ring_.y(i)) + ring_.x(i))
                    in = !in;
            }
        }
        return in;
    }

private:
    struct Run { int first, end; double x0, y0, x1, y1; };

    int before(int i) const { return i == 0 ? ring_.n - 1 : i - 1; }
    double segment_distance(int i, double px, double py) const {
        const int j = before(i);
        return dist_to_segment(px, py, ring_.x(j), ring_.y(j), ring_.x(i), ring_.y(i));
    }

    RingView ring_;
    std::vector<Run> runs_;
    double slack_ = 0.0;
    int nearest_ = 0;
};

// Adaptive walk along the curve for max_escape: splits an interval until its probes are closer together
// than the ring edges near them.
class EscapeScan {
public:
    struct Probe { double x, y, escape, edge; };

    EscapeScan(RingView r, const CurvePoint& at, bool outside, int per_chord)
        : ring_(r), at_(at), outside_(outside), per_chord_(per_chord) {
        double x0 = kMax, y0 = kMax, x1 = -kMax, y1 = -kMax;
        for (int i = 0; i < r.n; i++) {
            x0 = std::min(x0, r.x(i)); x1 = std::max(x1, r.x(i));
            y0 = std::min(y0, r.y(i)); y1 = std::max(y1, r.y(i));
        }
        const double ext = std::max(x1 - x0, y1 - y0);
        floor_len_ = ext > 0.0 ? ext * 1e-7 : 1e-12;
    }

    Probe eval(double t) {
        Probe p{};
        at_(t, p.x, p.y);
        probes++;
        const double d = ring_.distance(p.x, p.y, p.edge);
        if (p.edge < floor_len_) p.edge = floor_len_;
        p.escape = ring_.inside(p.x, p.y) == outside_ ? 0.0 : d;
        return p;
    }

    double scan(double a, double b, const Probe& pa, const Probe& pb, int depth) {
        double worst = std::max(pa.escape, pb.escape);
        if (depth >= kMaxDepth || probes >= limit) return worst;
        const double m = 0.5 * (a + b);
        if (!(m > a) || !(m < b)) return worst;
        const Probe pm = eval(m);
        worst = std::max(worst, pm.escape);
        const double dx = pb.x - pa.x, dy = pb.y - pa.y;
        const double span = std::sqrt(dx * dx + dy * dy);
        const double sag = dist_to_segment(pm.x, pm.y, pa.x, pa.y, pb.x, pb.y);
        const double need = std::min(pm.edge, std::min(pa.edge, pb.edge)) / per_chord_;
        if (span <= need && sag <= 0.25 * need) return worst;
        worst = std::max(worst, scan(a, m, pa, pm, depth + 1));
        return std::max(worst, scan(m, b, pm, pb, depth + 1));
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
    std::vector<int> order(n), hull;
    for (int i = 0; i < n; i++) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [xyz](int a, int b) {
        return std::lexicographical_compare(xyz + 3 * a, xyz + 3 * a + 3, xyz + 3 * b, xyz + 3 * b + 3);
    });
    const auto left_turn = [xyz](int a, int b, int c) {
        const double *p = xyz + 3 * a, *q = xyz + 3 * b, *r = xyz + 3 * c;
        return (q[0] - p[0]) * (r[1] - p[1]) > (q[1] - p[1]) * (r[0] - p[0]);
    };
    const auto add = [&](int i, size_t keep) {
        while (hull.size() >= keep && !left_turn(hull[hull.size() - 2], hull.back(), i)) hull.pop_back();
        hull.push_back(i);
    };
    for (int k = 0; k < n; k++) add(order[k], 2);
    const size_t lower = hull.size() + 1;
    for (int k = n - 1; k >= 0; k--) add(order[k], std::max<size_t>(lower, 2));
    return hull;
}

double dist_to_segment(double px, double py, double ax, double ay, double bx, double by) {
    const double dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    double t = l2 > 0.0 ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0;
    if (t < 0.0) t = 0.0; else if (t > 1.0) t = 1.0;
    const double qx = ax + dx * t - px, qy = ay + dy * t - py;
    return std::sqrt(qx * qx + qy * qy);
}

double dist_to_ring(RingView r, double px, double py, double& edge_len) {
    edge_len = 0.0;
    if (!r.xy || r.n < 2) return 0.0;
    double best = kMax;
    for (int i = 0, j = r.n - 1; i < r.n; j = i++) {
        const double d = dist_to_segment(px, py, r.x(j), r.y(j), r.x(i), r.y(i));
        if (d < best) {
            best = d;
            const double ex = r.x(i) - r.x(j), ey = r.y(i) - r.y(j);
            edge_len = std::sqrt(ex * ex + ey * ey);
        }
    }
    return best == kMax ? 0.0 : best;
}

bool inside_ring(RingView r, double px, double py) {
    if (!r.xy || r.n < 3) return false;
    bool inside = false;
    for (int i = 0, j = r.n - 1; i < r.n; j = i++) {
        if ((r.y(i) > py) != (r.y(j) > py) &&
            px < (r.x(j) - r.x(i)) * (py - r.y(i)) / (r.y(j) - r.y(i)) + r.x(i))
            inside = !inside;
    }
    return inside;
}

double offset_grid_step(RingView r, double distance) {
    double cx, cy, ext;
    if (!ring_frame(r, cx, cy, ext)) return 0.0;
    return 1.0 / grid_scale(ext, std::fabs(distance));
}

double round_sagitta_target(double distance, double units_per_mm) {
    if (!(units_per_mm > 0) || std::isinf(units_per_mm)) units_per_mm = 1.0;
    const double lo = 0.01 * units_per_mm, hi = 0.05 * units_per_mm;
    const double s = 0.004 * std::fabs(distance);
    return s < lo ? lo : (s > hi ? hi : s);
}

std::vector<double> offset_ring(RingView r, double distance, bool shrink, double round_sagitta) {
    const double d = std::fabs(distance);
    double cx, cy, ext;
    if (!ring_frame(r, cx, cy, ext) || !(d > 0)) return {};
    const double scale = grid_scale(ext, d);

    Clipper2Lib::Path64 path;
    path.reserve(r.n);
    for (int i = 0; i < r.n; i++)
        path.emplace_back(static_cast<int64_t>(std::nearbyint((r.x(i) - cx) * scale)),
                          static_cast<int64_t>(std::nearbyint((r.y(i) - cy) * scale)));
    if (Clipper2Lib::TrimCollinear(path).size() < 3) return {};   // a line or a point is not a ring
    const bool in_ccw = Clipper2Lib::Area(path) >= 0.0;
    if (!in_ccw) std::reverse(path.begin(), path.end());
    path = blunt_needles(path, shrink);

    // The chord budget is divided by 2.25, as before: the fillets are never coarser than round_sagitta.
    const bool round = round_sagitta > 0.0;
    const double arc_tol = round ? std::max(1.0, round_sagitta / 2.25 * scale) : 0.0;
    const Clipper2Lib::Paths64 loops = Clipper2Lib::InflatePaths(
        Clipper2Lib::Paths64{path}, (shrink ? -d : d) * scale,
        round ? Clipper2Lib::JoinType::Round : Clipper2Lib::JoinType::Miter,
        Clipper2Lib::EndType::Polygon, 2.0, arc_tol);
    if (loops.empty()) return {};

    // Keep the largest loop. When a shrink splits a ring, dropping the other lobes turns lost hole area
    // into solid material, which is the safe side.
    size_t best = 0;
    double best_area = -1.0;
    for (size_t i = 0; i < loops.size(); i++) {
        const double a = std::fabs(Clipper2Lib::Area(loops[i]));
        if (a > best_area) { best_area = a; best = i; }
    }
    // Clipper2 leaves kinks of one grid unit where chords of a fine arc meet; they only cost vertices.
    Clipper2Lib::Path64 big = Clipper2Lib::SimplifyPath(loops[best], 1.0);
    if (big.size() < 3) return {};
    if ((Clipper2Lib::Area(big) >= 0.0) != in_ccw) std::reverse(big.begin(), big.end());

    std::vector<double> out;
    out.reserve(big.size() * 2);
    for (const auto& p : big) {
        out.push_back(p.x / scale + cx);
        out.push_back(p.y / scale + cy);
    }
    return out;
}

std::vector<int> rdp_ring(RingView r, double eps, const unsigned char* locked) {
    const int n = std::max(0, r.n);
    std::vector<int> all(n);
    for (int i = 0; i < n; i++) all[i] = i;
    if (!r.xy || n <= 3 || !(eps > 0.0)) return all;

    // Fixed vertices: the first one, the one furthest from it, and the locked ones.
    std::vector<char> keep(n, 0);
    int far = 0;
    double far_d = -1.0;
    for (int i = 1; i < n; i++) {
        const double dx = r.x(i) - r.x(0), dy = r.y(i) - r.y(0), d = dx * dx + dy * dy;
        if (d > far_d) { far_d = d; far = i; }
    }
    keep[0] = keep[far] = 1;
    if (locked) for (int i = 0; i < n; i++) if (locked[i]) keep[i] = 1;

    std::vector<std::pair<int, int>> spans;
    for (int i = 0, prev = -1; i <= n; i++) {
        if (i < n && !keep[i]) continue;
        if (prev >= 0) spans.emplace_back(prev, i);
        prev = i;
    }
    while (!spans.empty()) {
        const auto [a, b] = spans.back();
        spans.pop_back();
        const int bi = b % n;
        double worst = -1.0;
        int at = -1;
        for (int i = a + 1; i < b; i++) {
            const double d = dist_to_segment(r.x(i), r.y(i), r.x(a), r.y(a), r.x(bi), r.y(bi));
            if (d > worst) { worst = d; at = i; }
        }
        if (worst > eps) {
            keep[at] = 1;
            spans.emplace_back(at, b);
            spans.emplace_back(a, at);
        }
    }
    std::vector<int> res;
    for (int i = 0; i < n; i++) if (keep[i]) res.push_back(i);
    return res.size() >= 3 ? res : all;
}

double sagitta_budget(double seg_diag, double ring_diag, double seg_fraction, double ring_fraction,
                      double tol) {
    double b = seg_fraction * seg_diag;
    if (ring_diag > 0.0 && ring_fraction > 0.0) b = std::min(b, ring_fraction * ring_diag);
    return std::max(tol, b);
}

int divisions_for_turn(double turn_angle, double step_angle, int cap) {
    cap = std::max(1, cap);
    if (!(turn_angle > 0.0) || !(step_angle > 0.0)) return 1;
    const double raw = std::ceil(turn_angle / step_angle);
    if (!(raw >= 1.0)) return 1;
    return raw >= cap ? cap : static_cast<int>(raw);
}

double worst_sagitta(const CurvePoint& at, const std::vector<double>& ts, double t_end, int probes) {
    probes = std::max(1, probes);
    double worst = 0.0;
    for (size_t d = 0; d < ts.size(); d++) {
        const double a = ts[d], b = d + 1 < ts.size() ? ts[d + 1] : t_end;
        if (!(std::fabs(b - a) > 0.0)) continue;
        double ax, ay, bx, by;
        at(a, ax, ay);
        at(b, bx, by);
        for (int q = 1; q <= probes; q++) {
            double px, py;
            at(a + (b - a) * (q / static_cast<double>(probes + 1)), px, py);
            worst = std::max(worst, dist_to_segment(px, py, ax, ay, bx, by));
        }
    }
    return worst;
}

int divisions_for_sagitta(const CurvePoint& at, const CurveDivide& divide, int n0, int cap,
                          double dev_tol, double t_end, int probes) {
    cap = std::max(1, cap);
    int n = std::min(cap, std::max(1, n0));
    if (!(dev_tol > 0.0)) return n;
    for (int pass = 0; pass < 8 && n < cap; pass++) {
        const std::vector<double> ts = divide(n);
        if (ts.empty()) break;
        const double worst = worst_sagitta(at, ts, t_end, probes);
        if (!(worst > dev_tol)) break;
        const double bumped = std::ceil(n * std::sqrt(worst / dev_tol));   // sagitta falls with 1/n^2
        if (bumped <= n) break;
        n = bumped > cap ? cap : static_cast<int>(bumped);
    }
    return n;
}

double max_escape(RingView r, const CurvePoint& at, const std::vector<double>& seeds, bool outside,
                  int probes_per_chord, int budget, int& probes) {
    probes = 0;
    if (!r.xy || r.n < 3 || seeds.size() < 2) return 0.0;
    budget = std::max(256, budget);
    EscapeScan scan(r, at, outside, std::max(2, probes_per_chord));
    // The budget is shared out per interval, so one difficult stretch cannot starve the rest.
    const int per_interval = std::max(64, budget / static_cast<int>(seeds.size() - 1));
    double worst = 0.0;
    EscapeScan::Probe a = scan.eval(seeds[0]);
    for (size_t i = 1; i < seeds.size(); i++) {
        const EscapeScan::Probe b = scan.eval(seeds[i]);
        scan.limit = scan.probes + per_interval;
        worst = std::max(worst, scan.scan(seeds[i - 1], seeds[i], a, b, 0));
        a = b;
    }
    probes = scan.probes;
    return worst;
}

} // namespace on_core
