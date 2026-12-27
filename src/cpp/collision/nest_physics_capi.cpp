// The exported functions; nest_physics_capi.h describes them. Each hands its arrays on to
// solver/job/.
#include "solver/job/enlarged_job.hpp"
#include "solver/job/insert_parts.hpp"
#include "solver/job/search_legs.hpp"
#include "nest_physics_capi.h"
#include <atomic>
#include <cmath>
#include <vector>

using namespace nest_physics;

extern "C" NP_EXPORT int np_nest(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations,
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    const NpParams* params,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
) {
    return nest(
        {part_count,
            part_vertex_counts,
            part_xy,
            part_rotations,
            nullptr,
            sheet_count,
            sheet_outer_vertex_counts,
            sheet_outer_xy,
            sheet_hole_counts,
            hole_vertex_counts,
            hole_xy,
            part_hole_counts,
            part_hole_vertex_counts,
            part_hole_xy,
            params},
        {out_tx,
            out_ty,
            out_angle,
            out_sheet_id,
            out_n_sheets}
    );
}

extern "C" NP_EXPORT int np_nest_prio(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations,
    const int* part_priority,
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    const NpParams* params,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
) {
    return nest(
        {part_count,
            part_vertex_counts,
            part_xy,
            part_rotations,
            part_priority,
            sheet_count,
            sheet_outer_vertex_counts,
            sheet_outer_xy,
            sheet_hole_counts,
            hole_vertex_counts,
            hole_xy,
            part_hole_counts,
            part_hole_vertex_counts,
            part_hole_xy,
            params},
        {out_tx,
            out_ty,
            out_angle,
            out_sheet_id,
            out_n_sheets}
    );
}

extern "C" NP_EXPORT int np_last_prio(
    int* out_mandatory,
    int* out_mandatory_missing,
    double* out_placed_area,
    double* out_offered_area,
    int* out_retries
) {
    int m = g_p_mandatory.load(std::memory_order_relaxed);
    int miss = g_p_missing.load(std::memory_order_relaxed);

    if (out_mandatory)
        *out_mandatory = m;

    if (out_mandatory_missing)
        *out_mandatory_missing = miss;

    const double times = g_unit_times.load(std::memory_order_relaxed); // areas of the job as given

    if (out_placed_area)
        *out_placed_area = g_p_placed_area.load(std::memory_order_relaxed) / (times * times);

    if (out_offered_area)
        *out_offered_area = g_p_offered_area.load(std::memory_order_relaxed) / (times * times);

    if (out_retries)
        *out_retries = g_prio_retries.load(std::memory_order_relaxed);

    return miss;
}

extern "C" NP_EXPORT int np_last_quality(
    int* out_overlap_pairs,
    int* out_out_of_bounds,
    int* out_unplaced,
    int* out_cancelled,
    int* out_demoted
) {
    int ovl = g_q_overlap_pairs.load(std::memory_order_relaxed);
    int oob = g_q_out_of_bounds.load(std::memory_order_relaxed);
    int unp = g_q_unplaced.load(std::memory_order_relaxed);
    int can = g_q_cancelled.load(std::memory_order_relaxed);
    int dem = g_q_demoted.load(std::memory_order_relaxed);

    if (out_overlap_pairs)
        *out_overlap_pairs = ovl;

    if (out_out_of_bounds)
        *out_out_of_bounds = oob;

    if (out_unplaced)
        *out_unplaced = unp;

    if (out_cancelled)
        *out_cancelled = can;

    if (out_demoted)
        *out_demoted = dem;

    if (ovl == 0 && oob == 0 && unp == 0 && can == 0)
        return 1;

    return 0;
}

extern "C" NP_EXPORT void np_cancel() {
    g_cancel.store(true);
}

extern "C" NP_EXPORT void np_cancel_reset() {
    g_cancel.store(false);
}

extern "C" NP_EXPORT long long np_progress() {
    return (long long)g_iter_pub.load(std::memory_order_relaxed);
}

extern "C" NP_EXPORT int np_poll_layout(
    int part_count,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
) {
    return poll_layout(
        part_count, {out_tx,
                        out_ty,
                        out_angle,
                        out_sheet_id,
                        out_n_sheets}
    );
}

extern "C" NP_EXPORT int np_nest_warm_one(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations,
    const int* warm_present,
    const double* warm_tx,
    const double* warm_ty,
    const double* warm_angle,
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    const NpParams* params,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
) {
    const WarmSeed start{warm_present,
        warm_tx,
        warm_ty,
        warm_angle};
    return insert_parts(
        {part_count,
            part_vertex_counts,
            part_xy,
            part_rotations,
            nullptr,
            sheet_count,
            sheet_outer_vertex_counts,
            sheet_outer_xy,
            sheet_hole_counts,
            hole_vertex_counts,
            hole_xy,
            part_hole_counts,
            part_hole_vertex_counts,
            part_hole_xy,
            params,
            &start},
        {out_tx,
            out_ty,
            out_angle,
            out_sheet_id,
            out_n_sheets}
    );
}

extern "C" NP_EXPORT int np_nest_multi(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations,
    const int* warm_sheet,
    const double* warm_tx,
    const double* warm_ty,
    const double* warm_angle,
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    const NpParams* params,
    int flags,
    int legs,
    const char* checkpoint_path,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets,
    double* state_tx,
    double* state_ty,
    double* state_angle,
    int* state_sheet
) try {
    const MultiSeed start{warm_sheet,
        warm_tx,
        warm_ty,
        warm_angle,
        flags,
        false};
    return search_in_legs(
        {part_count,
            part_vertex_counts,
            part_xy,
            part_rotations,
            nullptr,
            sheet_count,
            sheet_outer_vertex_counts,
            sheet_outer_xy,
            sheet_hole_counts,
            hole_vertex_counts,
            hole_xy,
            part_hole_counts,
            part_hole_vertex_counts,
            part_hole_xy,
            params,
            nullptr,
            &start},
        {flags, std::max(legs, 1), checkpoint_path},
        {out_tx,
            out_ty,
            out_angle,
            out_sheet_id,
            out_n_sheets},
        {state_tx,
            state_ty,
            state_angle,
            state_sheet,
            nullptr}
    );
} catch (...) {
    // nest() catches what happens in a search; this is for the lists and the file around it.
    if (out_sheet_id)
        for (int i = 0; i < part_count; ++i)
            out_sheet_id[i] = -1;

    if (out_n_sheets)
        *out_n_sheets = 0;

    return 1;
}
