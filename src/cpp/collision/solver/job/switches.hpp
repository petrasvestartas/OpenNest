// Switches of one solve: NpParams and the NP_ environment variables, read at its start into the
// globals of the solver. src/cpp/collision/HOW_IT_WORKS.md lists the variables. NP_LEGACY=1 goes
// back to the engine before 2026-10, bit for bit; the variable of a switch turns that one on or
// off.
#pragma once
#include "../contact_skin.hpp"
#include "../driver.hpp"
#include "../environment.hpp"
#include "../passes/test_seams.hpp"
#include "../passes/verdict.hpp"
#include "nest_input.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace nest_physics {

/// The largest distance a simplified outline may have from the given one: 1e-4 x the diagonal of
/// the first sheet, 0.63 mm on 6 x 2 m, 0.14 mm on 1 x 1 m. Relative, so it means the same in
/// millimetres and in metres.
inline float outline_deviation_cap(const NestInput& in) {
    if (in.sheet_count <= 0 || !in.sheet_sizes || !in.sheet_xy || in.sheet_sizes[0] <= 0)
        return 0.0f;

    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;

    for (int k = 0; k < in.sheet_sizes[0]; ++k) {
        x0 = std::min(x0, in.sheet_xy[2 * k]);
        x1 = std::max(x1, in.sheet_xy[2 * k]);
        y0 = std::min(y0, in.sheet_xy[2 * k + 1]);
        y1 = std::max(y1, in.sheet_xy[2 * k + 1]);
    }

    const double diagonal = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));

    if (std::isfinite(diagonal) && diagonal > 0.0)
        return (float)(1e-4 * diagonal);

    return 0.0f;
}

/// How outlines are simplified and which angles a part is given. Read before the first part is
/// built.
inline void read_outline_switches(const NestInput& in, bool legacy) {
    g_geom_fixes = env_flag("NP_GEOM_FIXES", !legacy);
    g_robust_contain = env_flag("NP_ROBUST_CONTAIN", !legacy);
    g_simpl_bbox =
        env_flag("NP_SIMPL_BBOX", !legacy); // no vertex outside the box of the given outline
    g_simpl_sym = env_flag(
        "NP_SIMPL_SYM", !legacy
    ); // the cap holds in both directions: no deeper notch is closed

    if (legacy)
        g_simpl_maxdev = 0.0f;
    else
        g_simpl_maxdev = outline_deviation_cap(in);

    if (const char* e = std::getenv("NP_SIMPL_MAXDEV")) { // model units
        const float v = (float)std::atof(e);

        if (v > 0.0f)
            g_simpl_maxdev = v;
        else
            g_simpl_maxdev = 0.0f;
    }

    g_smart_rot = env_flag("NP_SMART_ROT", !legacy);
    g_smart_rot_p = env_between(
        "NP_SMART_ROT_P",
        0.0f,
        1.0f,
        0.5f
    );
}

/// Switches of the search.
inline void read_search_switches(bool legacy) {
    g_exact_fit = env_flag("NP_EXACT_FIT", !legacy);
    g_near_fit = env_flag("NP_NEAR_FIT", !legacy);
    g_min_width_stop =
        env_above_zero("NP_MIN_WIDTH_STOP", 0); // 1, 2: the least possible width ends the phases
    const char* loss = std::getenv("NP_PAIR_LOSS"); // area (default) or depth

    if (loss)
        g_area_loss = loss[0] != 'd';
    else
        g_area_loss = !legacy;

    g_loss_guard =
        env_flag("NP_LOSS_GUARD", !legacy); // caps the weights of pairs, as sparrow #190 does
    g_gls_weight_cap = env_between(
        "NP_LOSS_GUARD_CAP",
        1.0f,
        INFINITY,
        1e10f
    );
    g_time_budget_total = env_flag("NP_TIME_BUDGET_TOTAL", !legacy);
    g_all_passes = env_flag("NP_ALL_PASSES", !legacy);
    g_strip_full_budget = env_flag("NP_STRIP_FULL_BUDGET", false);
    g_expl_bisect = env_flag(
        "NP_BISECT", false
    ); // no gain measured: the arrangement is the limit, not the width step
    g_expl_strikes =
        (usize)env_count("NP_EXPL_STRIKES", legacy ? 0 : 2); // 0 = 3 strikes of 200 rounds
    g_expl_noimpr = (usize)env_count("NP_EXPL_NOIMPR", legacy ? 0 : 50);
    g_expl_target_on = env_flag("NP_EXPL_TARGET", false);
    g_expl_trace = env_flag("NP_EXPL_VERBOSE", false); // prints only
}

/// Switches of the steps after the search.
inline void read_pass_switches(const NpParams& params, bool legacy) {
    g_post_fixes = env_flag("NP_POST_FIXES", !legacy);
    g_final_compact = env_flag("NP_COMPACT", params.final_compact != 0);
    g_compact_multidir = env_flag("NP_COMPACT_MULTIDIR", params.final_compact >= 2);
    g_compact_hole_guard = env_flag("NP_COMPACT_HOLE_GUARD", true);
    g_fill_gaps = env_flag("NP_FILL_GAPS", true);
    g_drop_invalid = env_flag("NP_DROP_INVALID", true);
#if defined(NP_TEST_SEAMS)
    const char *poke = std::getenv("NP_TEST_POKE"), *shift = std::getenv("NP_TEST_SHIFT");

    if (poke)
        g_test_poke = (f32)std::atof(poke);
    else
        g_test_poke = 0.0f;

    if (shift)
        g_test_shift = (f32)std::atof(shift);
    else
        g_test_shift = 0.0f;

#endif
}

/// Retries of the priority search (prio_fill_one): the budget of each as a share of the plain run,
/// and how many.
inline void read_priority_switches() {
    g_prio_retry_frac = 1.0;

    if (const char* e = std::getenv("NP_PRIO_RETRY_BUDGET")) {
        const double v = std::atof(e);

        if (v > 0.0)
            g_prio_retry_frac = v;
    }

    const char* e = std::getenv("NP_PRIO_MAX_RETRIES");

    if (e && std::atoi(e) >= 0)
        g_prio_max_retries = std::atoi(e);
    else
        g_prio_max_retries = 6;
}

/// What the solve before may have left behind: counters, a stop, a time limit.
inline void reset_counters() {
    g_gls_overflows.store(0, std::memory_order_relaxed);
    g_gls_nan_hazards.store(0, std::memory_order_relaxed);
    g_prio_retries.store(0, std::memory_order_relaxed);
    g_prio_runs.store(0, std::memory_order_relaxed);
    g_q_demoted.store(0, std::memory_order_relaxed);
    g_iter_count = 0;
    g_iter_pub.store(0, std::memory_order_relaxed);
    g_cancel.store(false);
    g_time_limit_at.store(0.0);
}

/// Reads all switches, from the parameters and the environment.
inline void read_switches(const NestInput& in) {
    const NpParams& params = *in.params;
    const bool legacy = env_flag("NP_LEGACY", false);
    ROT_N_SAMPLES = (usize)(params.num_rotations < 1 ? 1 : params.num_rotations);
    g_iter_mode = params.iter_mode != 0;
    read_outline_switches(in, legacy);
    read_search_switches(legacy);
    read_pass_switches(params, legacy);
    read_priority_switches();
    reset_counters();
}

} // namespace nest_physics
