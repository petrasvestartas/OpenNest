// The C functions of outlines, sampled curves and circles.
#include <algorithm>
#include <vector>

#include "../on_core_capi.h"
#include "../geometry/inscribed_circle.h"
#include "../geometry/outline_simplify.h"
#include "tools.h"

using namespace on_core;

ON_API int on_core_version(void) {
    return 29;
}

ON_API double on_ring_area(int n, const double* xy) {
    if (n >= 3 && xy)
        return ring_area({n, xy});

    return 0.0;
}

ON_API int on_convex_hull(
    int n,
    const double* xyz,
    int max_out,
    int* order
) try {
    if (n < 0 || (n > 0 && !xyz) || !order)
        return ON_ERR_INPUT;

    return emit(
        convex_hull(n, xyz),
        1,
        max_out,
        order
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API double on_offset_grid_step(int n, const double* xy, double distance) {
    return offset_grid_step({n, xy}, distance);
}

ON_API double on_round_sagitta(double distance, double units_per_mm) {
    return round_sagitta_target(distance, units_per_mm);
}

ON_API int on_offset_ring(
    int n,
    const double* xy,
    double distance,
    int shrink,
    double round_sagitta,
    int max_out,
    double* out_xy
) try {
    if (n < 3 || !xy || !out_xy)
        return ON_ERR_INPUT;

    return emit(
        offset_ring(
            {n, xy},
            distance,
            shrink != 0,
            round_sagitta
        ),
        2,
        max_out,
        out_xy
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_ring(
    int n,
    const double* xy,
    double distance,
    int hole,
    int max_out,
    double* out_xy
) try {
    if (n < 3 || !xy || !out_xy)
        return ON_ERR_INPUT;

    return emit(
        sheet_ring({n, xy}, distance, hole != 0),
        2,
        max_out,
        out_xy
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_clearance_ring(
    int n,
    const double* xy,
    double distance,
    int shrink,
    double excess,
    int max_out,
    double* out_xy
) try {
    if (n < 3 || !xy || !out_xy)
        return ON_ERR_INPUT;

    return emit(
        clearance_ring(
            {n, xy},
            distance,
            shrink != 0,
            excess
        ),
        2,
        max_out,
        out_xy
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_rdp_ring(
    int n,
    const double* xy,
    double eps,
    const unsigned char* locked,
    int max_out,
    int* keep
) try {
    if (n < 0 || !xy || !keep)
        return ON_ERR_INPUT;

    return emit(
        rdp_ring({n, xy}, eps, locked),
        1,
        max_out,
        keep
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API double on_ring_distance(
    int n,
    const double* xy,
    double px,
    double py,
    double* edge_len
) {
    double edge = 0.0;
    const double d = dist_to_ring(
        {n, xy},
        px,
        py,
        edge
    );

    if (edge_len)
        *edge_len = edge;

    return d;
}

ON_API void on_sampling_settings(int coarse, on_sampling* out) {
    if (!out)
        return;

    constexpr double kPi = 3.14159265358979323846;

    // 12 degrees is 30 chords per circle, a deviation of 0.55% of the radius.
    // 3.5e-6 of the ring keeps a 10 mm gap on a 6 m batch above 9.95 mm; 5e-6 did not.
    // 256 divisions is a cost limit for smooth closed splines, which arrive as one segment.
    // 12 escape probes per chord under-read a chord's peak by at most 5%, hence the 1.05.
    if (coarse)
        *out = on_sampling{24.0 * kPi / 180.0,
            0.012,
            3.5e-6,
            1.05,
            128,
            3,
            12,
            64};
    else
        *out = on_sampling{12.0 * kPi / 180.0,
            0.004,
            3.5e-6,
            1.05,
            256,
            3,
            12,
            64};
}

ON_API double on_sagitta_budget(
    double seg_diag,
    double ring_diag,
    double seg_fraction,
    double ring_fraction,
    double tol
) {
    return sagitta_budget(
        seg_diag,
        ring_diag,
        seg_fraction,
        ring_fraction,
        tol
    );
}

ON_API int on_divisions_for_turn(double turn_angle, double step_angle, int cap) {
    return divisions_for_turn(turn_angle, step_angle, cap);
}

ON_API double on_worst_sagitta(
    on_curve_point at,
    void* user,
    int count,
    const double* ts,
    double t_end,
    int probes
) try {
    if (!at || !ts || count < 1)
        return 0.0;

    return worst_sagitta(
        wrap(at, user),
        std::vector<double>(ts, ts + count),
        t_end,
        probes
    );
} catch (...) {
    return -1.0;
}

ON_API int on_divisions_for_sagitta(
    on_curve_point at,
    on_curve_divide divide,
    void* user,
    int n0,
    int cap,
    double dev_tol,
    double t_end,
    int probes
) try {
    if (!at || !divide)
        return ON_ERR_INPUT;

    const CurveDivide div = [divide, user](int n) {
        std::vector<double> ts(n);
        const int got = divide(user, n, ts.data());

        if (got < 0 || got > n)
            throw CurveAborted();

        ts.resize(got);

        return ts;
    };

    return divisions_for_sagitta(
        wrap(at, user),
        div,
        n0,
        cap,
        dev_tol,
        t_end,
        probes
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API double on_max_escape(
    int n,
    const double* xy,
    on_curve_point at,
    void* user,
    int seed_count,
    const double* seeds,
    int outside,
    int probes_per_chord,
    int budget,
    int* out_probes
) try {
    int probes = 0;
    double worst = 0.0;

    if (at && seeds && seed_count >= 2)
        worst = max_escape(
            {n, xy},
            wrap(at, user),
            std::vector<double>(seeds, seeds + seed_count),
            outside != 0,
            probes_per_chord,
            budget,
            probes
        );

    if (out_probes)
        *out_probes = probes;

    return worst;
} catch (...) {
    return -1.0;
}

ON_API int on_simplify_outline(
    int n,
    const double* xy,
    double amount,
    int max_out,
    double* out_xy,
    double* out_offset
) try {
    if (n < 3 || !xy || !out_xy || !out_offset)
        return ON_ERR_INPUT;

    const std::vector<double> ring = simplify_outline({n, xy}, amount, *out_offset);
    const int count = static_cast<int>(ring.size() / 2);

    if (count > max_out)
        return -count;

    std::copy(ring.begin(), ring.end(), out_xy);

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_inscribed_circle(
    int outline_count,
    const int* point_counts,
    const double* xyz,
    double scale,
    double* out
) try {
    if (outline_count < 1 || !point_counts || !xyz || !out)
        return ON_ERR_INPUT;

    std::vector<std::vector<double>> outlines;

    for (int i = 0; i < outline_count; i++) {
        outlines.emplace_back(xyz, xyz + 3 * point_counts[i]);
        xyz += 3 * point_counts[i];
    }

    Circle2 c;

    if (!inscribed_circle(outlines, scale, c))
        return ON_ERR_SOLVE;

    out[0] = c.x;
    out[1] = c.y;
    out[2] = c.r;

    return 0;
} catch (...) {
    return ON_ERR_SOLVE;
}
