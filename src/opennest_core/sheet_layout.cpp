#include "sheet_layout.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace on_core {

namespace {

struct P2 { double x, y; };

double dist(P2 a, P2 b) {
    const double dx = a.x - b.x, dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

double cross_sum(const std::vector<P2>& p) {
    double a = 0.0;
    for (size_t i = 0; i < p.size(); i++) {
        const P2 u = p[i], w = p[(i + 1) % p.size()];
        a += u.x * w.y - w.x * u.y;
    }
    return std::fabs(a) * 0.5;
}

// One slab piece: left edge from (l0, y0) to (l1, y1), right edge from (r0, y0) to (r1, y1).
void add_trapezoid(std::vector<std::vector<double>>& out, double l0, double l1, double r0, double r1,
                   double y0, double y1, double area_tol) {
    std::vector<P2> p;
    for (const P2 q : {P2{l0, y0}, P2{r0, y0}, P2{r1, y1}, P2{l1, y1}})
        if (p.empty() || dist(p.back(), q) > 1e-9) p.push_back(q);
    if (p.size() > 1 && dist(p[0], p.back()) < 1e-9) p.pop_back();
    if (p.size() < 3 || cross_sum(p) < area_tol) return;
    std::vector<double> xy;
    for (const P2 q : p) { xy.push_back(q.x); xy.push_back(q.y); }
    out.push_back(std::move(xy));
}

} // namespace

std::vector<std::vector<double>> frame_keepouts(int count, const double* xy) {
    std::vector<P2> v;
    for (int i = 0; i < count; i++) {
        const P2 p{xy[2 * i], xy[2 * i + 1]};
        if (v.empty() || !(dist(v.back(), p) < 1e-9)) v.push_back(p);
    }
    if (v.size() > 1 && dist(v[0], v.back()) < 1e-9) v.pop_back();
    const size_t n = v.size();
    if (n < 3) return {};

    double x0 = v[0].x, x1 = x0, y0 = v[0].y, y1 = y0;
    for (const P2 p : v) {
        x0 = std::min(x0, p.x); x1 = std::max(x1, p.x);
        y0 = std::min(y0, p.y); y1 = std::max(y1, p.y);
    }
    const double w = x1 - x0, h = y1 - y0;
    if (w <= 1e-9 || h <= 1e-9) return {};
    const double box_area = w * h;
    if (cross_sum(v) >= box_area * (1.0 - 1e-6)) return {};

    const double eps = std::max(1e-7, h * 1e-9), area_tol = std::max(1e-4, box_area * 1e-9);

    // Cut into horizontal slabs at every vertex, so each edge crosses a slab as one straight piece.
    std::set<double> levels;
    for (const P2 p : v) levels.insert(p.y);
    struct Crossing { double mid, low, high; };
    std::vector<std::vector<double>> out;
    for (auto it = levels.begin(), next = std::next(it); next != levels.end(); it = next++) {
        const double lo = *it, hi = *next, mid = 0.5 * (lo + hi);
        if (hi - lo <= eps) continue;
        std::vector<Crossing> c;
        for (size_t i = 0; i < n; i++) {
            const P2 a = v[i], b = v[(i + 1) % n];
            const double low = std::min(a.y, b.y), high = std::max(a.y, b.y);
            if (mid < low || mid > high || high - low <= eps) continue;
            const auto x_at = [a, b](double y) { return a.x + (b.x - a.x) * ((y - a.y) / (b.y - a.y)); };
            c.push_back({x_at(mid), x_at(lo), x_at(hi)});
        }
        if (c.size() < 2) continue;
        std::stable_sort(c.begin(), c.end(), [](const Crossing& p, const Crossing& q) { return p.mid < q.mid; });
        // Inside the outline between crossings 0-1, 2-3, ...; everything else belongs to the frame.
        add_trapezoid(out, x0, x0, c[0].low, c[0].high, lo, hi, area_tol);
        for (size_t i = 1; i + 1 < c.size(); i += 2)
            add_trapezoid(out, c[i].low, c[i].high, c[i + 1].low, c[i + 1].high, lo, hi, area_tol);
        add_trapezoid(out, c.back().low, c.back().high, x1, x1, lo, hi, area_tol);
    }
    return out;
}

void sheet_grid(const std::vector<double>& widths, const std::vector<double>& heights, double gap_x,
                const std::vector<int>& row_counts, int count, double* dx, double* dy) {
    std::vector<char> starts_row(count, 0);
    for (int i = 0, next = 0, row = 0; i < count; i++) {
        if (i != next) continue;
        starts_row[i] = 1;
        next += row_counts[row++ % row_counts.size()];
    }
    double x = 0, y = 0, tallest = 0;
    int row_begin = 0;
    for (int i = 0; i < count; i++) {
        if (starts_row[i]) x = 0;
        x += widths[i % widths.size()];
        dx[i] = x - gap_x;
        // The tallest cell so far is carried from row to row, not reset.
        tallest = std::max(tallest, heights[i % heights.size()]);
        if (i + 1 == count || starts_row[i + 1]) {
            for (int j = row_begin; j <= i; j++) dy[j] = y;
            y += tallest;
            row_begin = i + 1;
        }
    }
}

int sheet_copies(double part_area, double sheet_area) {
    const double wanted = std::ceil(part_area * 1.8 / std::max(1.0, sheet_area)) + 2.0;
    return static_cast<int>(std::min(40.0, std::max(3.0, wanted)));
}

void overflow_row(const double* sheets_box, int count, const double* part_boxes, double* moves) {
    double gap = 1.0, x = 0.0, y = 0.0;
    if (sheets_box) {
        const double* b = sheets_box;
        gap = 0.03 * std::sqrt((b[3] - b[0]) * (b[3] - b[0]) + (b[4] - b[1]) * (b[4] - b[1]) + (b[5] - b[2]) * (b[5] - b[2]));
        x = b[3] + gap;
        y = b[1];
    }
    for (int i = 0; i < count; i++, part_boxes += 4, moves += 2) {
        moves[0] = x - part_boxes[0];
        moves[1] = y - part_boxes[1];
        x += (part_boxes[2] - part_boxes[0]) + gap;
    }
}

bool slit_cuts(double p0, double p1, double q0, double q1, SlitCut& cut_p, SlitCut& cut_q) {
    cut_p = cut_q = SlitCut::None;
    if (!(p0 <= q1 && q0 <= p1)) return false;
    if (p0 < q0 && p1 > q1) { cut_p = SlitCut::Through; return true; }  // Q lies within P
    if (q0 < p0 && q1 > p1) { cut_q = SlitCut::Through; return true; }
    const bool p_after = q0 <= p0 && p1 >= q1;
    cut_p = p_after ? SlitCut::Forward : SlitCut::Backward;
    cut_q = p_after ? SlitCut::Backward : SlitCut::Forward;
    return true;
}

} // namespace on_core
