#include "on_core_capi.h"

#include <cmath>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "geometry/box_packing.h"
#include "cutting/check_cuts.h"
#include "geometry/clearance.h"
#include "cutting/cut_lines.h"
#include "job/engines.h"
#include "geometry/inscribed_circle.h"
#include "cutting/kerf.h"
#include "job/nest_job.h"
#include "job/nest_report.h"
#include "prepare/drawing.h"
#include "prepare/plates.h"
#include "prepare/polygon_file.h"
#include "geometry/oriented_box.h"
#include "geometry/outline_simplify.h"
#include "cutting/part_labels.h"
#include "geometry/ring_math.h"
#include "job/sheet_layout.h"
#include "job/solve_rules.h"
#include "improve/tidy_layout.h"
#include "prepare/unroll.h"

using namespace on_core;

namespace {

/// Copies `count` items of `stride` values, or reports the size the caller needs.
template <class T>
int emit(
    const std::vector<T>& v,
    int stride,
    int max_out,
    T* out
) {
    const int count = static_cast<int>(v.size()) / stride;

    if (count > max_out)
        return -count;

    std::copy(v.begin(), v.end(), out);

    return count;
}

CurvePoint wrap(on_curve_point at, void* user) {
    return [at, user](double t, double& x, double& y) {
        if (at(user,
                t,
                &x,
                &y) != 0)
            throw CurveAborted();
    };
}

} // namespace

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

ON_API int on_frame_keepouts(
    int n,
    const double* xy,
    int max_out,
    int* out_counts,
    double* out_xy
) try {
    if (n < 0 || !xy || !out_counts || !out_xy)
        return ON_ERR_INPUT;

    const std::vector<std::vector<double>> pieces = frame_keepouts(n, xy);
    const int count = static_cast<int>(pieces.size());

    if (count > max_out)
        return -count;

    for (int k = 0; k < count; k++) {
        out_counts[k] = static_cast<int>(pieces[k].size() / 2);
        std::copy(pieces[k].begin(), pieces[k].end(), out_xy + 8 * k);
    }

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_grid(
    int source_count,
    const double* widths,
    const double* heights,
    double gap_x,
    int row_count_count,
    const int* row_counts,
    int count,
    double* out_dx,
    double* out_dy
) try {
    if (source_count < 1 || !widths || !heights || row_count_count < 1 || !row_counts ||
        count < 0 || !out_dx || !out_dy)
        return ON_ERR_INPUT;

    sheet_grid(
        std::vector<double>(widths, widths + source_count),
        std::vector<double>(heights, heights + source_count),
        gap_x,
        std::vector<int>(row_counts, row_counts + row_count_count),
        count,
        out_dx,
        out_dy
    );

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_grid_clear(
    int source_count,
    const double* widths,
    const double* heights,
    double gap_x,
    int row_count_count,
    const int* row_counts,
    int count,
    double* out_dx,
    double* out_dy
) try {
    if (source_count < 1 || !widths || !heights || row_count_count < 1 || !row_counts ||
        count < 0 || !out_dx || !out_dy)
        return ON_ERR_INPUT;

    sheet_grid(
        std::vector<double>(widths, widths + source_count),
        std::vector<double>(heights, heights + source_count),
        gap_x,
        std::vector<int>(row_counts, row_counts + row_count_count),
        count,
        out_dx,
        out_dy,
        true
    );

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_places(
    int kept,
    int source_count,
    const on_sheet_source* sources,
    const int* row_counts,
    const int* ring_sizes,
    const double* xy,
    int max_out,
    double* out_moves
) try {
    if (kept < 0 || source_count < 0 || (source_count && !sources) || !ring_sizes || !xy ||
        !out_moves)
        return ON_ERR_INPUT;

    std::vector<SheetSource> all;
    int rings_count = kept;

    for (int s = 0; s < source_count; s++) {
        const on_sheet_source& o = sources[s];

        if (o.offcuts < 0 || o.sheets < 0 || o.row_count_count < 0 ||
            (o.row_count_count && !row_counts))
            return ON_ERR_INPUT;

        all.push_back(
            {o.offcuts,
                o.sheets,
                o.count,
                o.likely,
                o.as_drawn != 0,
                o.gap_x,
                o.gap_y,
                std::vector<int>(row_counts, row_counts + o.row_count_count)}
        );

        if (o.row_count_count)
            row_counts += o.row_count_count;

        rings_count += o.offcuts + o.sheets;
    }

    std::vector<std::vector<double>> rings;

    for (int r = 0; r < rings_count; r++) {
        if (ring_sizes[r] < 3)
            return ON_ERR_INPUT;

        rings.emplace_back(xy, xy + 2 * ring_sizes[r]);
        xy += 2 * ring_sizes[r];
    }

    return emit(
        sheet_places(rings, kept, all),
        2,
        max_out,
        out_moves
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheets_as_needed(
    int sheet_count,
    const int* ring_counts,
    const int* ring_sizes,
    const double* xy,
    const int* open,
    const double* gaps,
    double margin,
    int part_count,
    const double* part_boxes,
    const int* copies,
    int strict,
    int max_out,
    int* out_sheets,
    double* out_moves
) try {
    if (sheet_count < 1 || !ring_counts || !ring_sizes || !xy || !open || !(margin >= 0) ||
        part_count < 1 || !part_boxes || !copies || !out_sheets || !out_moves)
        return ON_ERR_INPUT;

    std::vector<std::vector<std::vector<double>>> sheets(sheet_count);

    for (int s = 0; s < sheet_count; s++) {
        if (ring_counts[s] < 1)
            return ON_ERR_INPUT;

        for (int r = 0; r < ring_counts[s]; r++, xy += 2 * *ring_sizes++) {
            if (*ring_sizes < 3)
                return ON_ERR_INPUT;

            sheets[s].emplace_back(xy, xy + 2 * *ring_sizes);
        }
    }

    const std::vector<SheetCopy> all = sheets_as_needed(
        sheets,
        std::vector<char>(open, open + sheet_count),
        gaps ? std::vector<double>(gaps, gaps + sheet_count)
             : std::vector<double>(sheet_count, -1.0),
        margin,
        part_count,
        part_boxes,
        copies,
        strict != 0
    );
    const int count = static_cast<int>(all.size());

    if (count > max_out)
        return -count;

    for (const SheetCopy& c : all) {
        *out_sheets++ = c.sheet;
        *out_moves++ = c.dx;
        *out_moves++ = c.dy;
    }

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_usable_sheets(
    int sheet_count,
    const int* ring_counts,
    const int* ring_sizes,
    const double* xy,
    double margin,
    int* out_problem
) try {
    if (sheet_count < 1 || !ring_counts || !ring_sizes || !xy || !out_problem)
        return ON_ERR_INPUT;

    int usable = 0;

    for (int s = 0; s < sheet_count; s++) {
        std::vector<std::vector<double>> rings;

        for (int r = 0; r < ring_counts[s]; r++, xy += 2 * *ring_sizes++) {
            if (*ring_sizes < 3)
                return ON_ERR_INPUT;

            rings.emplace_back(xy, xy + 2 * *ring_sizes);
        }

        out_problem[s] = sheet_problem(rings, margin);
        usable += out_problem[s] == 0;
    }

    return usable;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_oriented_box(
    int n,
    const double* xyz,
    const double* plane,
    int plane_ok,
    double* out_xyz
) try {
    if (n < 1 || !xyz || !plane || !out_xyz)
        return ON_ERR_INPUT;

    const auto axis = [&](int i) {
        return Vec3{plane[3 * i], plane[3 * i + 1], plane[3 * i + 2]};
    };

    for (const Vec3& c : oriented_box(
             n,
             xyz,
             {axis(0),
                 axis(1),
                 axis(2),
                 axis(3)},
             plane_ok != 0
         ))
        out_xyz = std::copy(c.begin(), c.end(), out_xyz);

    return 0;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_pack_boxes(
    const double* bin,
    int n,
    const double* boxes,
    int tilt,
    int shuffles,
    int max_bins,
    int* out_bin,
    double* out_placed
) try {
    if (!bin || n < 0 || !boxes || shuffles < 0 || max_bins < 1 || !out_bin || !out_placed)
        return ON_ERR_INPUT;

    for (int k = 0; k < 3; k++)
        if (!(bin[k] > 0) || !std::isfinite(bin[k]))
            return ON_ERR_INPUT;

    std::vector<PackItem> items(n);

    for (int i = 0; i < n; i++, boxes += 3) {
        for (int k = 0; k < 3; k++)
            if (!(boxes[k] >= 0) || !std::isfinite(boxes[k]))
                return ON_ERR_INPUT;

        items[i].width = boxes[0];
        items[i].height = boxes[1];
        items[i].depth = boxes[2];
    }

    const int bins = pack_boxes(
        bin[0],
        bin[1],
        bin[2],
        items,
        tilt != 0,
        shuffles,
        max_bins
    );

    for (int i = 0; i < n; i++) {
        const PackItem& p = items[i];
        out_bin[i] = p.bin;

        for (const double v : {p.x,
                 p.y,
                 p.z,
                 p.width,
                 p.height,
                 p.depth})
            *out_placed++ = v;
    }

    return bins;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_copies(double part_area, double sheet_area) {
    return sheet_copies(part_area, sheet_area);
}

ON_API int on_sheet_supply(
    int sheet_count,
    const double* sheet_boxes,
    const double* sheet_fill,
    int part_count,
    const double* part_boxes,
    const int* copies,
    int strict,
    int at_least,
    int* out_expected
) {
    if (sheet_count < 1 || part_count < 0 || !sheet_boxes || !sheet_fill ||
        (part_count && (!part_boxes || !copies)))
        return ON_ERR_INPUT;

    int expected = 0;
    const int count = sheet_supply(
        sheet_count,
        sheet_boxes,
        sheet_fill,
        part_count,
        part_boxes,
        copies,
        strict != 0,
        at_least,
        expected
    );

    if (out_expected)
        *out_expected = expected;

    return count;
}

ON_API int on_overflow_row(
    const double* sheets_box,
    int count,
    const double* part_boxes,
    double* out_moves
) {
    if (count < 0 || !part_boxes || !out_moves)
        return ON_ERR_INPUT;

    overflow_row(
        sheets_box,
        count,
        part_boxes,
        out_moves
    );

    return count;
}

ON_API int on_slit_cuts(
    double p0,
    double p1,
    double q0,
    double q1,
    int* out_cut_p,
    int* out_cut_q
) {
    SlitCut p;
    SlitCut q;
    const bool meet = slit_cuts(
        p0,
        p1,
        q0,
        q1,
        p,
        q
    );

    if (out_cut_p)
        *out_cut_p = static_cast<int>(p);

    if (out_cut_q)
        *out_cut_q = static_cast<int>(q);

    if (meet)
        return 1;

    return 0;
}

// ---- nesting jobs -------------------------------------------------------------------------------

struct on_nest : NestJob {
};

namespace {

/// Runs a call and turns its exceptions into error codes.
template <class F>
int guarded(on_nest* job, F&& call) {
    if (!job)
        return ON_ERR_INPUT;

    try {
        return call();
    } catch (const std::invalid_argument& e) {
        job->error = e.what();
        return ON_ERR_INPUT;
    } catch (const std::exception& e) {
        job->error = e.what();
        return ON_ERR_SOLVE;
    }
}

/// Reads the rings of a sheet or part.
Rings read_rings(int ring_count, const int* sizes, const double* xyz) {
    if (ring_count < 1 || !sizes || !xyz)
        throw std::invalid_argument("A sheet or part without outline.");

    Rings r;

    for (int i = 0; i < ring_count; i++) {
        std::vector<Point3> ring;

        for (int k = 0; k < sizes[i]; k++, xyz += 3)
            ring.push_back({xyz[0], xyz[1], xyz[2]});

        r.rings.push_back(std::move(ring));
    }

    return r;
}

void not_drawn(on_nest* job) {
    if (job->drawn())
        throw std::invalid_argument("The job has sheets or parts as drawn.");
}

/// Writes the places; returns their number, negative when there is too little room.
int emit_instances(
    const std::vector<Instance>& v,
    int max_out,
    int* group,
    int* sheet,
    on_placement* at
) {
    const int n = static_cast<int>(v.size());

    if (n > max_out)
        return -n;

    for (int i = 0; i < n; i++) {
        group[i] = v[i].group;

        if (sheet)
            sheet[i] = v[i].sheet;

        at[i] = v[i].at;
    }

    return n;
}

} // namespace

ON_API on_nest* on_nest_create(void) try { return new on_nest; } catch (...) {
    return nullptr;
}

ON_API void on_nest_destroy(on_nest* job) {
    delete job;
}

ON_API const char* on_nest_error(on_nest* job) {
    if (job)
        return job->error.c_str();

    return "";
}

ON_API int on_batch_ranges(
    int branch_count,
    const int* groups_per_branch,
    int* out_batch,
    int* out_local
) {
    if (branch_count < 0 || (branch_count > 0 && (!groups_per_branch || !out_batch || !out_local)))
        return ON_ERR_INPUT;

    return batch_ranges(
        branch_count,
        groups_per_branch,
        out_batch,
        out_local
    );
}

ON_API int on_nest_add_sheet(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz
) {
    return guarded(job, [&] {
        not_drawn(job);
        job->add_sheet({read_rings(ring_count, ring_sizes, xyz), set});
        return 0;
    });
}

ON_API int on_nest_add_spare_sheet(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz
) {
    return guarded(job, [&] {
        not_drawn(job);
        job->add_sheet({read_rings(ring_count, ring_sizes, xyz), set, true});
        return 0;
    });
}

ON_API int on_nest_add_group(
    on_nest* job,
    int batch,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies,
    int rotations,
    int rank
) {
    return guarded(job, [&] {
        not_drawn(job);
        job->add_group(
            {read_rings(ring_count, ring_sizes, xyz),
                batch,
                copies,
                rotations,
                rank}
        );
        return 0;
    });
}

constexpr size_t FIRST_NFP_SETTINGS =
    offsetof(on_nfp_settings, sheet_order); // the struct up to version 22

static on_nfp_settings complete(const on_nfp_settings* settings) {
    if (!settings || settings->struct_size < static_cast<int>(FIRST_NFP_SETTINGS))
        throw std::invalid_argument("on_nfp_settings.struct_size is not set.");

    on_nfp_settings s{};
    std::memcpy(&s, settings, std::min(sizeof s, static_cast<size_t>(settings->struct_size)));

    return s;
}

ON_API int on_nest_solve_nfp(on_nest* job, const on_nfp_settings* settings) {
    return guarded(job, [&] {
        const on_nfp_settings s = complete(settings);
        return job->solve_nfp(s, s.sheet_order != 0);
    });
}

ON_API void on_nest_stop(on_nest* job) {
    if (job)
        job->stop();
}

ON_API int on_nest_progress(
    on_nest* job,
    int* batch,
    int* attempt,
    long long* generation,
    double* fitness
) {
    if (!job)
        return 0;

    int b = 0;
    int a = 0;
    long long g = 0;
    double f = 0.0;
    const bool running = job->progress(
        b,
        a,
        g,
        f
    );

    if (batch)
        *batch = b;

    if (attempt)
        *attempt = a;

    if (generation)
        *generation = g;

    if (fitness)
        *fitness = f;

    if (running)
        return 1;

    return 0;
}

ON_API int on_nest_live(
    on_nest* job,
    int max_out,
    int* out_group,
    on_placement* out_at
) {
    // Runs beside the solver, so a failure must not touch the job's error text.
    if (!job)
        return ON_ERR_INPUT;

    try {
        return job->live(max_out, out_group, out_at);
    } catch (...) {
        return ON_ERR_SOLVE;
    }
}

ON_API int on_nest_result(
    on_nest* job,
    int max_out,
    int* out_group,
    int* out_sheet,
    on_placement* out_at
) {
    return guarded(job, [&] {
        return emit_instances(
            job->exact_result(),
            max_out,
            out_group,
            out_sheet,
            out_at
        );
    });
}

ON_API int on_nest_result_batches(on_nest* job, int max_out, int* out_batch) {
    return guarded(job, [&] {
        std::vector<int> batches;
        for (const SheetRef& s : job->used_sheets())
            batches.push_back(s.batch);
        return emit(
            batches,
            1,
            max_out,
            out_batch
        );
    });
}

ON_API double on_nest_batch_shift(on_nest* job, int batch) {
    if (job)
        return job->batch_shift(batch);

    return 0.0;
}

ON_API int on_nest_batch_rows(on_nest* job, int rows) {
    if (!job)
        return ON_ERR_INPUT;

    job->rows = rows != 0;

    return 0;
}

ON_API int on_nest_batch_move(on_nest* job, int batch, double* out_xy) {
    if (!job || !out_xy)
        return ON_ERR_INPUT;

    const Point3 move = job->move_of_batch(batch);
    out_xy[0] = move.x;
    out_xy[1] = move.y;

    return 0;
}

ON_API int on_nest_result_sheets(on_nest* job, int max_out, int* out_set_index) {
    return guarded(job, [&] {
        std::vector<int> flat;
        for (const SheetRef& s : job->used_sheets()) {
            flat.push_back(s.set);
            flat.push_back(s.index);
        }
        return emit(
            flat,
            2,
            max_out,
            out_set_index
        );
    });
}

ON_API double on_nest_fitness(on_nest* job) {
    if (job)
        return job->fitness();

    return 0.0;
}

ON_API int on_nest_flatten(on_nest* job, int batch, on_flat* out) {
    return guarded(job, [&] {
        job->flatten(batch, *out);
        return out->part_count;
    });
}

ON_API int on_nest_place(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int max_out,
    int* out_group,
    on_placement* out_at
) {
    return on_nest_place_mirrored(
        job,
        batch,
        tx,
        ty,
        angle,
        sheet,
        nullptr,
        max_out,
        out_group,
        out_at
    );
}

ON_API int on_nest_place_mirrored(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored,
    int max_out,
    int* out_group,
    on_placement* out_at
) {
    // Used for the live preview too, so it leaves the job's error text alone as well.
    if (!job)
        return ON_ERR_INPUT;

    try {
        std::vector<Instance> placed;

        for (const Instance& i : job->place(
                 batch,
                 tx,
                 ty,
                 angle,
                 sheet,
                 mirrored
             ))
            if (i.sheet >= 0)
                placed.push_back(i);

        return emit_instances(
            placed,
            max_out,
            out_group,
            nullptr,
            out_at
        );
    } catch (...) {
        return ON_ERR_SOLVE;
    }
}

ON_API int on_nest_set_result(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int sheets_used
) {
    return guarded(job, [&] {
        job->set_result(
            batch,
            tx,
            ty,
            angle,
            sheet,
            sheets_used
        );
        return 0;
    });
}

ON_API int on_nest_exact_fit(
    on_nest* job,
    int batch,
    const on_nfp_settings* settings,
    double seconds
) {
    return guarded(job, [&] {
        if (job->exact_fit(batch, complete(settings), seconds))
            return 1;

        return 0;
    });
}

ON_API int on_nest_assemble(on_nest* job) {
    return guarded(job, [&] {
        job->assemble();
        int left_out = 0;
        for (const Instance& i : job->result())
            if (i.sheet < 0)
                left_out++;
        return left_out;
    });
}

ON_API int on_nest_constructive(
    on_nest* job,
    int angle_count,
    const double* degrees,
    int mirror,
    int max_sheets,
    on_constructive_input* out
) {
    return guarded(job, [&] {
        job->constructive(
            angle_count,
            degrees,
            mirror != 0,
            max_sheets,
            *out
        );
        return 0;
    });
}

ON_API int on_nest_place_constructive(
    on_nest* job,
    int group,
    int sheet,
    double tx,
    double ty,
    double angle,
    int mirrored,
    on_placement* out
) {
    return guarded(job, [&] {
        *out = job->place_constructive(
            group,
            sheet,
            tx,
            ty,
            angle,
            mirrored != 0
        );
        return 0;
    });
}

static on_constructive_settings complete(const on_constructive_settings* settings) {
    if (!settings ||
        settings->struct_size < static_cast<int>(offsetof(on_constructive_settings, input_order)))
        throw std::invalid_argument("on_constructive_settings.struct_size is not set.");

    on_constructive_settings s{}; // a caller of an older version hands over a shorter block
    std::memcpy(&s, settings, std::min(sizeof(s), static_cast<size_t>(settings->struct_size)));

    return s;
}

ON_API int on_nest_constructive_batch(
    on_nest* job,
    int batch,
    const on_constructive_settings* settings,
    on_constructive_batch* out
) {
    return guarded(job, [&] {
        job->constructive_batch(batch, complete(settings), *out);
        return out->copy_count;
    });
}

ON_API int on_nest_constructive_run(
    on_nest* job,
    int batch,
    const on_constructive_settings* settings,
    on_constructive_batch* out
) {
    return guarded(job, [&] {
        return job->constructive_run(batch, complete(settings), *out);
    });
}

ON_API int on_nest_set_run(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    return guarded(job, [&] {
        return job->set_run(
            batch,
            tx,
            ty,
            angle,
            sheet,
            mirrored
        );
    });
}

ON_API int on_nest_set_mirrored(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored,
    int sheets_used
) {
    return guarded(job, [&] {
        job->set_result(
            batch,
            tx,
            ty,
            angle,
            sheet,
            sheets_used,
            mirrored
        );
        return 0;
    });
}

// ---- a whole solve ------------------------------------------------------------------------------

ON_API int on_nest_options_default(int solver, on_nest_options* options) {
    if (!options || options->struct_size < static_cast<int>(sizeof(int)))
        return ON_ERR_INPUT;

    on_nest_options o = default_options(solver);
    o.struct_size = options->struct_size;
    std::memcpy(options, &o, std::min(sizeof(o), static_cast<size_t>(options->struct_size)));

    return 0;
}

ON_API int on_nest_solve(on_nest* job, const on_nest_options* options) {
    return guarded(job, [&] {
        if (!options ||
            options->struct_size < static_cast<int>(offsetof(on_nest_options, rotations)))
            throw std::invalid_argument("on_nest_options.struct_size is not set.");
        on_nest_options o = default_options(options->solver);
        std::memcpy(&o, options, std::min(sizeof(o), static_cast<size_t>(options->struct_size)));
        job->solve(o);
        int left_out = 0;
        for (const Instance& i : job->result())
            if (i.sheet < 0)
                left_out++;
        return left_out;
    });
}

ON_API int on_nest_stage(on_nest* job, int* tidied) {
    if (!job)
        return 0;

    const int stage = job->stage;

    if (tidied)
        *tidied = stage ? 0 : job->tidied;

    return stage;
}

ON_API int on_nest_verdict(on_nest* job, int* overlaps, int* demoted) {
    if (!job)
        return ON_ERR_INPUT;

    if (overlaps)
        *overlaps = job->verdict.overlaps;

    if (demoted)
        *demoted = job->verdict.demoted;

    return 0;
}

ON_API int on_nest_add_sheet_drawn(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies
) {
    return guarded(job, [&] {
        return job->add_drawn_sheet({read_rings(ring_count, ring_sizes, xyz), set}, copies);
    });
}

ON_API int on_nest_add_part_drawn(
    on_nest* job,
    int batch,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies,
    int rotations,
    int rank
) {
    return guarded(job, [&] {
        return job->add_drawn_part(
            {read_rings(ring_count, ring_sizes, xyz),
                batch,
                copies,
                rotations,
                rank}
        );
    });
}

ON_API int on_nest_part_grain(
    on_nest* job,
    int part,
    double degrees,
    int one_way
) {
    return guarded(job, [&] {
        job->set_part_grain(part, degrees, one_way != 0);
        return 0;
    });
}

ON_API int on_nest_sheet_grain(on_nest* job, int sheet, double degrees) {
    return guarded(job, [&] {
        job->set_sheet_grain(sheet, degrees);
        return 0;
    });
}

ON_API int on_nest_result_drawn(
    on_nest* job,
    int max_out,
    int* out_part,
    int* out_copy,
    int* out_sheet,
    on_placement* out_at
) {
    return guarded(job, [&] {
        const std::vector<Instance> parts = job->drawn_result().parts;
        const int n = emit_instances(
            parts,
            max_out,
            out_part,
            out_sheet,
            out_at
        );
        for (int i = 0; i < n && out_copy; i++)
            out_copy[i] = i > 0 && out_part[i] == out_part[i - 1] ? out_copy[i - 1] + 1 : 0;
        return n;
    });
}

ON_API int on_nest_sheets_drawn(
    on_nest* job,
    int* out_counts,
    int* out_ring_counts,
    int* out_ring_sizes,
    double* out_xyz,
    int* out_problem
) {
    return guarded(job, [&] {
        if (!out_counts)
            throw std::invalid_argument("on_nest_sheets_drawn needs out_counts.");
        const std::vector<SheetEntry> sheets = job->drawn_result().sheets;
        int rings = 0;
        int points = 0;
        for (size_t s = 0; s < sheets.size(); s++) {
            if (out_ring_counts)
                out_ring_counts[s] = static_cast<int>(sheets[s].rings.size());
            if (out_problem)
                out_problem[s] = s < job->problems.size() ? job->problems[s] : 0;
            for (const std::vector<Point3>& ring : sheets[s].rings) {
                if (out_ring_sizes)
                    out_ring_sizes[rings] = static_cast<int>(ring.size());
                rings++;
                points += static_cast<int>(ring.size());
                if (out_xyz)
                    for (const Point3& p : ring) {
                        *out_xyz++ = p.x;
                        *out_xyz++ = p.y;
                        *out_xyz++ = p.z;
                    }
            }
        }
        out_counts[0] = static_cast<int>(sheets.size());
        out_counts[1] = rings;
        out_counts[2] = points;
        return 0;
    });
}

ON_API int on_nest_sheets_grain(on_nest* job, int max_out, double* out_degrees) {
    return guarded(job, [&] {
        const std::vector<SheetEntry> sheets = job->drawn_result().sheets;
        const int count = static_cast<int>(sheets.size());
        if (count > max_out || (count > 0 && !out_degrees))
            return -count;
        for (const SheetEntry& sheet : sheets)
            *out_degrees++ = sheet.grain;
        return count;
    });
}

ON_API int on_nest_message(on_nest* job, int i, on_message* out) {
    return guarded(job, [&] {
        const int count = static_cast<int>(job->messages.size());
        if (out && i >= 0 && i < count) {
            if (out->struct_size < static_cast<int>(sizeof(on_message)))
                throw std::invalid_argument("on_message.struct_size is not set.");
            const NestJob::Message& m = job->messages[i];
            *out = {out->struct_size,
                m.code,
                m.number,
                m.count,
                m.text.c_str()};
        }
        return count;
    });
}

ON_API int on_set_engines(const on_engines* engines) {
    if (!engines || engines->struct_size < static_cast<int>(offsetof(on_engines, np_poll_layout)))
        return ON_ERR_INPUT;

    on_engines given{};
    std::memcpy(
        &given, engines, std::min(sizeof(given), static_cast<size_t>(engines->struct_size))
    );
    set_engines(given);

    return 0;
}

// ---- rules of a solve ---------------------------------------------------------------------------

ON_API double on_sheet_distance(double spacing, double margin) {
    return sheet_distance(spacing, margin);
}

ON_API int on_tidy_fill(int input_order, int free_sheets) {
    return tidy_fill(input_order, free_sheets != 0);
}

ON_API int on_exact_fit_settings(
    int rotations,
    int seed,
    int use_holes,
    int input_order,
    on_nfp_settings* out
) {
    if (!out)
        return ON_ERR_INPUT;

    on_nfp_settings s = exact_fit_settings(
        rotations,
        seed,
        use_holes != 0,
        input_order
    );
    s.struct_size =
        static_cast<int>(FIRST_NFP_SETTINGS); // no more is written: the caller may be older
    std::memcpy(static_cast<void*>(out), &s, FIRST_NFP_SETTINGS);

    return 0;
}

ON_API double on_exact_fit_seconds(double solver_seconds) {
    return exact_fit_seconds(solver_seconds);
}
ON_API int on_constructive_params(
    const on_constructive_settings* settings,
    double seconds,
    int seed,
    int threads,
    int layout_search,
    int restarts,
    NcParams* out
) try {
    if (!out)
        return ON_ERR_INPUT;

    *out = constructive_params(
        complete(settings),
        seconds,
        seed,
        threads,
        layout_search != 0,
        restarts
    );

    return 0;
} catch (...) {
    return ON_ERR_INPUT;
}

ON_API int on_constructive_run_params(
    const on_constructive_batch* run, double left, NcParams* params
) {
    if (!run || !params)
        return ON_ERR_INPUT;

    constructive_run_params(*run, left, *params);

    return 0;
}

// ---- cutting ------------------------------------------------------------------------------------

ON_API int on_cut_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double tolerance,
    int order,
    int max_lines,
    int* out_sizes,
    int* out_sheets,
    int* out_sources,
    int max_points,
    int* out_points,
    int max_shared,
    int* out_shared,
    on_cut_report* report
) try {
    if (count < 0 || (count > 0 && (!sizes || !xy)) || !report || std::isnan(tolerance))
        return ON_ERR_INPUT;

    CutReport r;
    const std::vector<CutLine> lines = cut_lines(
        count,
        sizes,
        xy,
        kinds,
        sheets,
        tolerance,
        order ? CutOrder::Travel : CutOrder::Input,
        r
    );
    const int n = static_cast<int>(lines.size());
    const int shared = static_cast<int>(r.shared.size() / 2);
    int points = 0;

    for (const CutLine& l : lines)
        points += static_cast<int>(l.points.size());

    *report = {r.length_before,
        r.length_after,
        r.sheet_edge,
        r.travel,
        r.tolerance,
        r.starts_before,
        n,
        points,
        shared};

    if (n > max_lines || points > max_points || shared > max_shared)
        return -n;

    if (n > 0 &&
        (!out_sizes || !out_sheets || !out_sources || !out_points || (shared > 0 && !out_shared)))
        return ON_ERR_INPUT;

    std::copy(r.shared.begin(), r.shared.end(), out_shared);

    for (int k = 0; k < n; k++) {
        out_sizes[k] = static_cast<int>(lines[k].points.size());
        out_sheets[k] = lines[k].sheet;
        out_sources[k] = lines[k].source;
        out_points = std::copy(lines[k].points.begin(), lines[k].points.end(), out_points);
    }

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

// ---- labels -------------------------------------------------------------------------------------

namespace {

/// Reads parts as outlines with marks.
std::vector<LabelPart> label_parts(
    int count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* kinds
) {
    std::vector<LabelPart> parts(count);

    for (LabelPart& part : parts)
        for (int k = *line_counts++; k > 0; k--) {
            const int n = std::max(0, *sizes++);
            std::vector<std::vector<double>>& lines =
                kinds && *kinds++ != 0 ? part.markings : part.rings;
            lines.emplace_back(xy, xy + 2 * n);

            for (double v : lines.back())
                if (!std::isfinite(v))
                    throw std::invalid_argument("points");

            xy += 2 * n;
        }

    return parts;
}

on_label to_c(const Label& l) {
    return {l.x,
        l.y,
        l.dx,
        l.dy,
        l.height,
        static_cast<int>(l.state),
        0};
}

} // namespace

ON_API int on_place_labels(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const double* text_boxes,
    double height,
    double min_height,
    on_label* out,
    double* out_heights
) try {
    if (part_count < 0 ||
        (part_count > 0 && (!line_counts || !sizes || !xy || !text_boxes || !out)))
        return ON_ERR_INPUT;

    if (std::isnan(height) || std::isnan(min_height))
        return ON_ERR_INPUT;

    const std::vector<LabelPart> parts = label_parts(
        part_count,
        line_counts,
        sizes,
        xy,
        kinds
    );

    if (height <= 0)
        height = label_height(parts);

    if (min_height <= 0)
        min_height = height / 4;

    min_height = std::min(min_height, height);
    int placed = 0;

    for (int i = 0; i < part_count; i++) {
        const Label label = place_label(
            parts[i], {text_boxes[2 * i], text_boxes[2 * i + 1]},
            height,
            min_height
        );
        placed += label.state == LabelState::Inside;
        out[i] = to_c(label);
    }

    if (out_heights) {
        out_heights[0] = height;
        out_heights[1] = min_height;
    }

    return placed;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_move_label(const on_label* label, const on_placement* move, on_label* out) {
    if (!label || !move || !out)
        return ON_ERR_INPUT;

    Label l;
    l.x = label->x;
    l.y = label->y;
    l.dx = label->dx;
    l.dy = label->dy;
    l.height = label->height;
    l.state = static_cast<LabelState>(label->state);
    *out = to_c(move_label(
        l,
        move->m00,
        move->m01,
        move->m10,
        move->m11,
        move->tx,
        move->ty
    ));

    return 0;
}

ON_API int on_labels_beside(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    int label_count,
    const int* label_parts_of,
    const double* text_boxes,
    on_label* labels
) try {
    if (part_count < 0 || label_count < 0 || (part_count > 0 && (!line_counts || !sizes || !xy)))
        return ON_ERR_INPUT;

    if (label_count > 0 && (!label_parts_of || !text_boxes || !labels))
        return ON_ERR_INPUT;

    const std::vector<LabelPart> parts = label_parts(
        part_count,
        line_counts,
        sizes,
        xy,
        nullptr
    );
    std::vector<Label> taken;
    std::vector<TextBox> boxes;

    for (int k = 0; k < label_count; k++) {
        if (label_parts_of[k] < 0 || label_parts_of[k] >= part_count)
            return ON_ERR_INPUT;

        const TextBox box{text_boxes[2 * k], text_boxes[2 * k + 1]};
        const Label label = label_beside(
            parts,
            label_parts_of[k],
            box,
            labels[k].height,
            taken,
            boxes
        );
        labels[k] = to_c(label);

        if (label.state != LabelState::Beside)
            continue;

        taken.push_back(label);
        boxes.push_back(box);
    }

    return static_cast<int>(taken.size());
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

// ---- report -------------------------------------------------------------------------------------

namespace {

/// Reads parts of which only the rings count.
std::vector<PartRings> rings_of(
    int count,
    const int* line_counts,
    const int* sizes,
    const double* xy
) {
    std::vector<PartRings> out;

    for (LabelPart& part : label_parts(
             count,
             line_counts,
             sizes,
             xy,
             nullptr
         ))
        out.push_back(std::move(part.rings));

    return out;
}

double line_length(const std::vector<double>& p) {
    double sum = 0;

    for (size_t i = 2; i + 1 < p.size(); i += 2)
        sum += std::hypot(p[i] - p[i - 2], p[i + 1] - p[i - 1]);

    return sum;
}

/// The report for the C interface.
on_sheet_report to_c(const SheetReport& s) {
    return {s.width,
        s.height,
        s.area,
        s.part_area,
        s.free_x,
        s.free_y,
        s.free_width,
        s.free_height,
        s.cut_length,
        s.parts,
        s.starts};
}

/// The report from the C interface.
SheetReport from_c(const on_sheet_report& s) {
    return {s.width,
        s.height,
        s.area,
        s.part_area,
        s.free_x,
        s.free_y,
        s.free_width,
        s.free_height,
        s.cut_length,
        s.parts,
        s.starts};
}

/// The given one, or else the one around the part; -1 = none.
int sheet_of(
    int part,
    const int* part_sheets,
    const std::vector<PartRings>& sheets,
    const std::vector<PartRings>& parts
) {
    if (part_sheets)
        return std::max(-1, part_sheets[part]);

    return sheet_around(sheets, parts[part]);
}

void add_cut(const std::vector<double>& line, SheetReport& report) {
    report.cut_length += line_length(line);
    report.starts++;
}

/// The part's own outlines as lines to cut.
void add_outlines(const PartRings& part, SheetReport& report) {
    for (std::vector<double> ring : part) {
        if (ring.size() < 4)
            continue;

        ring.insert(ring.end(), {ring[0], ring[1]});
        add_cut(ring, report);
    }
}

/// Writes the box and the free rectangle of a sheet into its report.
void measure_sheet(
    const PartRings& sheet, const std::vector<const PartRings*>& parts, SheetReport& report
) {
    double x0 = INFINITY;
    double y0 = INFINITY;
    double x1 = -INFINITY;
    double y1 = -INFINITY;

    for (const std::vector<double>& ring : sheet)
        for (size_t i = 0; i + 1 < ring.size(); i += 2) {
            x0 = std::min(x0, ring[i]);
            x1 = std::max(x1, ring[i]);
            y0 = std::min(y0, ring[i + 1]);
            y1 = std::max(y1, ring[i + 1]);
        }

    if (x1 > x0) {
        report.width = x1 - x0;
        report.height = y1 - y0;
    }

    report.area = material_area(sheet);
    free_rectangle(sheet, parts, report);
}

} // namespace

ON_API int on_sheets_of_rings(
    int count,
    const int* sizes,
    const double* xy,
    int* out_sheet
) try {
    if (count < 0 || (count > 0 && (!sizes || !xy || !out_sheet)))
        return ON_ERR_INPUT;

    PartRings rings;

    if (count > 0)
        rings = rings_of(
            1,
            &count,
            sizes,
            xy
        )[0];
    else
        rings = PartRings();

    const std::vector<int> sheet = sheets_of_rings(rings);
    std::copy(sheet.begin(), sheet.end(), out_sheet);

    if (sheet.empty())
        return 0;

    return *std::max_element(sheet.begin(), sheet.end()) + 1;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_nest_report(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* part_sheets,
    int sheet_count,
    const int* sheet_line_counts,
    const int* sheet_sizes,
    const double* sheet_xy,
    int cut_count,
    const int* cut_sizes,
    const double* cut_xy,
    on_sheet_report* out,
    int* out_sheets,
    on_sheet_report* total
) try {
    if (part_count < 0 || sheet_count < 0 || (part_count > 0 && (!line_counts || !sizes || !xy)))
        return ON_ERR_INPUT;

    if (sheet_count > 0 && (!sheet_line_counts || !sheet_sizes || !sheet_xy || !out))
        return ON_ERR_INPUT;

    if (cut_count > 0 && (!cut_sizes || !cut_xy))
        return ON_ERR_INPUT;

    const std::vector<PartRings> parts = rings_of(
        part_count,
        line_counts,
        sizes,
        xy
    );
    const std::vector<PartRings> sheets = rings_of(
        sheet_count,
        sheet_line_counts,
        sheet_sizes,
        sheet_xy
    );
    const std::vector<int> one(std::max(0, cut_count), 1);
    const std::vector<PartRings> cuts = rings_of(
        std::max(0, cut_count),
        one.data(),
        cut_sizes,
        cut_xy
    );

    std::vector<SheetReport> reports(sheet_count);
    std::vector<std::vector<const PartRings*>> on(sheet_count);
    int placed = 0;

    for (int i = 0; i < part_count; i++) {
        const int s = sheet_of(
            i,
            part_sheets,
            sheets,
            parts
        );

        if (s >= sheet_count)
            return ON_ERR_INPUT;

        if (out_sheets)
            out_sheets[i] = s;

        if (s < 0)
            continue;

        placed++;
        on[s].push_back(&parts[i]);
        reports[s].parts++;
        reports[s].part_area += material_area(parts[i]);

        if (cut_count < 0)
            add_outlines(parts[i], reports[s]);
    }

    for (const PartRings& cut : cuts) {
        const int s = sheet_around(sheets, cut);

        if (s >= 0 && cut[0].size() >= 4)
            add_cut(cut[0], reports[s]);
    }

    for (int s = 0; s < sheet_count; s++) {
        measure_sheet(sheets[s], on[s], reports[s]);
        out[s] = to_c(reports[s]);
    }

    if (total)
        *total = to_c(report_total(reports));

    return placed;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_rest(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* part_sheets,
    int sheet_count,
    const int* sheet_line_counts,
    const int* sheet_sizes,
    const double* sheet_xy,
    double smallest,
    double gap,
    int max_out,
    int* out_sizes,
    double* out_xy
) try {
    if (part_count < 0 || sheet_count < 0 || (part_count > 0 && (!line_counts || !sizes || !xy)))
        return ON_ERR_INPUT;

    if (sheet_count > 0 && (!sheet_line_counts || !sheet_sizes || !sheet_xy || !out_sizes))
        return ON_ERR_INPUT;

    const std::vector<PartRings> parts = rings_of(
        part_count,
        line_counts,
        sizes,
        xy
    );
    const std::vector<PartRings> sheets = rings_of(
        sheet_count,
        sheet_line_counts,
        sheet_sizes,
        sheet_xy
    );
    std::vector<std::vector<const PartRings*>> on(sheet_count);

    for (int i = 0; i < part_count; i++) {
        const int s = sheet_of(
            i,
            part_sheets,
            sheets,
            parts
        );

        if (s >= sheet_count)
            return ON_ERR_INPUT;

        if (s >= 0)
            on[s].push_back(&parts[i]);
    }

    std::vector<double> all;

    for (int s = 0; s < sheet_count; s++) {
        const std::vector<double> rest = sheet_rest(
            sheets[s],
            on[s],
            smallest,
            gap
        );
        out_sizes[s] = static_cast<int>(rest.size() / 2);
        all.insert(all.end(), rest.begin(), rest.end());
    }

    const int n = static_cast<int>(all.size() / 2);

    if (n > max_out || (n > 0 && !out_xy))
        return -n;

    std::copy(all.begin(), all.end(), out_xy);

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_report_text(
    int kind,
    int sheet_count,
    const on_sheet_report* sheets,
    int part_count,
    const int* part_groups,
    const int* part_sheets,
    int group_count,
    const char* names,
    int first_sheet,
    int max_out,
    char* out
) try {
    if (kind < 0 || kind > 2 || sheet_count < 0 || part_count < 0 || group_count < 0 ||
        (sheet_count > 0 && !sheets) || (part_count > 0 && (!part_groups || !part_sheets)) ||
        (group_count > 0 && !names))
        return ON_ERR_INPUT;

    ReportText r;

    for (int s = 0; s < sheet_count; s++)
        r.sheets.push_back(from_c(sheets[s]));

    r.groups.assign(part_groups, part_groups + part_count);
    r.on_sheet.assign(part_sheets, part_sheets + part_count);

    for (int g : r.groups)
        if (g < 0 || g >= group_count)
            return ON_ERR_INPUT;

    for (int& s : r.on_sheet) {
        if (s >= sheet_count)
            return ON_ERR_INPUT;

        s = std::max(-1, s);
    }

    for (int g = 0; g < group_count; g++) {
        r.names.emplace_back(names);
        names += r.names.back().size() + 1;
    }

    r.first_sheet = first_sheet;
    std::string text;

    if (kind == 2)
        text = report_csv(r);
    else
        text = report_lines(r, kind == 0);

    const int size = static_cast<int>(text.size());

    if (size > max_out || !out)
        return -size;

    std::copy(text.begin(), text.end(), out);

    return size;
} catch (...) {
    return ON_ERR_SOLVE;
}

// ---- flat plates out of solids ------------------------------------------------------------------

struct on_plates {
    Plates plates;
};

/// Reads points and moves the pointer past them.
static std::vector<Point3a> plate_points(int count, const double*& from) {
    if (count < 0)
        throw std::invalid_argument("count");

    std::vector<Point3a> out(count);

    for (Point3a& p : out)
        for (double& v : p) {
            v = *from++;

            if (!std::isfinite(v))
                throw std::invalid_argument("number");
        }

    return out;
}

/// Reads one face of a solid and moves the pointers past it.
static PlateFace read_face(
    bool planar,
    int loops,
    const int*& sizes,
    const double*& xyz,
    int count,
    const double*& points,
    const double*& normals
) {
    PlateFace face;
    face.planar = planar;

    for (; loops > 0; loops--) {
        if (*sizes < 1)
            throw std::invalid_argument("loop");

        face.loops.push_back(plate_points(*sizes++, xyz));
    }

    face.points = plate_points(count, points);
    face.normals = plate_points(count, normals);

    return face;
}

ON_API on_plates* on_plates_create(
    int solid_count,
    const int* face_counts,
    const int* face_planar,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_xyz,
    const int* normal_counts,
    const double* normal_points,
    const double* normals,
    const int* kinds,
    double tolerance,
    double equal,
    int turn,
    double x,
    double y,
    double gap
) try {
    if (solid_count < 0 || !(tolerance > 0) || !(equal > 0) || !(gap >= 0) ||
        !std::isfinite(x + y + gap + equal + tolerance))
        return nullptr;

    if (solid_count > 0 && (!face_counts || !face_planar || !loop_counts || !loop_sizes ||
                               !loop_xyz || !normal_counts || !normal_points || !normals))
        return nullptr;

    std::vector<PlateSolid> solids(solid_count);

    for (int s = 0; s < solid_count; s++) {
        if (face_counts[s] < 0)
            return nullptr;

        for (int f = 0; f < face_counts[s]; f++)
            solids[s].push_back(read_face(
                *face_planar++ != 0,
                *loop_counts++,
                loop_sizes,
                loop_xyz,
                *normal_counts++,
                normal_points,
                normals
            ));
    }

    return new on_plates{find_plates(
        solids,
        kinds,
        tolerance,
        equal,
        turn != 0,
        x,
        y,
        gap
    )};
} catch (...) {
    return nullptr;
}

ON_API void on_plates_destroy(on_plates* plates) {
    delete plates;
}

ON_API int on_plates_counts(const on_plates* plates, int* out4) {
    if (!plates || !out4)
        return ON_ERR_INPUT;

    const Plates& p = plates->plates;
    out4[0] = static_cast<int>(p.parts.size());
    out4[1] = static_cast<int>(p.groups.size());
    out4[2] = out4[3] = 0;

    for (const PlatePart& part : p.parts)
        for (const PlateRing& ring : part.rings) {
            out4[2]++;
            out4[3] += static_cast<int>(ring.points.size());
        }

    return 0;
}

ON_API int on_plates_solids(
    const on_plates* plates,
    int* out_state,
    int* out_part,
    double* out_thickness,
    double* out_moves
) {
    if (!plates)
        return ON_ERR_INPUT;

    const Plates& p = plates->plates;

    if (out_state)
        std::copy(p.state.begin(), p.state.end(), out_state);

    if (out_thickness)
        std::copy(p.thickness.begin(), p.thickness.end(), out_thickness);

    if (out_moves)
        for (const std::array<double, 16>& m : p.move)
            out_moves = std::copy(m.begin(), m.end(), out_moves);

    if (out_part) {
        std::fill(out_part, out_part + p.state.size(), -1);

        for (size_t k = 0; k < p.parts.size(); k++)
            for (int s : p.parts[k].solids)
                out_part[s] = static_cast<int>(k);
    }

    return 0;
}

ON_API int on_plates_parts(
    const on_plates* plates,
    int* out_groups,
    int* out_twins,
    int* out_ring_counts,
    int* out_ring_sizes,
    int* out_ring_faces,
    int* out_ring_loops,
    double* out_xy,
    double* out_group_thickness
) {
    if (!plates)
        return ON_ERR_INPUT;

    const Plates& p = plates->plates;

    for (const PlatePart& part : p.parts) {
        if (out_groups)
            *out_groups++ = part.group;

        if (out_twins)
            *out_twins++ = part.turned_twin;

        if (out_ring_counts)
            *out_ring_counts++ = static_cast<int>(part.rings.size());

        for (const PlateRing& ring : part.rings) {
            if (out_ring_sizes)
                *out_ring_sizes++ = static_cast<int>(ring.points.size());

            if (out_ring_faces)
                *out_ring_faces++ = ring.face;

            if (out_ring_loops)
                *out_ring_loops++ = ring.loop;

            if (out_xy)
                for (const std::array<double, 2>& q : ring.points) {
                    *out_xy++ = q[0];
                    *out_xy++ = q[1];
                }
        }
    }

    if (out_group_thickness)
        std::copy(p.groups.begin(), p.groups.end(), out_group_thickness);

    return 0;
}

// ---- bodies -------------------------------------------------------------------------------------

struct on_bodies {
    std::vector<PlateSolid> solids;
    std::vector<BodyInput> inputs;
};

ON_API on_bodies* on_bodies_new(void) try { return new on_bodies; } catch (...) {
    return nullptr;
}

ON_API void on_bodies_destroy(on_bodies* bodies) {
    delete bodies;
}

ON_API int on_bodies_add(
    on_bodies* bodies,
    int face_count,
    const int* face_kinds,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_xyz,
    const int* normal_counts,
    const double* normal_points,
    const double* normals,
    int edge_count,
    const int* edge_sizes,
    const double* edge_xyz
) try {
    if (!bodies || face_count < 0 || edge_count < 0 ||
        (edge_count > 0 && (!edge_sizes || !edge_xyz)) ||
        (face_count > 0 && (!face_kinds || !loop_counts || !loop_sizes || !loop_xyz ||
                               !normal_counts || !normal_points || !normals)))
        return ON_ERR_INPUT;

    PlateSolid solid;
    BodyInput input;

    for (int f = 0; f < face_count; f++) {
        solid.push_back(read_face(
            face_kinds[f] == 1,
            loop_counts[f],
            loop_sizes,
            loop_xyz,
            normal_counts[f],
            normal_points,
            normals
        ));
        solid.back().facets = face_kinds[f] == 2;
    }

    for (int e = 0; e < edge_count; e++)
        input.edges.push_back(plate_points(edge_sizes[e], edge_xyz));

    bodies->solids.push_back(std::move(solid));
    bodies->inputs.push_back(std::move(input));

    return static_cast<int>(bodies->solids.size()) - 1;
} catch (...) {
    return ON_ERR_INPUT;
}

ON_API int on_bodies_add_mesh(
    on_bodies* bodies,
    int point_count,
    const double* xyz,
    int triangle_count,
    const int* corners,
    double tolerance
) try {
    if (!bodies || point_count < 0 || triangle_count < 0 || !(tolerance > 0) ||
        (point_count > 0 && !xyz) || (triangle_count > 0 && !corners))
        return ON_ERR_INPUT;

    std::vector<std::array<int, 3>> triangles(triangle_count);

    for (std::array<int, 3>& t : triangles)
        for (int& v : t) {
            v = *corners++;

            if (v < 0 || v >= point_count)
                return ON_ERR_INPUT;
        }

    BodyInput input;
    input.mesh = true;
    PlateSolid solid = mesh_faces(
        plate_points(point_count, xyz),
        triangles,
        tolerance,
        input.edges
    );
    bodies->solids.push_back(std::move(solid));
    bodies->inputs.push_back(std::move(input));

    return static_cast<int>(bodies->solids.size()) - 1;
} catch (...) {
    return ON_ERR_INPUT;
}

ON_API int on_bodies_side_up(
    on_bodies* bodies,
    int body,
    int flags,
    const double* point3,
    const double* normal3
) {
    if (!bodies || body < 0 || body >= static_cast<int>(bodies->inputs.size()) ||
        ((flags & 1) && !point3) || ((flags & 6) && !normal3))
        return ON_ERR_INPUT;

    BodyInput& input = bodies->inputs[body];
    input.has_point = (flags & 1) != 0;
    input.has_normal = (flags & 6) != 0;
    input.drawing = (flags & 4) != 0;

    if (input.has_point)
        std::copy(point3, point3 + 3, input.point.begin());

    if (!input.has_normal)
        return 0;

    const double l =
        std::sqrt(normal3[0] * normal3[0] + normal3[1] * normal3[1] + normal3[2] * normal3[2]);

    if (!(l > 0) || !std::isfinite(l))
        return ON_ERR_INPUT;

    for (int k = 0; k < 3; k++)
        input.normal[k] = normal3[k] / l;

    return 0;
}

ON_API on_plates* on_bodies_solve(
    const on_bodies* bodies,
    const int* kinds,
    double tolerance,
    double equal,
    int face_outline,
    double x,
    double y,
    double gap
) try {
    if (!bodies || !(tolerance > 0) || !(equal > 0) || !(gap >= 0) ||
        !std::isfinite(x + y + gap + equal + tolerance))
        return nullptr;

    const BodyOptions options{&bodies->inputs, face_outline != 0};

    return new on_plates{find_plates(
        bodies->solids,
        kinds,
        tolerance,
        equal,
        false,
        x,
        y,
        gap,
        &options
    )};
} catch (...) {
    return nullptr;
}

ON_API int on_bodies_counts(const on_plates* plates, int* out4) {
    if (!plates || !out4)
        return ON_ERR_INPUT;

    std::fill(out4, out4 + 4, 0);

    for (const PlatePart& part : plates->plates.parts)
        for (const PlateMark& m : part.marks) {
            out4[0]++;
            out4[1] += static_cast<int>(m.points.size());
        }

    for (const BodySide& side : plates->plates.sides)
        for (const std::vector<std::array<double, 3>>& loop : side.loops) {
            out4[2]++;
            out4[3] += static_cast<int>(loop.size());
        }

    return 0;
}

ON_API int on_bodies_marks(
    const on_plates* plates,
    int* out_mark_counts,
    int* out_sizes,
    int* out_edges,
    double* out_xy
) {
    if (!plates || !out_mark_counts || !out_sizes || !out_edges || !out_xy)
        return ON_ERR_INPUT;

    for (const PlatePart& part : plates->plates.parts) {
        *out_mark_counts++ = static_cast<int>(part.marks.size());

        for (const PlateMark& m : part.marks) {
            *out_sizes++ = static_cast<int>(m.points.size());
            *out_edges++ = m.edge;

            for (const std::array<double, 2>& p : m.points)
                out_xy = std::copy(p.begin(), p.end(), out_xy);
        }
    }

    return 0;
}

ON_API int on_bodies_sides(
    const on_plates* plates,
    int* out_flags,
    double* out_normals,
    int* out_loop_counts,
    int* out_loop_sizes,
    double* out_xyz
) {
    if (!plates || !out_flags || !out_normals || !out_loop_counts || !out_loop_sizes || !out_xyz)
        return ON_ERR_INPUT;

    for (const BodySide& side : plates->plates.sides) {
        *out_flags++ = side.flags;
        out_normals = std::copy(side.normal.begin(), side.normal.end(), out_normals);
        *out_loop_counts++ = static_cast<int>(side.loops.size());

        for (const std::vector<std::array<double, 3>>& loop : side.loops) {
            *out_loop_sizes++ = static_cast<int>(loop.size());

            for (const Point3a& p : loop)
                out_xyz = std::copy(p.begin(), p.end(), out_xyz);
        }
    }

    return 0;
}

ON_API int on_bodies_slants(const on_plates* plates, double* out_degrees) {
    if (!plates || !out_degrees)
        return ON_ERR_INPUT;

    for (const BodySide& side : plates->plates.sides)
        *out_degrees++ = side.slant;

    return 0;
}

// ---- drawings -----------------------------------------------------------------------------------

struct on_drawing {
    Drawing drawing;
    Pt origin;
};

ON_API on_drawing* on_drawing_create(
    int piece_count,
    const int* kinds,
    const int* closed,
    const int* sizes,
    const double* xy,
    double tolerance,
    double gap,
    int keep_notes
) try {
    if (piece_count < 0 || !(tolerance > 0) || !(gap >= 0) || !std::isfinite(tolerance + gap) ||
        (piece_count > 0 && (!kinds || !closed || !sizes || !xy)))
        return nullptr;

    // Far from the origin the products of coordinates lose digits.
    Pt origin;

    if (piece_count > 0 && sizes[0] > 0)
        origin = Pt{xy[0], xy[1]};
    else
        origin = Pt{};

    std::vector<DrawingPiece> pieces(piece_count);

    for (int i = 0; i < piece_count; i++) {
        if (sizes[i] < 0 || kinds[i] < 0 || kinds[i] > 2 || (kinds[i] == 0 && sizes[i] != 2) ||
            (kinds[i] == 1 && sizes[i] < 3))
            return nullptr;

        pieces[i].kind = kinds[i];
        pieces[i].source = i;
        pieces[i].closed_curve = closed[i];

        for (int k = 0; k < sizes[i]; k++, xy += 2) {
            if (!std::isfinite(xy[0] + xy[1]))
                return nullptr;

            pieces[i].points.push_back(Pt{xy[0], xy[1]} - origin);
        }
    }

    return new on_drawing{repair_drawing(
                              pieces,
                              tolerance,
                              gap,
                              keep_notes != 0
                          ),
        origin};
} catch (...) {
    return nullptr;
}

ON_API void on_drawing_destroy(on_drawing* drawing) {
    delete drawing;
}

ON_API double on_drawing_dashes(const on_drawing* drawing) {
    if (drawing)
        return drawing->drawing.dashes;

    return 0;
}

ON_API int on_drawing_counts(const on_drawing* drawing, int* out3) {
    if (!drawing || !out3)
        return ON_ERR_INPUT;

    out3[0] = static_cast<int>(drawing->drawing.chains.size());
    out3[1] = 0;

    for (const DrawingChain& c : drawing->drawing.chains)
        out3[1] += static_cast<int>(c.pieces.size());

    out3[2] = static_cast<int>(drawing->drawing.marks.size());

    return 0;
}

ON_API int on_drawing_result(
    const on_drawing* drawing,
    int* out_roles,
    int* out_outlines,
    int* out_sizes,
    int* out_kinds,
    int* out_sources,
    double* out_xy6,
    int* out_marks,
    double* out_places
) {
    if (!drawing || !out_roles || !out_outlines || !out_sizes || !out_kinds || !out_sources ||
        !out_xy6 || !out_marks || !out_places)
        return ON_ERR_INPUT;

    const auto put = [&](double*& to, Pt p) {
        *to++ = p.x + drawing->origin.x;
        *to++ = p.y + drawing->origin.y;
    };

    for (const DrawingChain& c : drawing->drawing.chains) {
        *out_roles++ = c.role;
        *out_outlines++ = c.outline;
        *out_sizes++ = static_cast<int>(c.pieces.size());

        for (int i : c.pieces) {
            const DrawingPiece& p = drawing->drawing.pieces[i < 0 ? ~i : i];
            Pt middle;

            if (p.points.size() == 2)
                middle = Pt{
                    0.5 * (p.points[0].x + p.points[1].x), 0.5 * (p.points[0].y + p.points[1].y)};
            else
                middle = p.points[p.points.size() / 2];

            *out_kinds++ = p.kind + (i < 0 ? 4 : 0) + (p.changed ? 8 : 0);
            *out_sources++ = p.source;
            put(out_xy6, i < 0 ? p.points.back() : p.points.front());
            put(out_xy6, middle);
            put(out_xy6, i < 0 ? p.points.front() : p.points.back());
        }
    }

    for (const DrawingMark& m : drawing->drawing.marks) {
        *out_marks++ = m.kind;
        put(out_places, m.at);
    }

    return 0;
}

// ---- tidy layouts -------------------------------------------------------------------------------

namespace {

/// The rings of `count` owners, one after the other.
std::vector<PartRings> read_rings(
    int count,
    const int* ring_counts,
    const int* sizes,
    const double* at
) {
    std::vector<PartRings> out(count);

    for (int k = 0; k < count; k++)
        for (int r = 0; r < ring_counts[k]; r++) {
            const int size = *sizes++;

            if (size < 0)
                throw std::invalid_argument("ring size");

            out[k].emplace_back(at, at + 2 * size);
            at += 2 * size;
        }

    return out;
}

/// The settings of the tidy finish from the C interface.
TidySettings from_c(const on_tidy_settings& settings) {
    TidySettings s;
    s.gap = settings.gap;
    s.edge_gap = settings.edge_gap;
    s.tolerance = settings.tolerance;
    s.passes = settings.passes;
    s.pairs = settings.pairs != 0;
    s.work = settings.work;
    s.solid_parts = (settings.reserved & 1) != 0;

    return s;
}

} // namespace

ON_API int on_tidy_layout(
    int group_count,
    const int* group_ring_counts,
    const int* ring_sizes,
    const double* xy,
    const int* group_rotations,
    int sheet_count,
    const int* sheet_ring_counts,
    const int* sheet_ring_sizes,
    const double* sheet_xy,
    int copy_count,
    const int* copy_groups,
    const int* copy_sheets,
    const int* copy_mirrored,
    double* angle,
    double* tx,
    double* ty,
    const on_tidy_settings* settings,
    on_tidy_report* report
) try {
    if (group_count < 0 || sheet_count < 0 || copy_count < 0 || !settings ||
        settings->struct_size < static_cast<int>(sizeof(on_tidy_settings)) ||
        (group_count > 0 && (!group_ring_counts || !ring_sizes || !xy)) ||
        (sheet_count > 0 && (!sheet_ring_counts || !sheet_ring_sizes || !sheet_xy)) ||
        (copy_count > 0 && (!copy_groups || !copy_sheets || !angle || !tx || !ty)))
        return ON_ERR_INPUT;

    std::vector<PartRings> rings = read_rings(
        group_count,
        group_ring_counts,
        ring_sizes,
        xy
    );
    std::vector<TidyGroup> groups(group_count);

    for (int g = 0; g < group_count; g++)
        groups[g] = {std::move(rings[g]), group_rotations ? group_rotations[g] : 0};

    rings = read_rings(
        sheet_count,
        sheet_ring_counts,
        sheet_ring_sizes,
        sheet_xy
    );
    std::vector<TidySheet> sheets(sheet_count);

    for (int s = 0; s < sheet_count; s++)
        sheets[s].rings = std::move(rings[s]);

    std::vector<TidyCopy> copies(copy_count);

    for (int k = 0; k < copy_count; k++) {
        if (std::isnan(angle[k]) || std::isnan(tx[k]) || std::isnan(ty[k]))
            return ON_ERR_INPUT;

        copies[k] = {copy_groups[k],
            copy_sheets[k],
            copy_mirrored && copy_mirrored[k] != 0,
            angle[k],
            tx[k],
            ty[k]};
    }

    const TidyReport r = tidy_layout(
        groups,
        sheets,
        copies,
        from_c(*settings)
    );

    for (int k = 0; k < copy_count; k++) {
        angle[k] = copies[k].angle;
        tx[k] = copies[k].tx;
        ty[k] = copies[k].ty;
    }

    if (report)
        *report = {r.contact_before,
            r.contact_after,
            r.moved,
            r.paired};

    return r.moved;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_nest_tidy(
    on_nest* job,
    const on_tidy_settings* settings,
    int rotations,
    on_tidy_report* report
) {
    return guarded(job, [&] {
        if (!settings || settings->struct_size < static_cast<int>(sizeof(on_tidy_settings)))
            throw std::invalid_argument("on_tidy_settings.struct_size is not set.");
        TidySettings s;
        s.gap = settings->gap;
        s.edge_gap = settings->edge_gap;
        s.tolerance = settings->tolerance;
        s.passes = settings->passes;
        s.pairs = settings->pairs != 0;
        s.work = settings->work;
        s.solid_parts = (settings->reserved & 1) != 0;
        s.fill = static_cast<TidyFill>((settings->reserved >> 1) & 3);
        s.free_sheets = (settings->reserved & 8) != 0;
        const TidyReport r = job->tidy(s, rotations);
        if (report)
            *report = {r.contact_before,
                r.contact_after,
                r.moved,
                r.paired};
        return r.moved;
    });
}

ON_API int on_nest_few_parts(on_nest* job, int input_order) {
    return guarded(job, [&] {
        if (input_order == 0 && job->few_parts())
            return 1;

        return 0;
    });
}

ON_API int on_nest_fewer_sheets(on_nest* job, const on_groups_settings* settings) {
    return guarded(job, [&] {
        if (!settings || settings->struct_size < static_cast<int>(sizeof(on_groups_settings)))
            throw std::invalid_argument("on_groups_settings.struct_size is not set.");
        if (settings->input_order)
            return 0;
        FewPartsSettings s;
        s.search.seed = settings->seed;
        s.search.seconds = settings->seconds;
        s.search.work = settings->work;
        s.rotations = settings->rotations;
        s.solid_parts = settings->solid_parts != 0;
        s.nc_solve = settings->nc_solve;
        s.together = (settings->reserved & 1) != 0;
        return job->fewer_sheets(s);
    });
}

ON_API int on_pair_block(
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    int rotations,
    double gap,
    int max_points,
    double* out_xy,
    double* out8
) try {
    if (ring_count <= 0 || !ring_sizes || !xy || !out8 || max_points < 0 ||
        (max_points > 0 && !out_xy))
        return ON_ERR_INPUT;

    TidyGroup group;
    group.rotations = rotations;

    for (int r = 0; r < ring_count; xy += 2 * ring_sizes[r++]) {
        if (ring_sizes[r] < 0)
            return ON_ERR_INPUT;

        group.rings.emplace_back(xy, xy + 2 * ring_sizes[r]);
    }

    const PairBlock b = pair_block(group, gap);
    const double values[8] = {b.angle,
        b.turn,
        b.dx,
        b.dy,
        b.fill,
        b.single_fill,
        b.rectangle ? 1.0 : 0.0,
        0.0};
    std::copy(values, values + 8, out8);

    if (!b.ok)
        return 0;

    const int n = static_cast<int>(b.outline.size() / 2);

    if (n > max_points)
        return -n;

    std::copy(b.outline.begin(), b.outline.end(), out_xy);

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

// ---- unrolling curved faces ---------------------------------------------------------------------

struct on_unroll {
    Unrolled result;
};

namespace {

/// Reads points and moves the pointer past them.
std::vector<Point3a> read_points(int count, const double*& from) {
    if (count < 0)
        throw std::invalid_argument("count");

    std::vector<Point3a> out(count);

    for (Point3a& p : out)
        for (double& v : p)
            v = *from++;

    return out;
}

/// Reads one face to unroll and moves the pointers past it.
UnrollFace read_unroll_face(
    const int* degrees,
    const int* counts,
    const double*& knots,
    const double*& control_points,
    int loop_count,
    const int*& loop_sizes,
    const double*& loop_points
) {
    UnrollFace face;
    face.planar = degrees[0] == 0;

    if (!face.planar) {
        NurbsSurface& s = face.surface;
        s.degree_u = degrees[0];
        s.degree_v = degrees[1];
        s.count_u = counts[0];
        s.count_v = counts[1];

        if (s.degree_u < 1 || s.degree_v < 1 || s.count_u <= s.degree_u || s.count_v <= s.degree_v)
            throw std::invalid_argument("surface");

        s.knots_u.assign(knots, knots + s.count_u + s.degree_u + 1);
        knots += s.knots_u.size();
        s.knots_v.assign(knots, knots + s.count_v + s.degree_v + 1);
        knots += s.knots_v.size();
        s.points.assign(
            control_points, control_points + static_cast<size_t>(s.count_u) * s.count_v * 4
        );
        control_points += s.points.size();
    }

    if (loop_count < 0)
        throw std::invalid_argument("loops");

    for (int l = 0; l < loop_count; l++)
        face.loops.push_back(read_points(*loop_sizes++, loop_points));

    return face;
}

} // namespace

namespace {

bool usable(const on_unroll_settings& s) {
    return s.struct_size == static_cast<int>(sizeof(on_unroll_settings)) &&
           std::isfinite(s.tolerance + s.join_tolerance + s.curvature_limit + s.gap);
}

/// The settings of Unroll from the C interface.
UnrollSettings from_c(const on_unroll_settings& settings) {
    UnrollSettings s;
    s.tolerance = settings.tolerance;
    s.join_tolerance = settings.join_tolerance;
    s.curvature_limit = settings.curvature_limit;
    s.gap = settings.gap;
    s.separate = settings.separate != 0;
    s.rulings = settings.rulings;

    return s;
}

} // namespace

ON_API on_unroll* on_unroll_create(
    int face_count,
    const int* degrees,
    const int* counts,
    const double* knots,
    const double* control_points,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_points,
    int joint_count,
    const int* joints,
    int carried_count,
    const int* carried_faces,
    const int* carried_sizes,
    const double* carried_xyz,
    const on_unroll_settings* settings
) try {
    if (face_count < 0 || joint_count < 0 || carried_count < 0)
        return nullptr;

    if (!settings || !usable(*settings))
        return nullptr;

    if (face_count > 0 && (!degrees || !counts || !loop_counts || !loop_sizes || !loop_points))
        return nullptr;

    if ((joint_count > 0 && !joints) ||
        (carried_count > 0 && (!carried_faces || !carried_sizes || !carried_xyz)))
        return nullptr;

    std::vector<UnrollFace> faces;

    for (int f = 0; f < face_count; f++) {
        if (degrees[2 * f] != 0 && (!knots || !control_points))
            return nullptr;

        faces.push_back(read_unroll_face(
            degrees + 2 * f,
            counts + 2 * f,
            knots,
            control_points,
            loop_counts[f],
            loop_sizes,
            loop_points
        ));
    }

    std::vector<UnrollJoint> joined(joint_count);

    for (int j = 0; j < joint_count; j++) {
        const int* q = joints + 8 * j;
        joined[j] = {q[0],
            q[1],
            q[2],
            q[3],
            q[4],
            q[5],
            q[6],
            q[7]};
    }

    std::vector<UnrollCarried> carried(carried_count);

    for (int k = 0; k < carried_count; k++) {
        carried[k].face = carried_faces[k];
        carried[k].points = read_points(carried_sizes[k], carried_xyz);
    }

    return new on_unroll{unroll(
        faces,
        joined,
        carried,
        from_c(*settings)
    )};
} catch (...) {
    return nullptr;
}

ON_API void on_unroll_destroy(on_unroll* unrolled) {
    delete unrolled;
}

ON_API int on_unroll_counts(const on_unroll* unrolled, int* out5) {
    if (!unrolled || !out5)
        return ON_ERR_INPUT;

    const Unrolled& u = unrolled->result;
    std::fill(out5, out5 + 5, 0);
    out5[0] = static_cast<int>(u.parts.size());

    for (const UnrollPart& part : u.parts)
        for (const UnrollPolyline& line : part.lines) {
            out5[1]++;
            out5[2] += static_cast<int>(line.points.size());
        }

    out5[3] = static_cast<int>(u.faces.size());

    for (const std::vector<std::array<double, 2>>& item : u.carried)
        out5[4] += static_cast<int>(item.size());

    return 0;
}

ON_API int on_unroll_faces(const on_unroll* unrolled, on_unroll_face* out) {
    if (!unrolled || !out)
        return ON_ERR_INPUT;

    for (const UnrollFaceReport& r : unrolled->result.faces)
        *out++ = {r.state,
            r.part,
            r.size,
            r.area,
            r.total_curvature,
            r.ruling_bend,
            r.closure,
            r.length_error,
            r.area_error};

    return 0;
}

ON_API int on_unroll_parts(
    const on_unroll* unrolled,
    int* out_line_counts,
    int* out_kinds,
    int* out_faces,
    int* out_sizes,
    double* out_xy
) {
    if (!unrolled)
        return ON_ERR_INPUT;

    for (const UnrollPart& part : unrolled->result.parts) {
        if (out_line_counts)
            *out_line_counts++ = static_cast<int>(part.lines.size());

        for (const UnrollPolyline& line : part.lines) {
            if (out_kinds)
                *out_kinds++ = line.kind;

            if (out_faces)
                *out_faces++ = line.face;

            if (out_sizes)
                *out_sizes++ = static_cast<int>(line.points.size());

            if (out_xy)
                for (const Point2a& p : line.points) {
                    *out_xy++ = p[0];
                    *out_xy++ = p[1];
                }
        }
    }

    return 0;
}

/// Writes the carried points; returns their number.
static int carried_out(
    const std::vector<std::vector<Point2a>>& carried, int* out_sizes, double* out_xy
) {
    for (const std::vector<std::array<double, 2>>& item : carried) {
        if (out_sizes)
            *out_sizes++ = static_cast<int>(item.size());

        if (out_xy)
            for (const Point2a& p : item) {
                *out_xy++ = p[0];
                *out_xy++ = p[1];
            }
    }

    return 0;
}

ON_API int on_unroll_carried(const on_unroll* unrolled, int* out_sizes, double* out_xy) {
    if (unrolled)
        return carried_out(unrolled->result.carried, out_sizes, out_xy);

    return ON_ERR_INPUT;
}

ON_API int on_unroll_carried_all(const on_unroll* unrolled, int* out_sizes, double* out_xy) {
    if (unrolled)
        return carried_out(unrolled->result.carried_all, out_sizes, out_xy);

    return ON_ERR_INPUT;
}

ON_API int on_nest_cuts(
    on_nest* job,
    int* out_counts,
    on_cut_ring* out_rings,
    double* out_xyz
) {
    return guarded(job, [&] {
        if (!out_counts)
            throw std::invalid_argument("on_nest_cuts needs out_counts.");
        int stride;

        if (out_rings)
            stride = out_rings->struct_size;
        else
            stride = 0;

        if (out_rings && stride < static_cast<int>(sizeof(on_cut_ring)))
            throw std::invalid_argument("on_cut_ring.struct_size is not set.");
        out_counts[0] = out_counts[1] = 0;
        for (const NestJob::CutRing& ring : job->lines_to_cut()) {
            const int points = static_cast<int>(ring.points.size());
            if (out_rings) {
                const on_cut_ring entry{stride,
                    ring.part,
                    ring.copy,
                    ring.sheet,
                    ring.hole,
                    points};
                std::memcpy(
                    reinterpret_cast<char*>(out_rings) +
                        static_cast<size_t>(stride) * static_cast<size_t>(out_counts[0]),
                    &entry, sizeof entry
                );
            }
            if (out_xyz)
                for (const Point3& p : ring.points) {
                    *out_xyz++ = p.x;
                    *out_xyz++ = p.y;
                    *out_xyz++ = p.z;
                }
            out_counts[0]++;
            out_counts[1] += points;
        }
        return 0;
    });
}

ON_API int on_kerf_room(
    double kerf,
    double* spacing,
    double* margin,
    int max_out,
    char* out
) try {
    if (!(kerf >= 0) || std::isinf(kerf) || !spacing || !margin || std::isnan(*spacing) ||
        std::isnan(*margin))
        return ON_ERR_INPUT;

    double s = *spacing;
    double m = *margin;
    std::string text;
    kerf_room(
        kerf,
        s,
        m,
        text
    );
    const int size = static_cast<int>(text.size());

    if (size > max_out || (size > 0 && !out))
        return -size;

    std::copy(text.begin(), text.end(), out);
    *spacing = s;
    *margin = m;

    return size;
} catch (...) {
    return ON_ERR_SOLVE;
}

namespace {

/// Writes the report on the kerf.
void put_report(
    on_kerf_report& out,
    const KerfReport& r,
    double kerf,
    int lines,
    int points
) {
    out = {out.struct_size,
        0,
        r.tolerance,
        lines,
        points,
        2 * kerf,
        0,
        0,
        -1,
        -1,
        0,
        r.cores};

    for (const KerfGap& gap : r.gaps) {
        out.gaps += gap.tight(kerf);

        if (gap.width >= out.smallest_gap)
            continue;

        out.smallest_gap = gap.width;
        out.gap_x = gap.x;
        out.gap_y = gap.y;
        out.gap_a = gap.a;
        out.gap_b = gap.b;
    }
}

} // namespace

ON_API int on_kerf_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double kerf,
    int* out_states,
    int max_lines,
    int* out_sizes,
    int* out_sources,
    int* out_kinds,
    int max_points,
    double* out_xy,
    on_kerf_report* report
) try {
    if (count < 0 || (count > 0 && (!sizes || !xy)) || !report ||
        report->struct_size < static_cast<int>(sizeof(on_kerf_report)) || !(kerf >= 0) ||
        std::isinf(kerf))
        return ON_ERR_INPUT;

    KerfReport r;
    const std::vector<KerfPolyline> lines = kerf_polylines(
        count,
        sizes,
        xy,
        kinds,
        sheets,
        kerf,
        r
    );
    const int n = static_cast<int>(lines.size());
    int points = 0;

    for (const KerfPolyline& line : lines)
        points += static_cast<int>(line.xy.size() / 2);

    put_report(
        *report,
        r,
        kerf,
        n,
        points
    );

    if (n > max_lines || points > max_points)
        return -n;

    if (n > 0 && (!out_sizes || !out_sources || !out_kinds || !out_xy))
        return ON_ERR_INPUT;

    if (out_states)
        std::copy(r.states.begin(), r.states.end(), out_states);

    for (int k = 0; k < n; k++) {
        out_sizes[k] = static_cast<int>(lines[k].xy.size() / 2);
        out_sources[k] = lines[k].source;
        out_kinds[k] = static_cast<int>(lines[k].kind);
        out_xy = std::copy(lines[k].xy.begin(), lines[k].xy.end(), out_xy);
    }

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

struct on_check {
    CheckInput in;
    CheckResult result;
    std::string error;

    CheckPart& part(int i) {
        if (i < 0 || i >= static_cast<int>(in.parts.size()))
            throw std::invalid_argument("There is no part " + std::to_string(i) + ".");

        return in.parts[i];
    }

    /// Reads rings and refuses lines without points.
    static PartRings rings(int count, const int* sizes, const double* xy) {
        if (count < 0 || (count > 0 && (!sizes || !xy)))
            throw std::invalid_argument("Lines without points.");

        PartRings out;

        for (int k = 0; k < count; k++) {
            if (sizes[k] < 0)
                throw std::invalid_argument("A line has a negative number of points.");

            out.emplace_back(xy, xy + 2 * static_cast<size_t>(sizes[k]));
            xy += 2 * static_cast<size_t>(sizes[k]);
        }

        return out;
    }
};

/// Runs a call and turns its exceptions into error codes.
template <class F>
static int checked(on_check* check, F&& call) {
    if (!check)
        return ON_ERR_INPUT;

    try {
        return call();
    } catch (const std::invalid_argument& e) {
        check->error = e.what();
        return ON_ERR_INPUT;
    } catch (const std::exception& e) {
        check->error = e.what();
        return ON_ERR_SOLVE;
    }
}

ON_API on_check* on_check_create(double kerf, double tolerance, int first_number) try {
    if (first_number != 0 && first_number != 1)
        return nullptr;

    on_check* check = new on_check;
    check->in.kerf = kerf;
    check->in.tolerance = tolerance;
    check->in.first_number = first_number;

    return check;
} catch (...) {
    return nullptr;
}

ON_API void on_check_destroy(on_check* check) {
    delete check;
}

ON_API const char* on_check_error(on_check* check) {
    if (check)
        return check->error.c_str();

    return "";
}

ON_API int on_check_add_sheet(
    on_check* check,
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    double grain
) {
    return checked(check, [&] {
        CheckSheet sheet{on_check::rings(ring_count, ring_sizes, xy), grain};
        if (sheet.rings.empty() || sheet.rings[0].size() < 6 || !std::isfinite(grain))
            throw std::invalid_argument("A sheet needs an outline and a grain.");
        check->in.sheets.push_back(std::move(sheet));
        return static_cast<int>(check->in.sheets.size()) - 1;
    });
}

ON_API int on_check_add_part(
    on_check* check,
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    int copies
) {
    return checked(check, [&] {
        CheckPart part;
        part.rings = on_check::rings(ring_count, ring_sizes, xy);
        part.copies = copies;
        if (part.rings.empty() || copies < 0)
            throw std::invalid_argument("A part needs an outline and 0 copies or more.");
        check->in.parts.push_back(std::move(part));
        return static_cast<int>(check->in.parts.size()) - 1;
    });
}

ON_API int on_check_part_name(on_check* check, int part, const char* name) {
    return checked(check, [&] {
        if (name)
            check->part(part).name = name;
        else
            check->part(part).name = "";

        return 0;
    });
}

ON_API int on_check_part_grain(
    on_check* check,
    int part,
    double degrees,
    int one_way
) {
    return checked(check, [&] {
        if (std::isinf(degrees))
            throw std::invalid_argument("The grain is not a number of degrees.");
        check->part(part).grain = degrees;
        check->part(part).one_way = one_way != 0;
        return 0;
    });
}

ON_API int on_check_part_marks(
    on_check* check,
    int part,
    int count,
    const int* sizes,
    const double* xy
) {
    return checked(check, [&] {
        check->part(part).marks = on_check::rings(count, sizes, xy);
        return 0;
    });
}

ON_API int on_check_part_above(
    on_check* check,
    int part,
    const double* above_xy,
    double thickness
) {
    return checked(check, [&] {
        CheckPart& to = check->part(part);
        if (!above_xy || !(thickness > 0) || std::isinf(thickness))
            throw std::invalid_argument("Slanted edges need the upper face and the thickness.");
        to.below.clear();
        to.above.clear();
        for (const std::vector<double>& ring : to.rings) {
            to.below.emplace_back();
            to.above.emplace_back();
            for (size_t i = 0; i + 1 < ring.size(); i += 2, above_xy += 2) {
                to.below.back().push_back({ring[i], ring[i + 1]});
                to.above.back().push_back({above_xy[0], above_xy[1]});
            }
        }
        to.thickness = thickness;
        return 0;
    });
}

ON_API int on_check_part_faces(
    on_check* check,
    int part,
    int ring_count,
    const int* ring_sizes,
    const double* below_xy,
    const double* above_xy,
    double thickness
) {
    return checked(check, [&] {
        PartRings rings = on_check::rings(ring_count, ring_sizes, below_xy);
        if (rings.empty())
            throw std::invalid_argument("A part needs an outline.");
        check->part(part).rings = std::move(rings);
        const int code = on_check_part_above(
            check,
            part,
            above_xy,
            thickness
        );
        if (code < 0)
            throw std::invalid_argument(check->error);
        return code;
    });
}

ON_API int on_check_place(
    on_check* check,
    int part,
    int sheet,
    const on_placement* at
) {
    return checked(check, [&] {
        check->part(part);
        if (sheet < ON_CHECK_FIND || sheet >= static_cast<int>(check->in.sheets.size()))
            throw std::invalid_argument("There is no sheet " + std::to_string(sheet) + ".");
        if (!at && sheet != ON_CHECK_NO_SHEET)
            throw std::invalid_argument("A copy on a sheet needs its placement.");
        check->in.placed.push_back(
            {part, sheet,
                at ? *at
                   : on_placement{1,
                         0,
                         0,
                         1,
                         0,
                         0,
                         0}}
        );
        return 0;
    });
}

ON_API int on_check_lines(
    on_check* check,
    int count,
    const int* sizes,
    const double* xy
) {
    return checked(check, [&] {
        for (std::vector<double>& line : on_check::rings(count, sizes, xy))
            check->in.lines.push_back(std::move(line));
        return 0;
    });
}

ON_API int on_check_run(on_check* check) {
    return checked(check, [&] {
        check->result = CheckResult();
        check->result = check_cuts(check->in);
        return static_cast<int>(check->result.findings.size());
    });
}

ON_API int on_check_finding(on_check* check, int i, on_finding* out) {
    return checked(check, [&] {
        const int count = static_cast<int>(check->result.findings.size());
        if (out && i >= 0 && i < count) {
            if (out->struct_size < static_cast<int>(sizeof(on_finding)))
                throw std::invalid_argument("on_finding.struct_size is not set.");
            const Finding& f = check->result.findings[i];
            *out = {out->struct_size,
                f.kind,
                f.level,
                f.part,
                f.copy,
                f.other_part,
                f.other_copy,
                f.sheet,
                f.ring,
                f.edge,
                f.count,
                f.placed,
                f.x,
                f.y,
                f.amount,
                f.text.c_str()};
        }
        return count;
    });
}

ON_API const char* on_check_summary(on_check* check) {
    if (check)
        return check->result.summary.c_str();

    return "";
}

// ---- outlines out of files ----

struct on_polygons {
    std::vector<FilePolygon> polygons;
    std::string error;
};

ON_API on_polygons* on_polygons_read(const char* path, double tolerance) {
    on_polygons* out = new on_polygons;

    try {
        if (!path)
            throw std::invalid_argument("There is no path.");

        out->polygons = read_polygons(path, tolerance);
    } catch (const std::exception& e) {
        out->error = e.what();
    }

    return out;
}

ON_API void on_polygons_destroy(on_polygons* polygons) {
    delete polygons;
}

ON_API const char* on_polygons_error(const on_polygons* polygons) {
    if (polygons)
        return polygons->error.c_str();

    return "";
}

ON_API int on_polygons_counts(const on_polygons* polygons, int* out3) {
    if (!polygons || !out3)
        return ON_ERR_INPUT;

    size_t rings = 0;
    size_t points = 0;

    for (const FilePolygon& p : polygons->polygons) {
        rings += p.rings.size();

        for (const std::vector<on_core::Pt>& ring : p.rings)
            points += ring.size();
    }

    out3[0] = static_cast<int>(polygons->polygons.size());
    out3[1] = static_cast<int>(rings);
    out3[2] = static_cast<int>(points);

    return 0;
}

ON_API int on_polygons_get(
    const on_polygons* polygons,
    int* out_ring_counts,
    int* out_ring_sizes,
    double* out_xy
) {
    if (!polygons)
        return ON_ERR_INPUT;

    for (const FilePolygon& p : polygons->polygons) {
        if (out_ring_counts)
            *out_ring_counts++ = static_cast<int>(p.rings.size());

        for (const std::vector<on_core::Pt>& ring : p.rings) {
            if (out_ring_sizes)
                *out_ring_sizes++ = static_cast<int>(ring.size());

            if (!out_xy)
                continue;

            for (const Pt& q : ring) {
                *out_xy++ = q.x;
                *out_xy++ = q.y;
            }
        }
    }

    return 0;
}

ON_API const char* on_polygons_name(const on_polygons* polygons, int i) {
    const bool known = polygons && i >= 0 && i < static_cast<int>(polygons->polygons.size());

    if (known)
        return polygons->polygons[i].name.c_str();

    return "";
}
