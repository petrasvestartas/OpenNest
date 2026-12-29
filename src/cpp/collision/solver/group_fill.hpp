// fit_mode 3: GROUP-AND-FILL multi-sheet driver (C++ port of tools/bench3dm/groupfill_nfp.py).
//
// When a few large parts hold most of the material, which of them share a sheet decides the number
// of sheets. Here that is chosen first, then every sheet is filled.
//   a. Plates: parts of at least 0.05 of a sheet, at most 24. Long parts: at least 0.33 of the
//   longest side of a sheet.
//      Small parts: the rest.
//   b. For every kind of sheet, which plates fit together on one: singles, pairs, triples, four. A
//   group is tested only
//      when its smaller groups fit. The number of tests is limited, not the time, so the result can
//      be repeated.
//   c. The plates are divided into groups that fit, on the fewest sheets whose area holds all parts
//   and 0.06 more
//      (branch and bound). The splits that leave the widest free band are kept. If none holds all
//      plates, the largest ones.
//   d. Per sheet, tightest first: its plates, long parts and small parts up to 0.90 of the area in
//   one search, then more
//      small parts, at last what is left over, also into holes of parts.
//   e. The rest goes to further sheets (fit 0). The emptiest sheet is packed once more into the
//   smallest rectangle. f. The best splits run at once on n_threads threads, then fit 2 (fit 0 for
//   sheets of several sizes) as a rival. Best:
//      fewest parts left out, fewest sheets, least sheet area, least material on the emptiest
//      sheet.
// A stop at any moment gives the best checked layout so far. The numbers above are the NP_FM3_
// switches.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bin_driver.hpp"
#include "group_fill/layout.hpp"
#include "group_fill/pack_sheet.hpp"
#include "group_fill/group_tests.hpp"
#include "group_fill/coverings.hpp"
#include "group_fill/holes_and_rest.hpp"
#include "group_fill/chain.hpp"

namespace nest_physics {

/// Portfolio.
struct GfRank {
    int unplaced = 0;
    int sheets = 0;
    double used_area = 0.0;
    double min_fill = 0.0;
};

/// True when layout a is better than b: parts first, then sheets, then area.
inline bool gf_rank_better(const GfRank& a, const GfRank& b) {
    if (a.unplaced != b.unplaced)
        return a.unplaced < b.unplaced;

    if (a.sheets != b.sheets)
        return a.sheets < b.sheets;

    if (std::fabs(a.used_area - b.used_area) > 1e-6 * std::max(1.0, b.used_area))
        return a.used_area < b.used_area;

    return a.min_fill < b.min_fill - 1e-9 * std::max(1.0, b.min_fill);
}

/// The numbers by which layouts are compared.
inline GfRank gf_rank_sheets(
    const Sheets& r,
    usize n_parts,
    const std::vector<double>& area,
    const std::function<std::pair<f32, f32>(int)>& dims_of
) {
    GfRank k;
    std::map<int, double> a;
    usize placed = 0;

    for (const SheetPlacement& p : r.placements)
        if (p.sheet >= 0 && p.color_id < area.size()) {
            a[p.sheet] += area[p.color_id];
            ++placed;
        }

    k.unplaced = (int)(n_parts - placed);
    k.sheets = (int)a.size();

    if (a.empty())
        k.min_fill = 0.0;
    else
        k.min_fill = 1e300;

    for (auto& [s, v] : a) {
        std::pair<float, float> d = dims_of(s);
        k.used_area += (double)d.first * d.second;
        k.min_fill = std::min(k.min_fill, v);
    }

    return k;
}

/// The layout in the form all solvers return.
inline Sheets gf_to_sheets(const GfEnv& env, const GfLayout& chain_layout) {
    Sheets out;
    int ns = 0;

    for (const GfSheet& s : chain_layout.sheets)
        ns = std::max(ns, s.slot + 1);

    out.counts.assign((usize)ns, 0);
    out.widths.assign((usize)ns, 0.0f);

    for (const GfSheet& s : chain_layout.sheets)
        for (const GfPlaced& p : s.parts) {
            SheetPlacement sp;
            sp.verts = p.verts;
            sp.color_id = p.gid;
            sp.sheet = s.slot;
            sp.d_transf = p.dt;
            out.counts[(usize)s.slot]++;

            for (const Point& v : p.verts)
                out.widths[(usize)s.slot] = max_f(out.widths[(usize)s.slot], v.x);

            out.placements.push_back(std::move(sp));
        }

    out.n_sheets = ns;
    out.ok = chain_layout.unplaced.empty();
    (void)env;

    return out;
}

// ---- the job
inline bool gf_same_outline(const Polygon& a, const Polygon& b) {
    if (a.n_vertices() != b.n_vertices())
        return false;

    for (usize k = 0; k < a.n_vertices(); ++k)
        if (!(a.vertices[k] == b.vertices[k]))
            return false;

    return true;
}

/// Same size and same keep-outs.
inline bool gf_same_type(const GfSlot& a, const GfSlot& b) {
    if (std::fabs(a.W - b.W) > 1e-4f || std::fabs(a.H - b.H) > 1e-4f ||
        a.holes.size() != b.holes.size())
        return false;

    for (usize i = 0; i < a.holes.size(); ++i)
        if (!gf_same_outline(a.holes[i], b.holes[i]))
            return false;

    return true;
}

/// Adds a sheet to the stock and finds its type.
inline void gf_add_slot(GfEnv& env, std::pair<f32, f32> size, std::vector<Polygon> holes) {
    GfSlot stock;
    stock.W = size.first;
    stock.H = size.second;
    stock.holes = std::move(holes);
    const double area = (double)stock.W * stock.H;
    double hole_area = 0.0;

    for (const Polygon& h : stock.holes)
        hole_area += h.area;

    stock.usable = std::max(0.05 * (double)stock.W * stock.H, area - hole_area);
    stock.type = -1;

    for (usize type = 0; type < env.type_rep.size() && stock.type < 0; ++type)
        if (gf_same_type(env.slots[(usize)env.type_rep[type]], stock))
            stock.type = (int)type;

    if (stock.type < 0) {
        stock.type = (int)env.type_rep.size();
        env.type_rep.push_back((int)env.slots.size());
        env.type_count.push_back(0);
    }

    env.type_count[(usize)stock.type]++;
    env.slots.push_back(std::move(stock));
    env.n_types = (int)env.type_rep.size();
}

/// Computes the areas and which part fits which type of sheet.
inline void gf_measure_parts(GfEnv& env) {
    const usize n_parts = env.parts->size();
    env.area.resize(n_parts);

    for (usize g = 0; g < n_parts; ++g) {
        env.area[g] = env.part(g).area();
        env.total_area += env.area[g];
    }

    env.fits.assign((usize)env.n_types, std::vector<char>(n_parts, 0));

    for (int type = 0; type < env.n_types; ++type) {
        const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)type]];

        for (usize g = 0; g < n_parts; ++g)
            if (env.part(g).collision_shape && env.area[g] <= stock.usable &&
                fits_column(env.part(g), stock.W, stock.H))
                env.fits[(usize)type][g] = 1;
    }
}

/// Sorts the parts into plates, long parts and the rest.
inline void gf_classify(GfEnv& env, double max_usable, f32 max_dim) {
    const usize n_parts = env.parts->size();
    const double plate_frac = gf_env_d("NP_FM3_PLATE_FRAC", 0.05);
    const int group_max = std::max(0, std::min(24, gf_env_i("NP_FM3_GROUP_MAX", 24)));
    env.long_thr = (f32)(gf_env_d("NP_FM3_LONG_FRAC", 0.33) * (double)max_dim);
    env.is_plate.assign(n_parts, 0);
    env.is_long.assign(n_parts, 0);
    std::vector<usize> by_area(n_parts);

    for (usize g = 0; g < n_parts; ++g)
        by_area[g] = g;

    gf_sort_largest_first(env, by_area);

    for (usize g : by_area)
        if (env.area[g] >= plate_frac * max_usable && (int)env.plates.size() < group_max) {
            env.plates.push_back(g);
            env.is_plate[g] = 1;
        }

    for (usize g = 0; g < n_parts; ++g)
        if (!env.is_plate[g] && env.part(g).collision_shape &&
            env.part(g).collision_shape->diameter >= env.long_thr)
            env.is_long[g] = 1;
}

/// With iterations every pack gets the caller's number. With seconds they are the whole run
/// (`deadline`), split over the expected number of packs. When a baseline follows, the chains get
/// NP_FM3_CHAIN_FRAC (0.5) of them. g_time_limit_at stops every strip run at the end of its phase,
/// retries too; without both a request of 10 s took 22 s.
inline void gf_set_budget(
    GfEnv& env,
    double budget,
    double start,
    int least_sheets,
    bool use_baseline
) {
    if (env.iter) {
        env.B = budget * gf_env_d("NP_FM3_PACK_FRAC", 1.0);
    } else {
        double share = 1.0;

        if (use_baseline)
            share = std::min(1.0, std::max(0.05, gf_env_d("NP_FM3_CHAIN_FRAC", 0.5)));

        env.deadline = start + budget * share;
        env.B = budget * share / (double)(3 * least_sheets + 10);
        g_time_limit_at.store(env.deadline);
    }

    env.prio_retries = std::max(0, gf_env_i("NP_FM3_PRIO_RETRIES", 2));
    env.target = gf_env_d("NP_FM3_TARGET", 0.90);
    env.knap_max = std::max(1, gf_env_i("NP_FM3_KNAP_MAX", 24));
}

/// Without a division of the plates: sheets for all the material and 0.06 more, the largest first.
inline GfPartition gf_sheets_for_area(const GfEnv& env) {
    std::vector<int> types(env.n_types);

    for (int type = 0; type < env.n_types; ++type)
        types[(usize)type] = type;

    auto usable = [&](int type) {
        return env.slots[(usize)env.type_rep[(usize)type]].usable;
    };
    std::stable_sort(types.begin(), types.end(), [&](int a, int b) {
        return usable(a) > usable(b);
    });
    GfPartition partition;
    double capacity = 0.0;

    for (int type : types)
        for (int k = 0; k < env.type_count[(usize)type] && capacity < env.total_area * 1.06; ++k) {
            partition.extra_types.push_back(type);
            capacity += usable(type);
        }

    return partition;
}

/// Keeps the best of the candidates that pass the exact final check.
class GfContest {
    const GfEnv& env;
    const std::function<int(const Sheets&)>& defects;

    std::pair<f32, f32> size_of(int slot) const {
        if (slot >= 0 && slot < (int)env.slots.size())
            return {env.slots[(usize)slot].W, env.slots[(usize)slot].H};

        return {env.slots.back().W, env.slots.back().H};
    }

public:
    struct Verdict {
        GfRank rank;
        int faults = 0;
    };

    bool found = false;
    Sheets sheets;
    GfRank rank;
    std::string winner = "none";

    GfContest(const GfEnv& environment, const std::function<int(const Sheets&)>& final_check)
        : env(environment), defects(final_check) {
    }

    /// Compares a layout with the best so far and keeps the better one.
    Verdict offer(Sheets&& candidate, const std::string& name) {
        Verdict verdict;

        if (defects)
            verdict.faults = defects(candidate);

        verdict.rank = gf_rank_sheets(
            candidate,
            env.parts->size(),
            env.area, [&](int slot) {
                return size_of(slot);
            }
        );

        if (verdict.faults == 0 && (!found || gf_rank_better(verdict.rank, rank))) {
            found = true;
            sheets = std::move(candidate);
            rank = verdict.rank;
            winner = name;
        }

        return verdict;
    }

    /// Nothing can beat a layout that holds all parts on the fewest sheets the area allows.
    bool perfect(int least_sheets) const {
        return found && rank.unplaced == 0 && rank.sheets <= least_sheets;
    }
};

/// Prints groups and choices.
inline void gf_report_plan(
    const GfEnv& env,
    const GfTests& tests,
    const std::vector<GfPartition>& partitions,
    int least_sheets,
    double test_seconds
) {
    std::cerr << "[fm3] " << env.parts->size() << " parts: plates " << env.plates.size()
              << ", long " << std::count(env.is_long.begin(), env.is_long.end(), 1) << ", slots "
              << env.slots.size() << ", types " << env.n_types << ", k_lb " << least_sheets
              << " | tests " << tests.n_tests << " LBF + " << tests.n_upgrades << " upgraded, "
              << tests.n_feasible << " feasible";

    if (tests.capped)
        std::cerr << " [capped]";

    std::cerr << ", " << std::fixed << std::setprecision(1) << test_seconds << "s | "
              << partitions.size() << " cover(s):";

    for (const GfPartition& p : partitions)
        std::cerr << " [" << p.groups.size() << " groups + " << p.extra_types.size()
                  << " extra, nb " << p.nb << ", score " << std::defaultfloat
                  << std::setprecision(3) << p.score << "]";

    std::cerr << "\n";
}

inline void gf_report_chain(
    const GfEnv& env, const GfLayout& layout, const GfContest::Verdict& verdict
) {
    std::cerr << "[fm3] " << layout.tag << ": " << verdict.rank.sheets << " sheet(s), unplaced "
              << verdict.rank.unplaced << ", defects " << verdict.faults << ", util";

    for (const GfSheet& sheet : layout.sheets)
        std::cerr << " " << std::fixed << std::setprecision(1)
                  << 100.0 * gf_area_of(env, sheet) / env.slots[(usize)sheet.slot].usable;

    std::cerr << "\n";
}

/// The best partitions, each filled on its own thread with one worker.
inline std::vector<GfLayout> gf_run_chains(
    const GfEnv& env,
    const std::vector<GfPartition>& partitions,
    int n_chains,
    int n_threads,
    uint64_t seed
) {
    std::vector<GfLayout> layouts((usize)n_chains);
    gf_parallel(n_threads, (usize)n_chains, [&](usize c) {
        const GfPartition& partition = partitions[c % partitions.size()];
        const uint64_t round = (uint64_t)(c / partitions.size());
        const uint64_t chain_seed = seed + 1000003ull * round + 7ull * (uint64_t)c;

        // A chain that fails is left out (valid stays false); the other chains and the plain run
        // still answer.
        try {
            layouts[c] = GfChain(env, chain_seed, (int)c).run(partition);
            layouts[c].tag = "chain" + std::to_string(c);
        } catch (const std::exception&) {
            layouts[c] = GfLayout();
        }
    });

    return layouts;
}

/// The plain search of fit 2 or fit 0, with every thread as a worker. In time mode it gets what is
/// left of the budget.
inline Sheets gf_run_baseline(
    const std::function<Sheets(double)>& baseline,
    int n_threads,
    double budget,
    bool iter_mode,
    double start
) {
    const unsigned saved = g_n_workers;
    g_n_workers = (unsigned)n_threads;
    double left = budget;

    if (!iter_mode) {
        g_time_limit_at.store(start + budget);
        left = std::max(0.05, start + budget - now_seconds());
    }

    Sheets layout = baseline(left);
    g_n_workers = saved;

    return layout;
}

/// Entry point. `slot_dims`, `slot_holes`: every sheet the job may use (size and keep-outs in the
/// sheet's own frame). `baseline(budget)` runs the plain fit 2 / fit 0 solve with that budget, on
/// this thread with all n_threads workers. `defects`: the exact final check of a candidate (overlap
/// pairs and parts out of bounds), in this part index space.
inline Sheets group_fill(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    const std::vector<std::pair<f32, f32>>& slot_dims,
    const std::vector<std::vector<Polygon>>& slot_holes,
    double budget,
    uint64_t seed,
    int n_threads,
    bool iter_mode,
    const std::vector<std::vector<Polygon>>* part_holes,
    const std::function<Sheets(double)>& baseline,
    const std::function<int(const Sheets&)>& defects,
    const std::function<std::optional<Polygon>(const Polygon&)>& shrink = {}
) {
    const double start = now_seconds();
    const bool use_baseline = baseline && gf_env_i("NP_FM3_BASELINE", 1) != 0;
    n_threads = std::max(1, n_threads);
    GfEnv env;
    env.parts = &parts;
    env.engine = &engine;
    env.iter = iter_mode;
    env.part_holes = part_holes;
    env.shrink = shrink;
    double max_usable = 0.0;
    f32 max_dim = 0.0f;

    for (usize s = 0; s < slot_dims.size(); ++s) {
        std::vector<Polygon> holes;

        if (s < slot_holes.size())
            holes = slot_holes[s];

        gf_add_slot(env, slot_dims[s], std::move(holes));
        const GfSlot& stock = env.slots.back();
        max_usable = std::max(max_usable, stock.usable);
        max_dim = max_f(max_dim, max_f(stock.W, stock.H));
    }

    gf_measure_parts(env);
    gf_classify(env, max_usable, max_dim);
    const int least_sheets = std::max(1, (int)std::ceil(env.total_area / max_usable - 1e-9));
    gf_set_budget(
        env,
        budget,
        start,
        least_sheets,
        use_baseline
    );

    const GfTests tests = gf_group_tests(env, n_threads, seed);
    const double test_seconds = now_seconds() - start;
    const int n_chains = std::max(1, gf_env_i("NP_FM3_CHAINS", std::max(1, n_threads - 1)));
    std::vector<GfPartition> partitions = gf_covers(
        env,
        tests, (int)env.slots.size(),
        n_chains,
        gf_env_d("NP_FM3_SLACK", 0.06)
    );

    if (partitions.empty())
        partitions.push_back(gf_sheets_for_area(env));

    if (gf_verbose())
        gf_report_plan(
            env,
            tests,
            partitions,
            least_sheets,
            test_seconds
        );

    GfContest contest(env, defects);
    const std::vector<GfLayout> chains = gf_run_chains(
        env,
        partitions,
        n_chains,
        n_threads,
        seed
    );

    for (const GfLayout& chain : chains) {
        if (!chain.valid)
            continue;

        const GfContest::Verdict verdict = contest.offer(gf_to_sheets(env, chain), chain.tag);

        if (gf_verbose())
            gf_report_chain(env, chain, verdict);
    }

    const double chain_seconds = now_seconds() - start;
    std::string baseline_result = "skipped";

    if (use_baseline && !contest.perfect(least_sheets) && !g_cancel.load()) {
        Sheets layout = gf_run_baseline(
            baseline,
            n_threads,
            budget,
            iter_mode,
            start
        );
        const int n_sheets = contest.offer(std::move(layout), "baseline").rank.sheets;

        if (n_sheets > 0)
            baseline_result = std::to_string(n_sheets) + " sheet(s)";
        else
            baseline_result = "ran";
    }

    if (!iter_mode)
        g_time_limit_at.store(0.0);

    if (!contest.found)
        contest.sheets.ok = false;

    std::cerr << "[np] fit_mode 3: winner " << contest.winner << ": " << contest.rank.sheets
              << " sheet(s), unplaced " << contest.rank.unplaced << " | plates "
              << env.plates.size() << " long "
              << std::count(env.is_long.begin(), env.is_long.end(), 1) << ", tests "
              << tests.n_tests << "+" << tests.n_upgrades << " (" << tests.n_feasible
              << " feasible), covers " << partitions.size() << ", chains " << n_chains
              << ", baseline " << baseline_result << " | " << std::fixed << std::setprecision(1)
              << now_seconds() - start << "s (tests " << test_seconds << "s, chains "
              << chain_seconds << "s)\n";

    return std::move(contest.sheets);
}

}
