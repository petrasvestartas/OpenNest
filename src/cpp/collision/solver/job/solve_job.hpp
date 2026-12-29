// One solve from the arrays of the caller to the arrays it gets back.
#pragma once
#include <iostream>
#include "finish.hpp"
#include "live_preview.hpp"
#include "prepare_parts.hpp"
#include "prepare_sheets.hpp"
#include "search.hpp"
#include "search_list.hpp"
#include "settings.hpp"

namespace nest_physics {

inline constexpr int NEST_OK = 0, NEST_FAILED = 1, NEST_BAD_INPUT = 2;

/// Until the solve says otherwise no part has a sheet, and every mandatory one is missing.
inline void clear_result(const NestInput& in, const NestOutput& out) {
    clear_poses(in.part_count, out);
    const int mandatory = count_mandatory(in);
    g_p_mandatory.store(mandatory, std::memory_order_relaxed);
    g_p_missing.store(mandatory, std::memory_order_relaxed);
    g_p_placed_area.store(0.0, std::memory_order_relaxed);
    g_p_offered_area.store(0.0, std::memory_order_relaxed);
}

/// The rounds or seconds of the search. A time limit of the caller holds for the passes too: the
/// search gets 90 % of it, less what the preparation took.
inline double share_budget(const NpParams& params, double started) {
    g_post_deadline = 0.0;

    if (g_iter_mode)
        return (double)params.iter_budget;

    const double seconds = params.time_budget_secs;

    if (!g_time_budget_total || seconds <= 0.0)
        return seconds;

    g_post_deadline = started + seconds;

    return std::max(0.9 * seconds - (now_seconds() - started), 0.05 * seconds);
}

/// NP_LOSS_TRACE=1, prints only.
inline void say_weight_overflows() {
    std::cerr << "[np] gls weight updates ending at +inf: "
              << g_gls_overflows.load(std::memory_order_relaxed)
              << ", of them with zero loss (NaN without the guard): "
              << g_gls_nan_hazards.load(std::memory_order_relaxed)
              << " (NP_LOSS_GUARD=" << (g_loss_guard ? 1 : 0) << ")\n";
}

/// The whole solve: prepare, search, finish, write.
inline int solve_steps(const NestInput& in, const NestOutput& out) {
    clear_result(in, out);

    if (!in.params || in.part_count <= 0 || in.sheet_count <= 0)
        return NEST_OK;

    const SolveSettings settings = read_settings(in);
    PreparedParts prepared = prepare_parts(in, settings);

    if (prepared.parts.empty())
        return NEST_OK;

    if (env_flag("NP_SIMPL_REPORT", false))
        report_outlines(prepared);

    const LivePreview preview(prepared);
    const SheetSet sheets = prepare_sheets(in);
    restrict_large_parts(prepared, sheets);
    const double budget = share_budget(*in.params, settings.started);

    const SearchList list = list_for_search(in, prepared, sheets);

    // np_nest_warm_one is for jobs of which every part takes part in the search
    if (in.warm && (list.parts.size() != (usize)in.part_count || g_holes_first))
        return NEST_BAD_INPUT;

    Sheets layout = Search(
        in,
        settings,
        prepared,
        sheets,
        list,
        budget
    )
                        .best_layout();

    seat_riders(layout, list.riders, prepared);
    run_passes(
        layout,
        in,
        settings,
        prepared,
        sheets
    );
    publish_quality(
        layout,
        in,
        prepared,
        sheets
    );
    publish_priority(
        layout,
        in,
        settings,
        prepared,
        sheets
    );
    write_result(layout, prepared, out);

    if (env_flag("NP_LOSS_TRACE", false))
        say_weight_overflows();

    return NEST_OK;
}

/// No exception leaves it: they would end the program of the caller.
inline int solve_job(const NestInput& in, const NestOutput& out) {
    int result = NEST_FAILED;

    try {
        result = solve_steps(in, out);
    } catch (...) {
    }

    g_keepouts.clear();

    return result;
}

} // namespace nest_physics
