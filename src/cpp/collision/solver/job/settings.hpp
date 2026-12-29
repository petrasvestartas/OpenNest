// The choices of one solve that are no global switch of the solver: fit, budget, starts, workers.
#pragma once
#include "switches.hpp"

namespace nest_physics {

/// The settings of one solve.
struct SolveSettings {
    double started; // now_seconds() at the start of the solve
    int fit;        // NpParams.fit_mode

    /// So few rounds that a quick look is wanted: fewer workers and circles, under a second.
    bool preview;
    bool by_priority; // fit 1: the mandatory parts first, then the most area
    bool fill_holes;  // parts may lie in the holes of others
    int max_sheets;   // fit 1: one, what does not fit stays without a sheet
    int starts;
    uint64_t seed;
    ShapeModifyConfig outlines; // how the outlines are simplified
    CollisionConfig engine;
};

/// The outlines of a search that starts from a layout stay as given. A simplified outline may stand
/// up to g_simpl_maxdev proud of the given one, and a layout packed to the clearance has no room
/// for that: its parts would start inside each other. (A tiny NP_SIMPL_MAXDEV leads to the same
/// outlines, through a slow loop for every part.) NP_MS_EXACT=0 simplifies them all the same.
inline ShapeModifyConfig outline_settings(const NestInput& in) {
    ShapeModifyConfig outlines = part_modify();

    if (in.params->simplify_tolerance > 0.0)
        outlines.simplify_tolerance = (f32)in.params->simplify_tolerance;

    if (in.multi && in.multi->sheet && env_flag("NP_MS_EXACT", true)) {
        outlines.simplify_tolerance.reset();
        outlines.narrow_concavity_cutoff.reset();
    }

    return outlines;
}

/// Settings of the quadtree.
inline CollisionConfig engine_settings() {
    CollisionConfig engine;
    engine.quadtree_depth = 4;
    engine.cd_threshold = 16; // sparrow #156 takes 64
    const int threshold = env_above_zero("NP_CD_THRESHOLD", 0);

    if (threshold >= 1 && threshold <= 255)
        engine.cd_threshold = (uint8_t)threshold;

    engine.part_surrogate_config = surrogate_config();

    return engine;
}

/// Reads the parameters and the switches of the environment.
inline SolveSettings read_settings(const NestInput& in) {
    const NpParams& params = *in.params;
    SolveSettings s;
    s.started = now_seconds();
    read_switches(in);
    const char* fit = std::getenv("NP_FIT_MODE");

    if (fit)
        s.fit = std::atoi(fit);
    else
        s.fit = params.fit_mode;

    s.preview = g_iter_mode && params.iter_budget > 0 && params.iter_budget < 500;
    s.by_priority = s.fit == 1 && (in.part_priority != nullptr || env_flag("NP_PRIO_AREA", false));
    const bool part_holes = in.part_hole_counts && in.part_hole_sizes && in.part_hole_xy;
    s.fill_holes = params.part_holes_mode >= 1 && part_holes;
    g_holes_first = env_flag("NP_HOLES_FIRST", params.part_holes_mode >= 2) && part_holes;

    if (s.fit == 1)
        s.max_sheets = 1;
    else if (params.max_sheets > 0)
        s.max_sheets = params.max_sheets;
    else
        s.max_sheets = 6;

    if (in.warm || in.multi || params.n_starts <= 0)
        s.starts = 1;
    else
        s.starts = params.n_starts;

    s.seed = (uint64_t)(params.seed >= 0 ? params.seed : 0);

    // 0 = all cores. The copies of the layout for every worker are most of the time of a round.
    if (s.preview)
        g_n_workers = 4u;
    else
        g_n_workers = 0u;

    if (in.warm)
        g_n_workers = (unsigned)env_above_zero("NP_WARM_WORKERS", (int)g_n_workers);

    // Circles inside a part. 0 = 48; about 16 make a round 2.7 times faster and the layouts no
    // worse.
    g_pole_max =
        (unsigned)env_above_zero("NP_POLES", s.preview ? 12 : std::max(0, params.pole_max));
    s.outlines = outline_settings(in);
    s.engine = engine_settings();

    return s;
}

} // namespace nest_physics
