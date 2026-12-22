#include "on_core_capi.h"

#include <algorithm>
#include <vector>

#include "box_packing.h"
#include "inscribed_circle.h"
#include "oriented_box.h"
#include "outline_simplify.h"
#include "ring_math.h"
#include "sheet_layout.h"

using namespace on_core;

namespace {

// Copies `count` items of `stride` values, or reports the size the caller needs.
template <class T>
int emit(const std::vector<T>& v, int stride, int max_out, T* out) {
    const int count = static_cast<int>(v.size()) / stride;
    if (count > max_out) return -count;
    std::copy(v.begin(), v.end(), out);
    return count;
}

CurvePoint wrap(on_curve_point at, void* user) {
    return [at, user](double t, double& x, double& y) { if (at(user, t, &x, &y) != 0) throw CurveAborted(); };
}

} // namespace

ON_API int on_core_version(void) { return 1; }

ON_API double on_ring_area(int n, const double* xy) {
    return n >= 3 && xy ? ring_area({n, xy}) : 0.0;
}

ON_API int on_convex_hull(int n, const double* xyz, int max_out, int* order) try {
    if (n < 0 || (n > 0 && !xyz) || !order) return ON_ERR_INPUT;
    return emit(convex_hull(n, xyz), 1, max_out, order);
} catch (...) { return ON_ERR_SOLVE; }

ON_API double on_offset_grid_step(int n, const double* xy, double distance) {
    return offset_grid_step({n, xy}, distance);
}

ON_API double on_round_sagitta(double distance, double units_per_mm) {
    return round_sagitta_target(distance, units_per_mm);
}

ON_API int on_offset_ring(int n, const double* xy, double distance, int shrink, double round_sagitta,
                          int max_out, double* out_xy) try {
    if (n < 3 || !xy || !out_xy) return ON_ERR_INPUT;
    return emit(offset_ring({n, xy}, distance, shrink != 0, round_sagitta), 2, max_out, out_xy);
} catch (...) { return ON_ERR_SOLVE; }

ON_API int on_rdp_ring(int n, const double* xy, double eps, const unsigned char* locked, int max_out,
                       int* keep) try {
    if (n < 0 || !xy || !keep) return ON_ERR_INPUT;
    return emit(rdp_ring({n, xy}, eps, locked), 1, max_out, keep);
} catch (...) { return ON_ERR_SOLVE; }

ON_API double on_ring_distance(int n, const double* xy, double px, double py, double* edge_len) {
    double edge = 0.0;
    const double d = dist_to_ring({n, xy}, px, py, edge);
    if (edge_len) *edge_len = edge;
    return d;
}

ON_API void on_sampling_settings(int coarse, on_sampling* out) {
    if (!out) return;
    constexpr double kPi = 3.14159265358979323846;
    // 12 degrees is 30 chords per circle, a deviation of 0.55% of the radius.
    // 3.5e-6 of the ring keeps a 10 mm gap on a 6 m batch above 9.95 mm; 5e-6 did not.
    // 256 divisions is a cost limit for smooth closed splines, which arrive as one segment.
    // 12 escape probes per chord under-read a chord's peak by at most 5%, hence the 1.05.
    *out = coarse ? on_sampling{24.0 * kPi / 180.0, 0.012, 3.5e-6, 1.05, 128, 3, 12, 64}
                  : on_sampling{12.0 * kPi / 180.0, 0.004, 3.5e-6, 1.05, 256, 3, 12, 64};
}

ON_API double on_sagitta_budget(double seg_diag, double ring_diag, double seg_fraction,
                                double ring_fraction, double tol) {
    return sagitta_budget(seg_diag, ring_diag, seg_fraction, ring_fraction, tol);
}

ON_API int on_divisions_for_turn(double turn_angle, double step_angle, int cap) {
    return divisions_for_turn(turn_angle, step_angle, cap);
}

ON_API double on_worst_sagitta(on_curve_point at, void* user, int count, const double* ts, double t_end,
                               int probes) try {
    if (!at || !ts || count < 1) return 0.0;
    return worst_sagitta(wrap(at, user), std::vector<double>(ts, ts + count), t_end, probes);
} catch (...) { return -1.0; }

ON_API int on_divisions_for_sagitta(on_curve_point at, on_curve_divide divide, void* user, int n0, int cap,
                                    double dev_tol, double t_end, int probes) try {
    if (!at || !divide) return ON_ERR_INPUT;
    const CurveDivide div = [divide, user](int n) {
        std::vector<double> ts(n);
        const int got = divide(user, n, ts.data());
        if (got < 0 || got > n) throw CurveAborted();
        ts.resize(got);
        return ts;
    };
    return divisions_for_sagitta(wrap(at, user), div, n0, cap, dev_tol, t_end, probes);
} catch (...) { return ON_ERR_SOLVE; }

ON_API double on_max_escape(int n, const double* xy, on_curve_point at, void* user, int seed_count,
                            const double* seeds, int outside, int probes_per_chord, int budget,
                            int* out_probes) try {
    int probes = 0;
    double worst = 0.0;
    if (at && seeds && seed_count >= 2)
        worst = max_escape({n, xy}, wrap(at, user), std::vector<double>(seeds, seeds + seed_count),
                           outside != 0, probes_per_chord, budget, probes);
    if (out_probes) *out_probes = probes;
    return worst;
} catch (...) { return -1.0; }

ON_API int on_simplify_outline(int n, const double* xy, double amount, int max_out, double* out_xy,
                               double* out_offset) try {
    if (n < 3 || !xy || !out_xy || !out_offset) return ON_ERR_INPUT;
    const auto ring = simplify_outline({n, xy}, amount, *out_offset);
    const int count = static_cast<int>(ring.size() / 2);
    if (count > max_out) return -count;
    std::copy(ring.begin(), ring.end(), out_xy);
    return count;
} catch (...) { return ON_ERR_SOLVE; }

ON_API int on_inscribed_circle(int outline_count, const int* point_counts, const double* xyz, double scale,
                               double* out) try {
    if (outline_count < 1 || !point_counts || !xyz || !out) return ON_ERR_INPUT;
    std::vector<std::vector<double>> outlines;
    for (int i = 0; i < outline_count; i++) {
        outlines.emplace_back(xyz, xyz + 3 * point_counts[i]);
        xyz += 3 * point_counts[i];
    }
    Circle2 c;
    if (!inscribed_circle(outlines, scale, c)) return ON_ERR_SOLVE;
    out[0] = c.x; out[1] = c.y; out[2] = c.r;
    return 0;
} catch (...) { return ON_ERR_SOLVE; }

ON_API int on_frame_keepouts(int n, const double* xy, int max_out, int* out_counts, double* out_xy) try {
    if (n < 0 || !xy || !out_counts || !out_xy) return ON_ERR_INPUT;
    const auto pieces = frame_keepouts(n, xy);
    const int count = static_cast<int>(pieces.size());
    if (count > max_out) return -count;
    for (int k = 0; k < count; k++) {
        out_counts[k] = static_cast<int>(pieces[k].size() / 2);
        std::copy(pieces[k].begin(), pieces[k].end(), out_xy + 8 * k);
    }
    return count;
} catch (...) { return ON_ERR_SOLVE; }

ON_API int on_sheet_grid(int source_count, const double* widths, const double* heights, double gap_x,
                         int row_count_count, const int* row_counts, int count, double* out_dx,
                         double* out_dy) try {
    if (source_count < 1 || !widths || !heights || row_count_count < 1 || !row_counts || count < 0 ||
        !out_dx || !out_dy) return ON_ERR_INPUT;
    sheet_grid(std::vector<double>(widths, widths + source_count),
               std::vector<double>(heights, heights + source_count), gap_x,
               std::vector<int>(row_counts, row_counts + row_count_count), count, out_dx, out_dy);
    return count;
} catch (...) { return ON_ERR_SOLVE; }

ON_API int on_oriented_box(int n, const double* xyz, const double* plane, int plane_ok, double* out_xyz) try {
    if (n < 1 || !xyz || !plane || !out_xyz) return ON_ERR_INPUT;
    const auto axis = [&](int i) { return Vec3{plane[3 * i], plane[3 * i + 1], plane[3 * i + 2]}; };
    for (const Vec3& c : oriented_box(n, xyz, {axis(0), axis(1), axis(2), axis(3)}, plane_ok != 0))
        out_xyz = std::copy(c.begin(), c.end(), out_xyz);
    return 0;
} catch (...) { return ON_ERR_SOLVE; }

ON_API int on_pack_boxes(const double* bin, int n, const double* boxes, int tilt, int shuffles, int* out_bin,
                         double* out_placed) try {
    if (!bin || n < 0 || !boxes || shuffles < 0 || !out_bin || !out_placed) return ON_ERR_INPUT;
    const auto dec = [](double v) { return Decimal::from_double(v); };
    std::vector<Cuboid> cuboids(n);
    for (int i = 0; i < n; i++, boxes += 4) {
        Cuboid& c = cuboids[i];
        c.width = dec(boxes[0]); c.height = dec(boxes[1]); c.depth = dec(boxes[2]); c.weight = dec(boxes[3]);
        c.index = i;
    }
    const auto bins = pack_boxes({dec(bin[0]), dec(bin[1]), dec(bin[2]), dec(bin[3])}, std::move(cuboids), tilt != 0, shuffles);
    for (size_t k = 0; k < bins.size(); k++)
        for (const Cuboid& c : bins[k]) {
            out_bin[c.index] = static_cast<int>(k);
            double* o = out_placed + 6 * c.index;
            for (const Decimal* v : {&c.x, &c.y, &c.z, &c.width, &c.height, &c.depth}) *o++ = v->to_double();
        }
    return static_cast<int>(bins.size());
} catch (...) { return ON_ERR_SOLVE; }

ON_API int on_sheet_copies(double part_area, double sheet_area) { return sheet_copies(part_area, sheet_area); }

ON_API int on_overflow_row(const double* sheets_box, int count, const double* part_boxes, double* out_moves) {
    if (count < 0 || !part_boxes || !out_moves) return ON_ERR_INPUT;
    overflow_row(sheets_box, count, part_boxes, out_moves);
    return count;
}

ON_API int on_slit_cuts(double p0, double p1, double q0, double q1, int* out_cut_p, int* out_cut_q) {
    SlitCut p, q;
    const bool meet = slit_cuts(p0, p1, q0, q1, p, q);
    if (out_cut_p) *out_cut_p = static_cast<int>(p);
    if (out_cut_q) *out_cut_q = static_cast<int>(q);
    return meet ? 1 : 0;
}
