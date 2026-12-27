#pragma once
#include <algorithm>

#include "../nest_constructive_cpp/include/nest_constructive.h"
#include "on_core_capi.h"

// What every solve has to decide around the engines: see "rules of a solve" in on_core_capi.h.
namespace on_core {

inline double sheet_distance(double spacing, double margin) {
    return (margin >= 0 ? margin : std::max(0.0, spacing)) - 0.5 * std::max(0.0, spacing);
}

// Bits 1 and 2: the order free places are filled in (TidyFill), bit 3: also on free sheets.
inline int tidy_fill(int input_order, bool free_sheets) {
    return input_order == 0 ? (free_sheets ? 14 : 6) : input_order == 1 ? 4 : 2;
}

inline on_nfp_settings exact_fit_settings(int rotations, int seed, bool use_holes, int input_order) {
    on_nfp_settings s{};
    s.struct_size = static_cast<int>(sizeof s);
    s.rotations = rotations % 4 == 0 ? 4 : rotations % 2 == 0 ? 2 : 1;       // 0 = any angle, so quarter turns too
    s.placement = 1;
    s.seed = seed;
    s.mutation = s.population = 10;
    s.generations = 20;
    s.attempts = s.all_rotations = s.exact_nfp = 1;
    s.use_holes = use_holes;
    s.input_order = input_order;
    s.tidy = 2;
    s.rotation_limit = 360;
    return s;
}

inline double exact_fit_seconds(double solver_seconds) { return std::max(120.0, 0.1 * solver_seconds); }

// Values of NcParams.flags, see nest_constructive.h.
enum : int { NC_AREA_FIRST = 512, NC_STRIP_X = 2048, NC_STRIP_Y = 4096, NC_LAYOUT_SEARCH = 8192, NC_ALIGNED = 16384, NC_ONE_SIDED = 32768, NC_LOOSE = 131072, NC_STRICT = 262144, NC_GO_ON = 524288 };

inline NcParams constructive_params(const on_constructive_settings& settings, double seconds, int seed, int threads,
                                    bool layout_search, int restarts) {
    NcParams p{};
    p.struct_size = static_cast<int>(sizeof p);
    p.beam_width = 8; p.branch_parts = 4; p.position_limit = 32;
    p.restarts = restarts > 0 ? restarts : 1000000;
    p.workers = std::max(1, threads);
    p.seed = std::max(0, seed);
    p.rotations = settings.rotations;
    p.flags = NC_ONE_SIDED | (layout_search ? NC_LAYOUT_SEARCH : 0) | (settings.extra_angles ? NC_ALIGNED : 0) |
              (settings.input_order == 1 ? NC_LOOSE : settings.input_order == 2 ? NC_STRICT : 0);
    p.time_limit = restarts > 0 ? 0.0 : std::max(1.0, seconds);
    return p;
}

inline void constructive_run_params(const on_constructive_batch& run, double left, NcParams& p) {
    if (p.time_limit > 0) p.time_limit = std::max(std::min(1.0, left), left / std::max(1, run.reserved));
    if (run.reserved > 1 && !(p.flags & (NC_LOOSE | NC_STRICT))) p.flags |= NC_AREA_FIRST;
    p.max_sheets = run.input.sheet_limit;
    p.scan_step = run.scan_step;
    p.scale = run.scale;
}

} // namespace on_core
