// What the search is started with: poses, moves, settings.
#pragma once
#include <algorithm>
#include <cstdlib>

#include "../bin_driver.hpp"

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
    unsigned moves = (1u << MS_N_MOVES) - 1u;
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

    /// squeeze: probability of emptying and re-packing two sheets after a failed cut (0 = off).
    f32 repack = 0.0f;
    /// squeeze: probability of a load move between sheets after a failed cut (0 = off).
    f32 load = 0.0f;

    /// Seeded runs search on outlines drawn in by this many float steps of the strip (0 = off).
    f32 inset = 1.5f;
    f32 areaw = 0.0f; // > 0: area-aware separation (see MsChain::area_bias); 0 = off
    f32 big = 1e9f; // parts above this share of a sheet change sheet only through a swap move (off)
};

inline usize ms_env_usize(const char* name, usize dflt) {
    if (const char* e = std::getenv(name)) {
        long v = std::atol(e);

        if (v > 0)
            return (usize)v;
    }

    return dflt;
}

/// The settings, with changes from the environment.
inline MsParams ms_params_from_env() {
    MsParams p;
    p.strikes = ms_env_usize("NP_MS_STRIKES", p.strikes);
    p.noimpr = ms_env_usize("NP_MS_NOIMPR", p.noimpr);
    p.n_focus = ms_env_usize("NP_MS_FOCUS", p.n_focus);
    p.n_own = ms_env_usize("NP_MS_OWN", p.n_own);
    p.n_other = ms_env_usize("NP_MS_OTHER", p.n_other);
    p.strong = ms_env_usize("NP_MS_STRONG", p.strong);
    p.pool_cap = ms_env_usize("NP_MS_POOL", p.pool_cap);
    p.slice = ms_env_usize("NP_MS_SLICE", p.slice);
    p.threads = (unsigned)ms_env_usize("NP_MS_THREADS", p.threads);

    if (const char* e = std::getenv("NP_MS_MOVES")) {
        long v = std::atol(e);

        if (v > 0)
            p.moves = (unsigned)v & ((1u << MS_N_MOVES) - 1u);
    }

    if (p.moves == 0)
        p.moves = 1u;

    if (const char* e = std::getenv("NP_MS_VERBOSE"))
        p.verbose = std::atoi(e);

    if (const char* e = std::getenv("NP_MS_STRATEGY"))
        p.strategy = std::atoi(e) != 0 ? 1 : 0;

    p.step = bin_env_f32("NP_MS_STEP", p.step);
    p.step_cap = std::max(p.step, bin_env_f32("NP_MS_STEP_CAP", p.step_cap));
    p.bisect = ms_env_usize("NP_MS_BISECT", p.bisect);
    p.tries = ms_env_usize("NP_MS_TRIES", p.tries);
    p.widen = bin_env_f32("NP_MS_WIDEN", p.widen);
    p.widen_max = std::max(p.widen, bin_env_f32("NP_MS_WIDEN_MAX", p.widen_max));
    p.big = bin_env_f32("NP_MS_BIG", p.big);
    p.areaw = bin_env_f32("NP_MS_AREAW", p.areaw);
    p.inset = bin_env_f32("NP_MS_INSET", p.inset);
    p.load = bin_env_f32("NP_MS_LOAD", p.load);
    p.repack = bin_env_f32("NP_MS_REPACK", p.repack);

    if (const char* e = std::getenv("NP_MS_SCHED"))
        p.sched = std::atoi(e) != 0 ? 1 : 0;

    p.cut0 = bin_env_f32("NP_MS_CUT0", p.cut0);
    p.cut_min = std::min(p.cut0, bin_env_f32("NP_MS_CUT_MIN", p.cut_min));
    p.kick = bin_env_f32("NP_MS_KICK", p.kick);
    p.kick_every = ms_env_usize("NP_MS_KICK_EVERY", p.kick_every);
    p.kick_swaps = ms_env_usize("NP_MS_KICK_SWAPS", p.kick_swaps);

    return p;
}

} // namespace nest_physics
