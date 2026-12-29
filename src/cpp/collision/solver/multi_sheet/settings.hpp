// What the search is started with: poses, moves, settings.
#pragma once
#include "../bin_driver.hpp"
#include "../environment.hpp"

namespace nest_physics {

/// A part of the layout to start from.
struct MsSeed {
    usize part_id = 0;
    int sheet = 0;
    RigidTransform dt;
};

/// The moves that lead out of a dead end.
enum MsMove {
    MS_SWAP_LARGE = 0,
    MS_RELOCATE = 1,
    MS_CLUSTER = 2,
    MS_CROSS_SWAP = 3,
    MS_EVACUATE = 4,
    MS_N_MOVES = 5
};

/// Name of a move, for the log.
inline const char* ms_move_name(int m) {
    static const char* n[MS_N_MOVES] = {"swap_large",
        "relocate",
        "cluster",
        "cross_swap",
        "evacuate"};

    if (m >= 0 && m < MS_N_MOVES)
        return n[m];

    return "?";
}

/// Settings of the search on a fixed number of sheets.
struct MsParams {
    usize strikes = 2;
    usize noimpr = 50;
    usize n_focus = 20;
    usize n_own = 15;
    usize n_other = 6;
    usize n_cd = 3;
    usize strong = 4;
    usize pool_cap = 12;
    usize slice = 200;
    unsigned threads = 1;
    f32 pool_std = 0.25f;
    int verbose = 0;
    int strategy = 1;  // 0 = insert at the sheet width, 1 = squeeze all columns from a wider start
    f32 step = 0.002f; // squeeze: base shrink step, fraction of the sheet width
    f32 step_cap = 0.02f;  // squeeze: largest step the adaptive rule grows to
    usize bisect = 4;      // squeeze: halvings of the base step after failed shrinks
    usize tries = 6;       // squeeze: relaxations (pool restarts + moves) per target width
    f32 widen = 0.03f;     // squeeze: widening step while no overlap-free start exists
    f32 widen_max = 0.35f; // squeeze: largest extra column width (also the gap between columns)

    /// Squeeze schedule: 0 = grow on success / halve on failure, 1 = coarse-to-fine with kicks.
    int sched = 0;
    f32 cut0 = 0.04f; // schedule 1: first cut, smallest cut, kick widening (of W)
    f32 cut_min = 0.002f;
    f32 kick = 0.08f;
    usize kick_every = 4; // schedule 1: a kick on every n-th failure, swaps per kick
    usize kick_swaps = 3;

    /// Seeded runs search on outlines drawn in by this many float steps of the strip.
    f32 inset = 1.5f;
};

/// The settings, with changes from the environment.
inline MsParams ms_params_from_env() {
    MsParams p;
    p.threads = (unsigned)env_above_zero("NP_MS_THREADS", 1);
    p.verbose = env_count("NP_MS_VERBOSE", p.verbose);
    p.strategy = env_flag("NP_MS_STRATEGY", p.strategy != 0) ? 1 : 0;
    p.sched = env_flag("NP_MS_SCHED", false) ? 1 : 0;

    return p;
}

} // namespace nest_physics
