// Parts packed on one sheet, and the test whether a group fits it.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "layout.hpp"

namespace nest_physics {

/// A shape for the exact test and, where the parts were enlarged, its drawn size.
struct GfTested {
    Polygon shape;
    std::optional<Polygon> drawn;

    GfTested(const GfEnv& env, Polygon polygon) : shape(std::move(polygon)) {
        if (env.shrink)
            drawn = env.shrink(shape);
    }

    bool overlaps(const GfTested& other) const {
        if (!bbox_overlap(shape.bbox, other.shape.bbox))
            return false;

        if (drawn && other.drawn)
            return brute_overlap(*drawn, *other.drawn);

        return brute_overlap(shape, other.shape);
    }

    /// True when the part lies on the sheet and clear of its holes.
    bool lies_on(const GfSlot& stock) const {
        const f32 tol = bounds_tol(stock.W, stock.H, shape.diameter);

        if (!(shape.bbox.x_min >= -tol && shape.bbox.y_min >= -tol &&
                shape.bbox.x_max <= stock.W + tol && shape.bbox.y_max <= stock.H + tol))
            return false;

        for (const Polygon& h : stock.holes)
            if (bbox_overlap(shape.bbox, h.bbox) && brute_overlap(shape, h))
                return false;

        return true;
    }
};

/// The exact test of a finished sheet: every part inside, clear of keep-outs and of the parts
/// before it. One that fails goes back to the waiting parts. That practically never happens.
inline std::vector<GfPlaced> gf_clean(
    const GfEnv& env,
    const GfSlot& stock,
    std::vector<GfPlaced> in,
    const std::vector<Polygon>& frozen
) {
    std::vector<GfPlaced> keep;
    std::vector<GfTested> there; // the frozen parts, then the kept ones

    for (const Polygon& f : frozen)
        there.emplace_back(env, f);

    for (GfPlaced& p : in) {
        Polygon poly;

        try {
            poly = Polygon::create(p.verts);
        } catch (...) {
            continue;
        }

        GfTested part(env, std::move(poly));

        if (!part.lies_on(stock) || std::any_of(there.begin(), there.end(), [&](const GfTested& t) {
                return part.overlaps(t);
            }))
            continue;

        there.push_back(std::move(part));
        keep.push_back(std::move(p));
    }

    return keep;
}

/// One-sheet pack of `ids` (gids) on `slot`: fit_mode 1 machinery. prio = E1 path (mandatory first,
/// then placed AREA, drop policy + insertion); else the plain fit-1 run (count objective). `frozen`
/// = placed parts that stay put (sheet keep-outs). Returns the kept placements (gids, sheet-local),
/// exactly re-checked.
inline std::vector<GfPlaced> gf_pack(
    const GfEnv& env,
    int slot,
    const std::vector<usize>& ids_in,
    const std::vector<char>* mand,
    const std::vector<Polygon>& frozen,
    double budget,
    uint64_t seed,
    bool prio
) {
    const GfSlot& stock = env.slots[(usize)slot];
    std::vector<usize> ids;

    for (usize g : ids_in)
        if (env.fits[(usize)stock.type][g])
            ids.push_back(g);

    if (ids.empty() || env.out_of_time())
        return {};

    std::vector<std::pair<Part, usize>> sub = subset_items(*env.parts, ids);

    for (usize i = 0; i < sub.size(); ++i)
        sub[i].first.priority = (mand && (*mand)[ids[i]]) ? 1 : 0;

    std::vector<std::vector<Polygon>> holes;

    if (!stock.holes.empty() || !frozen.empty()) {
        holes.resize(1);
        holes[0] = stock.holes;
        holes[0].insert(holes[0].end(), frozen.begin(), frozen.end());
    }

    Sheets r;

    try { // on a thread of the portfolio: an exception would end the whole program
        if (prio)
            r = prio_fill_one(
                sub,
                *env.engine,
                stock.W,
                stock.H,
                budget,
                holes,
                seed,
                false,
                nullptr
            );
        else
            r = greedy_fill(
                sub,
                *env.engine,
                stock.W,
                stock.H,
                budget,
                1,
                holes,
                seed,
                false,
                nullptr
            );
    } catch (const std::exception&) {
        // no pack, as when nothing fits
        return {};
    }

    std::vector<GfPlaced> out;

    for (SheetPlacement& pl : r.placements)
        if (pl.sheet == 0 && pl.color_id < ids.size())
            out.push_back({ids[pl.color_id], pl.d_transf, pl.verts});

    return gf_clean(
        env,
        stock,
        std::move(out),
        frozen
    );
}

/// How far the parts reach along x.
inline f32 gf_reach(const LayoutSnapshot& layout) {
    f32 m = 0.0f;
    layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        m = max_f(m, pi.shape->bbox.x_max);
    });

    return m;
}

/// `rounds` exploration rounds from the first layout of a strip.
inline StripSolution gf_explore(
    const StripInstance& instance,
    StripProblem start,
    uint64_t seed,
    usize rounds
) {
    ExplorationConfig ec = default_solver_config().expl_cfg;
    ec.max_conseq_failed_attempts = std::nullopt;
    ec.separator_config.n_workers = resolve_n_workers();
    IterationTerminator it;
    it.new_timeout((double)rounds);
    Relaxer relaxer(
        instance,
        std::move(start),
        Rng(seed),
        ec.separator_config
    );
    DummySolListener silent;

    return exploration_phase(
        instance,
        relaxer,
        silent,
        it,
        ec
    )
        .back();
}

/// Single-sheet feasibility test of a plate group on a sheet TYPE (keep-outs respected): LBF into
/// the sheet, then (if wider than W) `rounds` exploration rounds. Feasible iff every part lies left
/// of W.
inline GroupTest gf_test(
    const GfEnv& env,
    int type,
    const std::vector<usize>& gids,
    usize rounds,
    uint64_t seed
) {
    GroupTest t;
    const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)type]];

    for (usize g : gids)
        if (!env.fits[(usize)type][g])
            return t;

    std::vector<std::pair<Part, usize>> gp = subset_items(*env.parts, gids);
    Strip s(
        stock.H,
        *env.engine,
        part_modify(),
        stock.W
    );

    if (!stock.holes.empty())
        s.set_holes(stock.holes);

    StripInstance gi(gp, s);
    Rng rng(seed);
    InitialPlacer gip(gi, Rng(rng.next_u64()), INITIAL_SAMPLE_CONFIG);
    gip.construct();
    StripSolution sol = gip.prob.save();
    f32 w = gf_reach(sol.layout_snapshot);

    if (w > stock.W && rounds > 0 && w <= 1.25f * stock.W &&
        !g_cancel.load(std::memory_order_relaxed)) {
        sol = gf_explore(
            gi,
            std::move(gip.prob),
            rng.next_u64(),
            rounds
        );
        w = gf_reach(sol.layout_snapshot);
    }

    t.w = w;
    t.feasible = (w <= stock.W) && sol.layout_snapshot.placed_parts.size() == gids.size();

    return t;
}

/// Fixed-size thread pool for one batch of independent jobs. Every job runs on a pool thread with
/// ONE best-of-N worker (g_n_workers_tl) and the priority driver's lines muted, so the process
/// never exceeds n_threads.
inline void gf_parallel(
    int n_threads,
    usize n_jobs,
    const std::function<void(usize)>& job,
    unsigned workers = 1
) {
    if (n_jobs == 0)
        return;

    std::atomic<usize> next{0};
    ThreadErrors errors;
    auto run = [&]() {
        g_n_workers_tl = workers;
        g_quiet_tl = true;
        g_prio_alone_cap_tl = std::max(0, gf_env_i("NP_FM3_ALONE_CAP", 4));
        errors.guard([&] {
            for (;;) {
                usize i = next.fetch_add(1);
                if (i >= n_jobs || errors.any.load(std::memory_order_relaxed))
                    break;
                job(i);
            }
        });
        g_n_workers_tl = 0;
        g_quiet_tl = false;
        g_prio_alone_cap_tl = -1;
        g_prio_retries_tl = -1;
    };
    int nt = std::max(1, std::min<int>(n_threads, (int)n_jobs));
    std::vector<std::thread> th;

    for (int t = 0; t < nt; ++t)
        th.emplace_back(run);

    for (std::thread& t : th)
        t.join();

    errors.rethrow(); // on the calling thread, where the C interface catches it
}

/// Seed for a group, the same in every run.
inline uint64_t gf_hash(uint64_t seed, int type, const std::vector<usize>& ids) {
    uint64_t h = 1469598103934665603ull ^ (seed * 0x9E3779B97F4A7C15ull) ^
                 (uint64_t)(type + 1) * 0xBF58476D1CE4E5B9ull;

    for (usize v : ids) {
        h ^= (uint64_t)v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 1099511628211ull;
    }

    return h;
}

} // namespace nest_physics
