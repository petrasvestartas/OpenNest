// A strip that is made shorter in several passes, each from the best layout so far.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <optional>
#include <utility>
#include <vector>

#include "part_setup.hpp"
#include "fits_sheet.hpp"

namespace nest_physics {

/// The layout of one strip with its numbers.
struct StripResult {
    StripSolution sol;
    StripInstance inst;
    f32 fixed_height = 0.0f;
    f32 width = 0.0f;
    f32 used_area = 0.0f;
    f32 density = 0.0f;
    bool fits = false; // achieved width fits within perp_limit (=> all parts fit one sheet)
};

// ---- E1: rank a strip layout by what the sheet-width CUT keeps (fit 1 with part priorities) ----

/// Fit 1 keeps the parts lying wholly inside [0, cut_w]. Rank: fewer MANDATORY parts lost first (a
/// layout missing a mandatory part is below every layout that has them all), then more kept AREA
/// (sum of Part::area), then the narrower strip. Only used when np_nest_prio is active; nothing
/// else calls it.
struct CutScore {
    int missing = 0;
    f32 kept_area = 0.0f;
    f32 width = 0.0f;
};

inline bool cut_better(const CutScore& a, const CutScore& b) {
    if (a.missing != b.missing)
        return a.missing < b.missing;

    if (a.kept_area != b.kept_area)
        return a.kept_area > b.kept_area;

    return a.width < b.width;
}

/// Value of a strip when it is cut at the width of the sheet.
inline CutScore cut_score(
    const LayoutSnapshot& ls,
    const StripInstance& inst,
    f32 width,
    f32 cut_w
) {
    CutScore s;
    s.width = width;
    std::vector<usize> kept(inst.parts.size(), 0);
    ls.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        if (pi.shape->bbox.x_max <= cut_w + 1e-3f) { // same keep test as greedy_fill's cut
            s.kept_area += inst.part(pi.part_id).area();
            if (pi.part_id < kept.size())
                kept[pi.part_id]++;
        }
    });

    for (usize id = 0; id < inst.parts.size(); ++id)
        if (inst.parts[id].first.priority > 0 && kept[id] < inst.parts[id].second)
            s.missing += (int)(inst.parts[id].second - kept[id]);

    return s;
}

/// Forwards every report unchanged and keeps a copy of the best-by-cut FEASIBLE layout seen (the
/// LBF start, every feasible exploration width, every compression success, the final). Watching the
/// reports lets run_strip pick a wider intermediate layout whose cut keeps every mandatory part,
/// without touching the exploration / compression themselves.
struct CutRankListener : SolutionListener {
    SolutionListener* fwd = nullptr;
    f32 cut_w = 0.0f;
    bool have = false;
    CutScore best_s;
    StripSolution best;

    /// Keeps the layout that is best after the cut.
    void report(ReportType rt, const StripSolution& sol, const StripInstance& inst) override {
        if (fwd)
            fwd->report(rt, sol, inst);

        if (rt != ReportType::ExplFeas && rt != ReportType::CmprFeas && rt != ReportType::Final)
            return;

        CutScore s = cut_score(
            sol.layout_snapshot,
            inst,
            sol.strip_width(),
            cut_w
        );

        if (!have || cut_better(s, best_s)) {
            best_s = s;
            best = sol;
            have = true;
        }
    }
};

/// What the exploration of one strip run aims at. The switches go back to their values at the end.
struct StripTarget {
    const f32 saved_target = g_expl_target;
    const f32 saved_coarse = g_coarse_above;
    const bool saved_stop = g_stop_at_fit;

    StripTarget(f32 target, bool stop_at_fit, f32 coarse_above) {
        g_expl_target = target;
        g_stop_at_fit = stop_at_fit;
        g_coarse_above = coarse_above;
    }

    ~StripTarget() {
        g_expl_target = saved_target;
        g_stop_at_fit = saved_stop;
        g_coarse_above = saved_coarse;
    }

    StripTarget(const StripTarget&) = delete;
    StripTarget& operator=(const StripTarget&) = delete;
};

/// A part that fits the height only exactly would have to TOUCH both edges of the strip, and the
/// collision engine counts touching as a collision: such a strip gets a hair more (4e-6 of its
/// height, 1/25 of bounds_tol).
inline f32 height_with_headroom(const std::vector<std::pair<Part, usize>>& parts, f32 height) {
    if (g_exact_fit)
        for (const std::pair<Part, usize>& item : parts)
            if (!fits_strip_height(item.first, height, 2e-6f * height) &&
                fits_strip_height(item.first, height))
                return height * (1.0f + 4e-6f);

    return height;
}

/// A strip with the parts at the given places.
inline StripSolution strip_from_placements(
    const StripInstance& inst, const std::vector<Placement>& placements, f32 width
) {
    StripProblem problem(inst);

    if (width <= 0.0f)
        width = problem.strip_width();

    problem.change_strip_width(width);

    for (const Placement& p : placements)
        problem.place_item(p);

    return problem.save();
}

/// The search settings of one pass over a strip.
inline SolverConfig strip_pass_config(double budget, unsigned attempts) {
    SolverConfig config = default_solver_config();
    config.expl_cfg.time_limit_secs = budget * 0.8;
    config.cmpr_cfg.time_limit_secs = budget * 0.2;
    config.expl_cfg.max_conseq_failed_attempts = std::nullopt; // the budget ends it

    if (g_expl_strikes)
        config.expl_cfg.separator_config.strike_limit = g_expl_strikes;

    if (g_expl_noimpr)
        config.expl_cfg.separator_config.iter_no_imprv_limit = g_expl_noimpr;

    config.expl_cfg.separator_config.n_workers = attempts;
    config.cmpr_cfg.separator_config.n_workers = attempts;

    return config;
}

inline void trace_strip_pass(
    int pass,
    int n_passes,
    f32 width,
    f32 best,
    f32 limit
) {
    std::cerr << "[TRACE] run_strip pass " << pass + 1 << "/" << n_passes << " -> width "
              << std::fixed << std::setprecision(3) << width << " (best " << best << ") limit "
              << std::setprecision(1) << limit << " round=" << (unsigned long long)g_iter_count
              << "\n";
}

/// The numbers of a finished strip.
inline StripResult strip_result(
    StripSolution&& sol,
    StripInstance&& inst,
    f32 fixed_height,
    f32 perp_limit
) {
    StripResult r;
    r.fixed_height = fixed_height;
    r.width = sol.strip_width();
    r.used_area = r.width * fixed_height;
    r.density = sol.density(inst);
    r.fits = r.width <= perp_limit;
    r.sol = std::move(sol);
    r.inst = std::move(inst);

    return r;
}

inline f32 area_of_all(const std::vector<std::pair<Part, usize>>& parts) {
    f32 area = 0.0f;

    for (const std::pair<Part, usize>& item : parts)
        area += item.first.area() * (f32)item.second;

    return area;
}

/// Packs the parts into a strip of the given height, as short as possible. Every pass goes on from
/// the best layout so far; the strip is short enough at `perp_limit`, the width of the sheet.
///   holes        keep-outs in the frame of the strip
///   rank_cut_w   > 0: the layout that keeps most when cut there, if better than the shortest one
///   warm         the first pass starts from these places on a strip of warm_width
///   stop_at_fit  ends with the first layout as short as perp_limit
///   all_passes   goes on when the layout fits: a shorter one leaves a larger rest
inline StripResult run_strip(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& collision_cfg,
    f32 fixed_height,
    f32 perp_limit,
    double budget,
    uint64_t seed,
    int n_passes = 1,
    const std::vector<Polygon>* holes = nullptr,
    SolutionListener* ext_listener = nullptr,
    f32 rank_cut_w = 0.0f,
    const std::vector<Placement>* warm = nullptr,
    f32 warm_width = 0.0f,
    bool stop_at_fit = false,
    bool all_passes = false
) {
    const f32 total_area = area_of_all(parts);
    const f32 full_width = total_area / fixed_height; // at a density of 100 %
    fixed_height = height_with_headroom(parts, fixed_height);
    Strip strip(
        fixed_height,
        collision_cfg,
        part_modify(),
        full_width
    );

    if (holes && !holes->empty())
        strip.set_holes(*holes);

    StripInstance inst(parts, strip);
    DummySolListener silent;
    SolutionListener* listener = &silent;

    if (ext_listener)
        listener = ext_listener;

    CutRankListener rank;
    rank.fwd = listener;
    rank.cut_w = rank_cut_w;

    if (rank_cut_w > 0.0f)
        listener = &rank;

    BasicTerminator by_time;
    IterationTerminator by_rounds;
    Terminator* terminator = &by_time;

    if (g_iter_mode)
        terminator = &by_rounds;

    std::optional<StripSolution> best;
    std::optional<StripSolution> start;

    if (warm && !warm->empty())
        start = strip_from_placements(inst, *warm, warm_width);

    const bool one_sheet = g_near_fit && may_fit_one_sheet(
                                             total_area,
                                             perp_limit,
                                             fixed_height,
                                             holes
                                         );
    f32 aim = 0.0f;
    f32 coarse_above = 0.0f;

    if (g_expl_target_on || stop_at_fit)
        aim = perp_limit;

    if (one_sheet)
        coarse_above = perp_limit;

    const StripTarget target(aim, stop_at_fit, coarse_above);
    n_passes = std::max(n_passes, 1);

    for (int pass = 0; pass < n_passes; ++pass) {
        unsigned attempts = STRIP_ATTEMPTS;

        if (one_sheet && (stop_at_fit || (best && best->strip_width() > perp_limit)))
            attempts = ONE_SHEET_ATTEMPTS;
        else if (rank_cut_w > 0.0f)
            attempts = ROUND_ATTEMPTS;

        const SolverConfig config =
            strip_pass_config(budget / (double)n_passes, resolve_n_workers(attempts));
        Rng rng(seed + (uint64_t)pass);
        StripSolution found = optimize(
            inst,
            rng,
            *listener,
            *terminator,
            config.expl_cfg,
            config.cmpr_cfg,
            start ? &*start : nullptr
        );
        const f32 width = found.strip_width();

        if (!best || width < best->strip_width()) {
            best = found;
            start = std::move(found);
        }

        if (g_expl_trace)
            trace_strip_pass(
                pass,
                n_passes,
                width,
                best->strip_width(),
                perp_limit
            );

        if (best->strip_width() <= perp_limit && !all_passes && !g_strip_full_budget)
            break;
    }

    if (rank_cut_w > 0.0f && rank.have &&
        cut_better(
            rank.best_s, cut_score(
                             best->layout_snapshot,
                             inst,
                             best->strip_width(),
                             rank_cut_w
                         )
        ))
        best = rank.best;

    return strip_result(
        std::move(*best),
        std::move(inst),
        fixed_height,
        perp_limit
    );
}

/// Continues a strip run whose layout is a little longer than the sheet, in passes of `per_pass`
/// rounds or seconds, each from the best layout so far. Ends when all parts are on the sheet, when
/// `budget` is used, on cancel, or when a pass brings less than a quarter of what is needed at this
/// pace.
inline StripResult push_onto_sheet(
    StripResult r,
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 sheet_w,
    f32 sheet_h,
    double budget,
    double per_pass,
    uint64_t seed,
    const std::vector<Polygon>* holes,
    SolutionListener* listener
) {
    while (budget > 0.0 && !r.fits && r.width <= NEAR_FIT_WIDTH * sheet_w && !g_cancel.load()) {
        const double now = std::min(per_pass, budget);
        std::vector<Placement> start;
        r.sol.layout_snapshot.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            start.push_back({pi.part_id, pi.d_transf});
        });
        StripResult next = run_strip(
            parts,
            engine,
            sheet_h,
            sheet_w,
            now,
            seed += 101,
            1,
            holes,
            listener,
            0.0f,
            &start,
            r.width,
            true
        );
        const f32 gain = r.width - next.width;
        const f32 missing = r.width - sheet_w;

        if (gain > 0.0f)
            r = std::move(next);

        if (gain * (f32)(budget / now) < 0.25f * missing)
            break;

        budget -= now;
    }

    return r;
}

} // namespace nest_physics
