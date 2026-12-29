// Reads the options of one solve: from NpParams and from the environment variables that
// src/cpp/collision/HOW_IT_WORKS.md lists.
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

#if defined(NP_TEST_SEAMS)
/// The errors that a test asks for.
inline void read_test_seams() {
    g_test_poke = env_between(
        "NP_TEST_POKE",
        -F32_MAX,
        F32_MAX,
        0.0f
    );
    g_test_shift = env_between(
        "NP_TEST_SHIFT",
        -F32_MAX,
        F32_MAX,
        0.0f
    );
}
#endif

/// What the solve before may have left behind: counters, a stop, a time limit.
inline void reset_counters() {
    g_prio_retries.store(0, std::memory_order_relaxed);
    g_prio_runs.store(0, std::memory_order_relaxed);
    g_q_demoted.store(0, std::memory_order_relaxed);
    g_iter_count = 0;
    g_iter_pub.store(0, std::memory_order_relaxed);
    g_cancel.store(false);
    g_time_limit_at.store(0.0);
}

/// Sets g_options from the parameters and the environment, before the first part is built.
inline void read_options(const NestInput& in) {
    const NpParams& params = *in.params;
    Options options;
    options.outline_deviation = outline_deviation_cap(in);
    options.angles = (usize)std::max(1, params.num_rotations);
    options.count_rounds = params.iter_mode != 0;
    const char* loss = std::getenv("NP_PAIR_LOSS"); // area (default) or depth
    options.loss_by_area = !loss || loss[0] != 'd';
    options.all_passes = env_flag("NP_ALL_PASSES", true);
    options.compact = params.final_compact != 0;
    options.compact_all_ways = params.final_compact >= 2;
    options.drop_invalid = env_flag("NP_DROP_INVALID", true);
    options.trace_search = env_flag("NP_EXPL_VERBOSE", false);
    g_options = options;
#if defined(NP_TEST_SEAMS)
    read_test_seams();
#endif
    reset_counters();
}

} // namespace nest_physics
