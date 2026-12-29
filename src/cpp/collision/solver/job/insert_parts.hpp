// np_nest_warm_one: parts are added to a sheet on which others lie already.
#pragma once
#include "enlarged_job.hpp"

namespace nest_physics {

/// The caller gets the poses it gave, and the new parts have no sheet. Overlaps are not known (-1):
/// nothing may take the counts of a rejected attempt for those of this layout.
inline void return_start(const NestInput& in, const NestOutput& out) {
    const WarmSeed& start = *in.warm;
    const bool given = start.present && start.tx && start.ty && start.angle;
    int count = 0;

    for (int i = 0; i < in.part_count; ++i) {
        const bool present = given && start.present[i] == 1;

        if (out.tx)
            out.tx[i] = present ? start.tx[i] : 0;

        if (out.ty)
            out.ty[i] = present ? start.ty[i] : 0;

        if (out.angle)
            out.angle[i] = present ? start.angle[i] : 0;

        if (out.sheet)
            out.sheet[i] = present ? 0 : -1;

        count += present;
    }

    if (out.sheets_used)
        *out.sheets_used = count ? 1 : 0;

    g_q_overlap_pairs.store(-1);
    g_q_out_of_bounds.store(-1);
    g_q_unplaced.store(in.part_count - count);
    g_q_demoted.store(0);
    g_q_cancelled.store(g_cancel.load() ? 1 : 0);
}

/// Is the angle one of the steps the part may have?
inline bool angle_allowed(const NestInput& in, int i) {
    const int steps = rotations_of(in, i);
    return steps == 0 ||
           std::fabs(std::remainder(in.warm->angle[i], 6.2831853071795864769 / steps)) <= 1e-5;
}

/// True when the input allows to add parts to a layout.
inline bool can_insert(const NestInput& in, const NestOutput& out) {
    const WarmSeed& start = *in.warm;

    if (in.part_count <= 0 || in.sheet_count != 1 || !in.params || in.params->part_holes_mode > 1)
        return false;

    if (!start.present || !start.tx || !start.ty || !start.angle)
        return false;

    if (!in.part_sizes || !in.part_xy || !in.sheet_sizes || !in.sheet_xy)
        return false;

    if (!out.tx || !out.ty || !out.angle || !out.sheet)
        return false;

    for (int i = 0; i < in.part_count; ++i) {
        if ((start.present[i] != 0 && start.present[i] != 1) || in.part_sizes[i] < 3)
            return false;

        if (!start.present[i])
            continue;

        if (!std::isfinite(start.angle[i]) || !std::isfinite(start.tx[i]) ||
            !std::isfinite(start.ty[i]))
            return false;

        if (!angle_allowed(in, i))
            return false;
    }

    return true;
}

inline bool has_budget(const NpParams& params) {
    if (params.iter_mode)
        return params.iter_budget > 0;

    return params.time_budget_secs > 0;
}

/// 0 only when every part lies on the sheet without an overlap. Else the start comes back.
inline int insert_parts(NestInput in, const NestOutput& out) {
    int result = NEST_BAD_INPUT;

    if (can_insert(in, out)) {
        result = NEST_FAILED;

        if (has_budget(*in.params)) {
            NpParams params = *in.params;
            params.fit_mode = 1;
            params.n_starts = 1;
            in.params = &params;
            result = nest(in, out);
            const bool clean = g_q_overlap_pairs.load() == 0 && g_q_out_of_bounds.load() == 0;
            const bool all = std::all_of(out.sheet, out.sheet + in.part_count, [](int sheet) {
                return sheet == 0;
            });

            if (result == NEST_OK && clean && all)
                return NEST_OK;
        }
    }

    return_start(in, out);

    if (result == NEST_BAD_INPUT)
        return NEST_BAD_INPUT;

    return NEST_FAILED;
}

} // namespace nest_physics
